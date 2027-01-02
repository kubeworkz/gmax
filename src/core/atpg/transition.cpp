#include "core/atpg/transition.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/atpg/fault_list.h"
#include "core/atpg/sat.h"
#include "core/db/ids.h"
#include "core/db/status.h"
#include "core/sim/logic.h"

namespace gmax::atpg {
namespace {

using Clock = std::chrono::steady_clock;

bool is_source_or_state(const db::GateType type) {
    return type == db::GateType::Dff || type == db::GateType::Dlat ||
           type == db::GateType::ScanCell || type == db::GateType::Blackbox ||
           type == db::GateType::Memory;
}

int opposite(const int value) { return value == 0 ? 1 : 0; }

class TransitionMiter {
  public:
    TransitionMiter(const db::FlatNetlist& netlist, const TransitionFault& fault,
                    const std::span<const db::NetId> observables,
                    const std::span<const db::CaseAssignment> constraints, ISatSolver& solver,
                    const std::span<const db::NetId> ppi_nets)
        : netlist_(netlist), fault_(fault), observables_(observables.begin(), observables.end()),
          constraints_(constraints.begin(), constraints.end()), solver_(solver) {
        ppi_.assign(netlist_.net_count(), 0);
        for (const db::NetId net : ppi_nets) {
            if (net < netlist_.net_count() && netlist_.driver[net] != db::kPrimaryInput &&
                netlist_.driver[net] != db::kInvalidId &&
                netlist_.driver[net] < netlist_.gate_count() &&
                (netlist_.type[netlist_.driver[net]] == db::GateType::ScanCell ||
                 netlist_.type[netlist_.driver[net]] == db::GateType::Memory)) {
                ppi_[net] = 1;
            }
        }
    }

    TransitionResult run(const std::size_t max_conflicts, const std::uint64_t max_time_ms) {
        TransitionResult result;
        if (fault_.net >= netlist_.net_count()) {
            result.status = TransitionStatus::Aborted;
            result.detail = "transition fault net is out of range";
            return result;
        }
        if (fault_.net == db::kInvalidId ||
            (netlist_.driver[fault_.net] != db::kPrimaryInput && ppi_[fault_.net] == 0 &&
             (netlist_.driver[fault_.net] == db::kInvalidId ||
              netlist_.driver[fault_.net] >= netlist_.gate_count()))) {
            result.status = TransitionStatus::Aborted;
            result.detail = "transition fault site has no controllable driver";
            return result;
        }
        const Clock::time_point start = Clock::now();
        if (!build(start, max_time_ms)) {
            result.status = TransitionStatus::Aborted;
            result.detail = timed_out_
                                ? "transition miter build timed out"
                                : "transition miter does not support a stateful or memory gate";
            return result;
        }
        const ISatSolver::Result solved = solver_.solve(max_conflicts, max_time_ms, start, nullptr);
        result.conflicts = solver_.conflicts();
        if (timed_out_ || solver_.timed_out() ||
            (max_time_ms != 0 &&
             std::chrono::duration<double, std::milli>(Clock::now() - start).count() >=
                 static_cast<double>(max_time_ms))) {
            result.status = TransitionStatus::Aborted;
            result.detail = "transition search timed out";
            return result;
        }
        if (solved == ISatSolver::Result::Unsat) {
            result.status = TransitionStatus::Untestable;
            result.detail = "transition fault is untestable";
            return result;
        }
        if (solved == ISatSolver::Result::Unknown || !solver_.model_is_consistent()) {
            result.status = TransitionStatus::Aborted;
            result.detail = "transition search exhausted its conflict budget";
            return result;
        }
        if (!replay(result)) {
            result.status = TransitionStatus::Aborted;
            if (result.detail.empty()) {
                result.detail = "transition model failed the good-machine replay";
            }
            return result;
        }
        result.status = TransitionStatus::Detected;
        result.detail = "transition detected";
        return result;
    }

  private:
    bool build(const Clock::time_point start, const std::uint64_t max_time_ms) {
        const std::size_t nets = netlist_.net_count();
        launch_.resize(nets);
        capture_.resize(nets);
        faulty_.resize(nets);
        for (db::NetId net = 0; net < netlist_.net_count(); ++net) {
            if ((net & 0x3Fu) == 0 && expired(start, max_time_ms)) {
                timed_out_ = true;
                return false;
            }
            launch_[net] = solver_.new_variable();
            capture_[net] = solver_.new_variable();
            faulty_[net] = solver_.new_variable();
        }

        const int launch_value = fault_.kind == TransitionKind::SlowToRise ? 0 : 1;
        const int capture_value = opposite(launch_value);

        // Frame 0 (launch) and frame 1 (capture) share no input variables: the
        // launch and capture vectors are two independent tester cycles. Within
        // frame 1 the good and faulty copies share every source value.
        for (db::NetId net = 0; net < netlist_.net_count(); ++net) {
            if ((net & 0x3Fu) == 0 && expired(start, max_time_ms)) {
                timed_out_ = true;
                return false;
            }
            const bool source = netlist_.driver[net] == db::kPrimaryInput || ppi_[net] != 0;
            if (!source || net == fault_.net) {
                continue;
            }
            if (!add_equal(capture_[net], faulty_[net])) {
                return false;
            }
        }

        for (const db::CaseAssignment& constraint : constraints_) {
            if (constraint.net >= netlist_.net_count()) {
                return false;
            }
            const int launch_literal =
                constraint.value ? launch_[constraint.net] : -launch_[constraint.net];
            const int capture_literal =
                constraint.value ? capture_[constraint.net] : -capture_[constraint.net];
            const int faulty_literal =
                constraint.value ? faulty_[constraint.net] : -faulty_[constraint.net];
            if (!solver_.add_clause({launch_literal}) || !solver_.add_clause({capture_literal}) ||
                !solver_.add_clause({faulty_literal})) {
                return false;
            }
        }

        if (!solver_.add_clause({launch_value ? launch_[fault_.net] : -launch_[fault_.net]}) ||
            !solver_.add_clause({capture_value ? capture_[fault_.net] : -capture_[fault_.net]}) ||
            !solver_.add_clause({launch_value ? faulty_[fault_.net] : -faulty_[fault_.net]})) {
            return false;
        }

        for (db::GateId gate = 0; gate < netlist_.gate_count(); ++gate) {
            if ((gate & 0x3Fu) == 0 && expired(start, max_time_ms)) {
                timed_out_ = true;
                return false;
            }
            const db::NetId out = netlist_.out_net[gate];
            if (out == db::kInvalidId) {
                continue;
            }
            const db::GateType type = netlist_.type[gate];
            if (is_source_or_state(type)) {
                if ((type == db::GateType::ScanCell || type == db::GateType::Memory) &&
                    out < ppi_.size() && ppi_[out] != 0) {
                    continue;
                }
                return false;
            }
            // Launch frame is fully good. Capture frame encodes the good copy on
            // every gate and the faulty copy on every gate except the fault cut.
            if (!encode_gate(launch_, gate)) {
                return false;
            }
            if (out != fault_.net && !encode_gate(faulty_, gate)) {
                return false;
            }
            if (!encode_gate(capture_, gate)) {
                return false;
            }
        }

        std::vector<db::NetId> unique = observables_;
        std::sort(unique.begin(), unique.end());
        unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
        if (unique.empty()) {
            return false;
        }
        std::vector<int> differences;
        differences.reserve(unique.size());
        for (const db::NetId net : unique) {
            if (net >= netlist_.net_count()) {
                return false;
            }
            const int difference = solver_.new_variable();
            if (!add_xor(difference, capture_[net], faulty_[net], false)) {
                return false;
            }
            differences.push_back(difference);
        }
        return solver_.add_clause(std::move(differences));
    }

    bool expired(const Clock::time_point start, const std::uint64_t max_time_ms) const {
        if (max_time_ms == 0) {
            return false;
        }
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count() >=
               static_cast<double>(max_time_ms);
    }

    bool encode_gate(const std::vector<int>& values, const db::GateId gate) {
        const std::uint32_t begin = netlist_.fanin_begin[gate];
        const std::uint32_t end = netlist_.fanin_begin[gate + 1];
        std::vector<int> fanins;
        fanins.reserve(static_cast<std::size_t>(end - begin));
        for (std::uint32_t i = begin; i < end; ++i) {
            fanins.push_back(values[netlist_.fanins[i]]);
        }
        const int out = values[netlist_.out_net[gate]];
        switch (netlist_.type[gate]) {
        case db::GateType::And2:
            return fanins.size() == 2 && add_and(out, fanins[0], fanins[1]);
        case db::GateType::Or2:
            return fanins.size() == 2 && add_or(out, fanins[0], fanins[1]);
        case db::GateType::Nand2:
            return fanins.size() == 2 && add_nand(out, fanins[0], fanins[1]);
        case db::GateType::Nor2:
            return fanins.size() == 2 && add_nor(out, fanins[0], fanins[1]);
        case db::GateType::Xor2:
            return fanins.size() == 2 && add_xor(out, fanins[0], fanins[1], false);
        case db::GateType::Xnor2:
            return fanins.size() == 2 && add_xor(out, fanins[0], fanins[1], true);
        case db::GateType::Not:
            return fanins.size() == 1 && add_not(out, fanins[0]);
        case db::GateType::Buf:
        case db::GateType::Po:
            return fanins.size() == 1 && add_equal(out, fanins[0]);
        case db::GateType::BoundaryCell:
            return !fanins.empty() && add_equal(out, fanins[0]);
        case db::GateType::Mux2:
            return fanins.size() == 3 && add_mux(out, fanins[0], fanins[1], fanins[2]);
        case db::GateType::Tie0:
            return fanins.empty() && solver_.add_clause({-out});
        case db::GateType::Tie1:
            return fanins.empty() && solver_.add_clause({out});
        case db::GateType::Pi:
            return fanins.empty();
        case db::GateType::Dff:
        case db::GateType::Dlat:
        case db::GateType::ScanCell:
        case db::GateType::Blackbox:
        case db::GateType::Memory:
            return false;
        }
        return false;
    }

    bool replay(TransitionResult& result) const {
        const std::size_t nets = netlist_.net_count();
        result.launch_values.assign(nets, sim::Logic4::X);
        result.capture_values.assign(nets, sim::Logic4::X);
        for (db::NetId net = 0; net < nets; ++net) {
            const bool source = netlist_.driver[net] == db::kPrimaryInput || ppi_[net] != 0;
            if (!source) {
                continue;
            }
            result.launch_values[net] =
                solver_.model_value(launch_[net]) ? sim::Logic4::One : sim::Logic4::Zero;
            result.capture_values[net] =
                solver_.model_value(capture_[net]) ? sim::Logic4::One : sim::Logic4::Zero;
        }
        if (!sim::evaluate_preserving_memory(netlist_, result.launch_values).ok() ||
            !sim::evaluate_preserving_memory(netlist_, result.capture_values).ok()) {
            result.detail = "transition model replay evaluation failed";
            return false;
        }
        const sim::Logic4 launch_expected =
            fault_.kind == TransitionKind::SlowToRise ? sim::Logic4::Zero : sim::Logic4::One;
        const sim::Logic4 capture_expected =
            launch_expected == sim::Logic4::Zero ? sim::Logic4::One : sim::Logic4::Zero;
        if (result.launch_values[fault_.net] != launch_expected ||
            result.capture_values[fault_.net] != capture_expected) {
            result.detail = "transition replay does not show the required 0->1 or 1->0 launch";
            return false;
        }
        return true;
    }

    bool add_equal(const int left, const int right) {
        return solver_.add_clause({-left, right}) && solver_.add_clause({left, -right});
    }

    bool add_and(const int out, const int left, const int right) {
        return solver_.add_clause({-out, left}) && solver_.add_clause({-out, right}) &&
               solver_.add_clause({out, -left, -right});
    }

    bool add_nand(const int out, const int left, const int right) {
        return solver_.add_clause({out, left}) && solver_.add_clause({out, right}) &&
               solver_.add_clause({-out, -left, -right});
    }

    bool add_or(const int out, const int left, const int right) {
        return solver_.add_clause({out, -left}) && solver_.add_clause({out, -right}) &&
               solver_.add_clause({-out, left, right});
    }

    bool add_nor(const int out, const int left, const int right) {
        return solver_.add_clause({-out, -left}) && solver_.add_clause({-out, -right}) &&
               solver_.add_clause({out, left, right});
    }

    bool add_not(const int out, const int input) {
        return solver_.add_clause({out, input}) && solver_.add_clause({-out, -input});
    }

    bool add_xor(const int out, const int left, const int right, const bool invert) {
        if (!invert) {
            return solver_.add_clause({-left, -right, -out}) &&
                   solver_.add_clause({left, right, -out}) &&
                   solver_.add_clause({left, -right, out}) &&
                   solver_.add_clause({-left, right, out});
        }
        return solver_.add_clause({-left, -right, out}) && solver_.add_clause({left, right, out}) &&
               solver_.add_clause({left, -right, -out}) && solver_.add_clause({-left, right, -out});
    }

    bool add_mux(const int out, const int then_value, const int else_value, const int select) {
        return solver_.add_clause({-select, -out, then_value}) &&
               solver_.add_clause({-select, out, -then_value}) &&
               solver_.add_clause({select, -out, else_value}) &&
               solver_.add_clause({select, out, -else_value});
    }

    const db::FlatNetlist& netlist_;
    TransitionFault fault_;
    std::vector<db::NetId> observables_;
    std::vector<db::CaseAssignment> constraints_;
    ISatSolver& solver_;
    std::vector<std::uint8_t> ppi_;
    std::vector<int> launch_;
    std::vector<int> capture_;
    std::vector<int> faulty_;
    bool timed_out_ = false;
};

}  // namespace

std::string_view transition_kind_name(const TransitionKind kind) {
    switch (kind) {
    case TransitionKind::SlowToRise:
        return "slow-to-rise";
    case TransitionKind::SlowToFall:
        return "slow-to-fall";
    }
    return "unknown";
}

std::vector<TransitionFault> transition_faults(const db::FlatNetlist& netlist) {
    const std::vector<db::NetId> sites = stuck_at_fault_sites(netlist);
    std::vector<TransitionFault> faults;
    faults.reserve(sites.size() * 2);
    for (const db::NetId net : sites) {
        faults.push_back({net, TransitionKind::SlowToRise});
        faults.push_back({net, TransitionKind::SlowToFall});
    }
    return faults;
}

std::string_view launch_mode_name(const LaunchMode mode) {
    switch (mode) {
    case LaunchMode::Loc:
        return "loc";
    case LaunchMode::Los:
        return "los";
    }
    return "unknown";
}

LaunchCapture make_launch_capture(const LaunchMode mode, std::string launch_clock,
                                  std::string capture_clock, const double period) {
    LaunchCapture procedure;
    procedure.mode = mode;
    if (launch_clock.empty()) {
        launch_clock = "clk";
    }
    if (capture_clock.empty()) {
        capture_clock = mode == LaunchMode::Loc ? launch_clock : "clk_capture";
    }
    procedure.launch_clock = std::move(launch_clock);
    procedure.capture_clock = std::move(capture_clock);
    procedure.period = period;
    procedure.launch_edge = 0.0;
    procedure.capture_edge = period;
    return procedure;
}

std::string_view transition_status_name(const TransitionStatus status) {
    switch (status) {
    case TransitionStatus::Detected:
        return "detected";
    case TransitionStatus::Untestable:
        return "untestable";
    case TransitionStatus::Aborted:
        return "aborted";
    }
    return "unknown";
}

TransitionResult run_transition(const db::FlatNetlist& netlist, const TransitionFault& fault,
                                const std::span<const db::NetId> observables,
                                const LaunchCapture procedure, const std::size_t max_conflicts,
                                const std::uint64_t max_time_ms,
                                const std::span<const db::CaseAssignment> constraints,
                                const std::span<const db::NetId> ppi_nets) {
    (void)procedure;
    const std::unique_ptr<ISatSolver> solver = make_internal_sat_solver();
    TransitionMiter miter(netlist, fault, observables, constraints, *solver, ppi_nets);
    return miter.run(max_conflicts, max_time_ms);
}

}  // namespace gmax::atpg
