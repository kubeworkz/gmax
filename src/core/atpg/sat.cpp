#include "core/atpg/sat.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include "core/db/ids.h"
#include "core/sim/logic.h"

namespace gmax::atpg {
namespace {

constexpr int kNoClause = -1;

using Clock = std::chrono::steady_clock;

Clock::time_point current_time(const SatNow now) { return now == nullptr ? Clock::now() : now(); }

bool expired(const Clock::time_point start, const std::uint64_t max_time_ms, const SatNow now) {
    if (max_time_ms == 0) {
        return false;
    }
    const double elapsed =
        std::chrono::duration<double, std::milli>(current_time(now) - start).count();
    return elapsed >= static_cast<double>(max_time_ms);
}

__attribute__((always_inline)) inline int literal_index(const int literal) {
    const int variable = literal < 0 ? -literal : literal;
    return 2 * (variable - 1) + (literal < 0 ? 1 : 0);
}

__attribute__((always_inline)) inline int variable_of(const int literal) {
    return literal < 0 ? -literal : literal;
}

__attribute__((always_inline)) inline int literal_value(const int* assign, const int literal) {
    const int value = assign[variable_of(literal)];
    return value == 0 ? 0 : (literal > 0 ? value : -value);
}

// A compact CDCL solver: two watched literals per clause, first-UIP learning,
// VSIDS-style activity, phase saving, and deterministic branching. The formulas
// produced by a small combinational miter are far below the point where a more
// elaborate solver is useful.
class CdclSolver final : public ISatSolver {
  public:
    using Result = ISatSolver::Result;

    CdclSolver() {
        assign_.push_back(0);
        level_.push_back(0);
        reason_.push_back(kNoClause);
        activity_.push_back(0.0);
        phase_.push_back(0);
        seen_.push_back(0);
        clause_mark_.push_back(0);
        heap_pos_.push_back(-1);
        watches_.emplace_back();
        watches_.emplace_back();
    }

    int new_variable() override {
        const int variable = static_cast<int>(assign_.size());
        assign_.push_back(0);
        level_.push_back(0);
        reason_.push_back(kNoClause);
        activity_.push_back(0.0);
        phase_.push_back(0);
        seen_.push_back(0);
        clause_mark_.push_back(0);
        heap_pos_.push_back(-1);
        watches_.emplace_back();
        watches_.emplace_back();
        return variable;
    }

    bool add_clause(std::vector<int> literals) override {
        if (clause_stamp_ == std::numeric_limits<int>::max()) {
            std::fill(clause_mark_.begin(), clause_mark_.end(), 0);
            clause_stamp_ = 0;
        }
        ++clause_stamp_;
        std::size_t kept = 0;
        for (const int literal : literals) {
            const int variable = variable_of(literal);
            if (variable <= 0 || variable >= static_cast<int>(assign_.size())) {
                ok_ = false;
                return false;
            }
            const int tag = literal > 0 ? clause_stamp_ : -clause_stamp_;
            if (clause_mark_[variable] == tag) {
                continue;
            }
            if (clause_mark_[variable] == -tag) {
                return true;
            }
            clause_mark_[variable] = tag;
            literals[kept++] = literal;
        }
        literals.resize(kept);
        if (literals.empty()) {
            ok_ = false;
            return false;
        }
        Clause clause;
        clause.literals = std::move(literals);
        const int id = static_cast<int>(clauses_.size());
        clauses_.push_back(std::move(clause));
        if (clauses_[id].literals.size() == 1) {
            units_.push_back(clauses_[id].literals[0]);
        } else {
            watches_[literal_index(clauses_[id].literals[0])].push_back(id);
            watches_[literal_index(clauses_[id].literals[1])].push_back(id);
        }
        for (const int literal : clauses_[id].literals) {
            const int variable = variable_of(literal);
            activity_[variable] += 1.0;
            if (heap_built_ && heap_pos_[variable] >= 0) {
                heap_update(variable);
            }
        }
        return true;
    }

    Result solve(const std::size_t max_conflicts, const std::uint64_t max_time_ms,
                 const Clock::time_point start, const SatNow now) override {
        if (!ok_) {
            return Result::Unsat;
        }
        conflicts_ = 0;
        qhead_ = 0;
        start_ = start;
        max_time_ms_ = max_time_ms;
        now_ = now;
        timed_out_ = false;
        build_heap();
        for (const int unit : units_) {
            if (over_time()) {
                timed_out_ = true;
                return Result::Unknown;
            }
            if (!enqueue(unit, kNoClause)) {
                return Result::Unsat;
            }
        }
        const int initial = propagate();
        if (timed_out_) {
            return Result::Unknown;
        }
        if (initial != kNoClause) {
            return Result::Unsat;
        }

        while (conflicts_ < max_conflicts) {
            if (over_time()) {
                timed_out_ = true;
                return Result::Unknown;
            }
            const int conflict = propagate();
            if (timed_out_) {
                return Result::Unknown;
            }
            if (conflict != kNoClause) {
                ++conflicts_;
                if (decision_level() == 0) {
                    return Result::Unsat;
                }
                learnt_.clear();
                int backtrack_level = 0;
                analyze(conflict, learnt_, backtrack_level);
                if (timed_out_) {
                    return Result::Unknown;
                }
                if (learnt_.empty() || learnt_[0] == 0) {
                    return Result::Unknown;
                }
                backtrack(backtrack_level);
                const std::size_t before = clauses_.size();
                if (!add_clause(std::move(learnt_))) {
                    return Result::Unsat;
                }
                if (clauses_.size() == before) {
                    return Result::Unknown;
                }
                const int id = static_cast<int>(before);
                if (!enqueue(clauses_[id].literals[0], id)) {
                    return Result::Unsat;
                }
                var_increment_ *= 1.0 / 0.95;
                if (var_increment_ > 1e100) {
                    for (double& activity : activity_) {
                        activity *= 1e-100;
                    }
                    var_increment_ *= 1e-100;
                }
            } else {
                const int decision = pick_branch();
                if (decision == 0) {
                    return Result::Sat;
                }
                new_decision_level();
                if (!enqueue(decision, kNoClause)) {
                    return Result::Unsat;
                }
            }
        }
        return Result::Unknown;
    }

    bool model_value(const int variable) const override { return assign_[variable] > 0; }
    bool model_is_consistent() const override {
        for (const Clause& clause : clauses_) {
            bool satisfied = false;
            for (const int literal : clause.literals) {
                if (value_of(literal) == 1) {
                    satisfied = true;
                    break;
                }
            }
            if (!satisfied) {
                return false;
            }
        }
        return true;
    }
    std::size_t conflicts() const override { return conflicts_; }
    std::size_t variables() const override { return assign_.size() - 1; }
    std::size_t clauses() const override { return clauses_.size(); }
    bool timed_out() const override { return timed_out_; }

  private:
    struct Clause {
        std::vector<int> literals;
    };

    __attribute__((always_inline)) inline bool over_time() const {
        return max_time_ms_ != 0 && expired(start_, max_time_ms_, now_);
    }

    __attribute__((always_inline)) inline int decision_level() const {
        return static_cast<int>(trail_limits_.size());
    }

    __attribute__((always_inline)) inline int value_of(const int literal) const {
        const int value = assign_[variable_of(literal)];
        return value == 0 ? 0 : (literal > 0 ? value : -value);
    }

    __attribute__((always_inline)) inline bool enqueue(const int literal, const int reason) {
        const int variable = variable_of(literal);
        const int wanted = literal > 0 ? 1 : -1;
        if (assign_[variable] != 0) {
            return assign_[variable] == wanted;
        }
        assign_[variable] = wanted;
        level_[variable] = decision_level();
        reason_[variable] = reason;
        phase_[variable] = wanted > 0 ? 1 : 0;
        trail_.push_back(literal);
        return true;
    }

    void new_decision_level() { trail_limits_.push_back(trail_.size()); }

    void backtrack(const int target_level) {
        if (decision_level() <= target_level) {
            return;
        }
        const std::size_t target = trail_limits_[target_level];
        for (std::size_t index = trail_.size(); index > target; --index) {
            const int variable = variable_of(trail_[index - 1]);
            assign_[variable] = 0;
            level_[variable] = 0;
            reason_[variable] = kNoClause;
            if (heap_built_ && heap_pos_[variable] < 0) {
                heap_insert(variable);
            }
        }
        trail_.resize(target);
        trail_limits_.resize(static_cast<std::size_t>(target_level));
        qhead_ = trail_.size();
    }

    int propagate() {
        std::size_t checks = 0;
        const int* assign_data = assign_.data();
        Clause* const clauses_data = clauses_.data();
        while (qhead_ < trail_.size()) {
            if ((++checks & 0xFFu) == 0 && over_time()) {
                timed_out_ = true;
                return kNoClause;
            }
            const int assigned = trail_[qhead_++];
            const int falsified = -assigned;
            std::vector<int>& watch = watches_[literal_index(falsified)];
            const std::size_t watch_size = watch.size();
            int* const watch_data = watch.data();
            std::size_t kept = 0;
            for (std::size_t index = 0; index < watch_size; ++index) {
                const int id = watch_data[index];
                int* const lits = clauses_data[id].literals.data();
                const std::size_t lit_count = clauses_data[id].literals.size();
                // A clause watches two literals. If the falsified literal is
                // the second watch, put it first; otherwise this entry is
                // stale or belongs to the other watch and must be skipped.
                if (lits[0] == falsified) {
                    // Already first.
                } else if (lits[1] == falsified) {
                    std::swap(lits[0], lits[1]);
                } else {
                    watch_data[kept++] = id;
                    continue;
                }
                const int other = lits[1];
                if (literal_value(assign_data, other) == 1) {
                    watch_data[kept++] = id;
                    continue;
                }
                bool moved = false;
                for (std::size_t other_index = 2; other_index < lit_count; ++other_index) {
                    if (literal_value(assign_data, lits[other_index]) != -1) {
                        std::swap(lits[1], lits[other_index]);
                        watches_[literal_index(lits[1])].push_back(id);
                        moved = true;
                        break;
                    }
                }
                if (moved) {
                    continue;
                }
                watch_data[kept++] = id;
                const int other_value = literal_value(assign_data, other);
                if (other_value == -1) {
                    for (++index; index < watch_size; ++index) {
                        watch_data[kept++] = watch_data[index];
                    }
                    watch.resize(kept);
                    return id;
                }
                if (!enqueue(other, id)) {
                    for (++index; index < watch_size; ++index) {
                        watch_data[kept++] = watch_data[index];
                    }
                    watch.resize(kept);
                    return id;
                }
            }
            watch.resize(kept);
        }
        return kNoClause;
    }

    __attribute__((always_inline)) inline bool better(const int left, const int right) const {
        if (activity_[left] != activity_[right]) {
            return activity_[left] > activity_[right];
        }
        return left < right;
    }

    void heap_swap(const std::size_t left, const std::size_t right) {
        std::swap(heap_[left], heap_[right]);
        heap_pos_[heap_[left]] = static_cast<int>(left);
        heap_pos_[heap_[right]] = static_cast<int>(right);
    }

    void heap_up(std::size_t position) {
        while (position > 0) {
            const std::size_t parent = (position - 1) / 2;
            if (!better(heap_[position], heap_[parent])) {
                break;
            }
            heap_swap(position, parent);
            position = parent;
        }
    }

    void heap_down(std::size_t position) {
        for (;;) {
            const std::size_t left = 2 * position + 1;
            if (left >= heap_.size()) {
                return;
            }
            std::size_t best = left;
            const std::size_t right = left + 1;
            if (right < heap_.size() && better(heap_[right], heap_[left])) {
                best = right;
            }
            if (!better(heap_[best], heap_[position])) {
                return;
            }
            heap_swap(position, best);
            position = best;
        }
    }

    void build_heap() {
        heap_.clear();
        heap_pos_.assign(assign_.size(), -1);
        heap_.reserve(assign_.size() - 1);
        for (int variable = 1; variable < static_cast<int>(assign_.size()); ++variable) {
            if (assign_[variable] == 0) {
                heap_pos_[variable] = static_cast<int>(heap_.size());
                heap_.push_back(variable);
            }
        }
        for (std::size_t index = heap_.size() / 2; index > 0; --index) {
            heap_down(index - 1);
        }
        heap_built_ = true;
    }

    __attribute__((always_inline)) inline void heap_insert(const int variable) {
        if (heap_pos_[variable] >= 0) {
            return;
        }
        heap_pos_[variable] = static_cast<int>(heap_.size());
        heap_.push_back(variable);
        heap_up(heap_.size() - 1);
    }

    __attribute__((always_inline)) inline void heap_remove(const int variable) {
        const int position = heap_pos_[variable];
        if (position < 0) {
            return;
        }
        const int moved = heap_.back();
        heap_.pop_back();
        heap_pos_[variable] = -1;
        if (static_cast<std::size_t>(position) < heap_.size()) {
            heap_[position] = moved;
            heap_pos_[moved] = position;
            if (position > 0 && better(moved, heap_[(position - 1) / 2])) {
                heap_up(static_cast<std::size_t>(position));
            } else {
                heap_down(static_cast<std::size_t>(position));
            }
        }
    }

    __attribute__((always_inline)) inline void heap_update(const int variable) {
        const std::size_t position = static_cast<std::size_t>(heap_pos_[variable]);
        if (position > 0 && better(heap_[position], heap_[(position - 1) / 2])) {
            heap_up(position);
        } else {
            heap_down(position);
        }
    }

    __attribute__((always_inline)) inline void bump(const int variable) {
        activity_[variable] += var_increment_;
        if (heap_built_ && heap_pos_[variable] >= 0) {
            heap_update(variable);
        }
    }

    void analyze(const int conflict, std::vector<int>& learnt, int& backtrack_level) {
        learnt.clear();
        learnt.push_back(0);
        std::vector<int>& touched = touched_;
        touched.clear();
        int path = 0;
        int propagated = 0;
        std::size_t index = trail_.size();
        int current = conflict;
        do {
            if (over_time()) {
                timed_out_ = true;
                return;
            }
            if (current == kNoClause) {
                break;
            }
            const Clause& clause = clauses_[current];
            for (const int literal : clause.literals) {
                const int variable = variable_of(literal);
                if (propagated != 0 && variable == variable_of(propagated)) {
                    continue;
                }
                if (seen_[variable] != 0 || level_[variable] == 0) {
                    continue;
                }
                seen_[variable] = 1;
                touched.push_back(variable);
                bump(variable);
                if (level_[variable] == decision_level()) {
                    ++path;
                } else {
                    learnt.push_back(literal);
                }
            }
            while (index > 0) {
                --index;
                const int literal = trail_[index];
                if (seen_[variable_of(literal)] != 0) {
                    propagated = literal;
                    break;
                }
            }
            if (propagated == 0) {
                break;
            }
            seen_[variable_of(propagated)] = 0;
            --path;
            current = reason_[variable_of(propagated)];
        } while (path > 0);

        learnt[0] = -propagated;
        backtrack_level = 0;
        for (std::size_t i = 1; i < learnt.size(); ++i) {
            backtrack_level = std::max(backtrack_level, level_[variable_of(learnt[i])]);
        }
        for (const int variable : touched) {
            seen_[variable] = 0;
        }
    }

    int pick_branch() {
        while (!heap_.empty() && assign_[heap_[0]] != 0) {
            heap_remove(heap_[0]);
        }
        if (heap_.empty()) {
            return 0;
        }
        const int best = heap_[0];
        heap_remove(best);
        return phase_[best] != 0 ? best : -best;
    }

    std::vector<Clause> clauses_;
    std::vector<std::vector<int>> watches_;
    std::vector<int> units_;
    std::vector<int> assign_;
    std::vector<int> level_;
    std::vector<int> reason_;
    std::vector<int> phase_;
    std::vector<std::uint8_t> seen_;
    std::vector<double> activity_;
    std::vector<int> trail_;
    std::vector<int> learnt_;
    std::vector<int> touched_;
    std::vector<int> clause_mark_;
    int clause_stamp_ = 0;
    std::vector<int> heap_;
    std::vector<int> heap_pos_;
    bool heap_built_ = false;
    std::vector<std::size_t> trail_limits_;
    std::size_t qhead_ = 0;
    std::size_t conflicts_ = 0;
    std::uint64_t max_time_ms_ = 0;
    Clock::time_point start_{};
    SatNow now_ = nullptr;
    bool timed_out_ = false;
    double var_increment_ = 1.0;
    bool ok_ = true;
};

bool is_source_or_state(const db::GateType type) {
    return type == db::GateType::Dff || type == db::GateType::Dlat ||
           type == db::GateType::ScanCell || type == db::GateType::Blackbox ||
           type == db::GateType::Memory;
}

class FaultMiter {
  public:
    FaultMiter(const db::FlatNetlist& netlist, const sim::Fault& fault,
               const std::span<const db::NetId> observables, const SatNow now,
               const std::span<const db::CaseAssignment> constraints, ISatSolver& solver,
               const std::span<const db::NetId> ppi_nets)
        : netlist_(netlist), fault_(fault), observables_(observables.begin(), observables.end()),
          constraints_(constraints.begin(), constraints.end()), solver_(solver), now_(now) {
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

    SatFaultResult run(const std::size_t max_conflicts, const std::uint64_t max_time_ms) {
        SatFaultResult result;
        const Clock::time_point start = current_time(now_);
        timed_out_ = false;
        if (fault_.net >= netlist_.net_count()) {
            result.status = SatFaultStatus::Unsupported;
            return result;
        }
        if (!build(start, max_time_ms)) {
            result.status = timed_out_ ? SatFaultStatus::Unknown : SatFaultStatus::Unsupported;
            return result;
        }

        const ISatSolver::Result solved = solver_.solve(max_conflicts, max_time_ms, start, now_);
        result.conflicts = solver_.conflicts();
        result.variables = solver_.variables();
        result.clauses = solver_.clauses();
        result.solver_timed_out = solver_.timed_out();
        if (expired(start, max_time_ms, now_)) {
            result.status = SatFaultStatus::Unknown;
            return result;
        }
        if (solved == ISatSolver::Result::Unsat) {
            result.status = SatFaultStatus::Untestable;
            return result;
        }
        if (solved == ISatSolver::Result::Unknown || !solver_.model_is_consistent()) {
            result.status = SatFaultStatus::Unknown;
            return result;
        }
        result.status = replay_model();
        return result;
    }

  private:
    bool build(const Clock::time_point start, const std::uint64_t max_time_ms) {
        const std::size_t nets = netlist_.net_count();
        good_.resize(nets);
        faulty_.resize(nets);
        for (db::NetId net = 0; net < netlist_.net_count(); ++net) {
            if ((net & 0x3Fu) == 0 && expired(start, max_time_ms, now_)) {
                timed_out_ = true;
                return false;
            }
            good_[net] = solver_.new_variable();
            faulty_[net] = solver_.new_variable();
        }

        for (db::NetId net = 0; net < netlist_.net_count(); ++net) {
            if ((net & 0x3Fu) == 0 && expired(start, max_time_ms, now_)) {
                timed_out_ = true;
                return false;
            }
            if (netlist_.driver[net] != db::kPrimaryInput || net == fault_.net) {
                continue;
            }
            add_equal(good_[net], faulty_[net]);
        }
        // A seeded PPI carries the loaded vector's value in both circuits, so it is
        // tied like a primary input rather than left free per copy.
        for (db::NetId net = 0; net < netlist_.net_count(); ++net) {
            if (ppi_[net] == 0 || net == fault_.net) {
                continue;
            }
            add_equal(good_[net], faulty_[net]);
        }

        // ADR-012 section 4: a case value is a hard assignment in both circuits.
        // Asserting it before the activation clause means a value that contradicts
        // the defect leaves the miter UNSAT, which run() reports as Untestable
        // rather than as an unclear answer.
        for (const db::CaseAssignment& constraint : constraints_) {
            if (constraint.net >= netlist_.net_count()) {
                return false;
            }
            const int good_value =
                constraint.value ? good_[constraint.net] : -good_[constraint.net];
            const int faulty_value =
                constraint.value ? faulty_[constraint.net] : -faulty_[constraint.net];
            if (!solver_.add_clause({good_value}) || !solver_.add_clause({faulty_value})) {
                timed_out_ = true;
                return false;
            }
        }

        if (!solver_.add_clause({fault_.stuck == sim::StuckValue::One ? faulty_[fault_.net]
                                                                      : -faulty_[fault_.net]})) {
            return false;
        }

        for (db::GateId gate = 0; gate < netlist_.gate_count(); ++gate) {
            if ((gate & 0x3Fu) == 0 && expired(start, max_time_ms, now_)) {
                timed_out_ = true;
                return false;
            }
            const db::NetId out = netlist_.out_net[gate];
            if (out == db::kInvalidId) {
                continue;
            }
            const db::GateType type = netlist_.type[gate];
            if (is_source_or_state(type)) {
                // A seeded PPI is a free variable, not a gate: it carries no
                // relation, so it is skipped exactly as a source gate is.
                if ((type == db::GateType::ScanCell || type == db::GateType::Memory) &&
                    out < ppi_.size() && ppi_[out] != 0) {
                    continue;
                }
                return false;
            }
            if (out != fault_.net && !encode_gate(good_, gate)) {
                return false;
            }
            if (out != fault_.net && !encode_gate(faulty_, gate)) {
                return false;
            }
            // The faulty driver for the fault site is deliberately absent: the
            // site is a cut in the faulty copy and its value is the forced unit.
            if (out == fault_.net && !encode_gate(good_, gate)) {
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
            add_xor(difference, good_[net], faulty_[net], false);
            differences.push_back(difference);
        }
        return solver_.add_clause(std::move(differences));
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

    SatFaultStatus replay_model() const {
        std::vector<sim::Logic4> values(netlist_.net_count(), sim::Logic4::X);
        for (db::NetId net = 0; net < netlist_.net_count(); ++net) {
            const bool ppi = net < ppi_.size() && ppi_[net] != 0;
            if (netlist_.driver[net] == db::kPrimaryInput || ppi) {
                values[net] =
                    solver_.model_value(good_[net]) ? sim::Logic4::One : sim::Logic4::Zero;
            }
        }
        sim::FaultResult outcome;
        const db::Status status = sim::simulate_scalar(netlist_, values, observables_,
                                                       std::span<const sim::Fault>(&fault_, 1),
                                                       std::span<sim::FaultResult>(&outcome, 1));
        if (!status.ok() || outcome.state != sim::FaultState::Detected) {
            return SatFaultStatus::Unknown;
        }
        return SatFaultStatus::Detected;
    }

    const db::FlatNetlist& netlist_;
    const sim::Fault& fault_;
    std::vector<db::NetId> observables_;
    // One flag per net: 1 when the net is a seeded scan-cell Q.
    std::vector<std::uint8_t> ppi_;
    const std::vector<db::CaseAssignment> constraints_;
    ISatSolver& solver_;
    std::vector<int> good_;
    std::vector<int> faulty_;
    SatNow now_ = nullptr;
    bool timed_out_ = false;
};

}  // namespace

SatFaultResult check_fault(const db::FlatNetlist& netlist, const sim::Fault& fault,
                           const std::span<const db::NetId> observables,
                           const std::size_t max_conflicts, const std::uint64_t max_time_ms,
                           const SatNow now, const std::span<const db::CaseAssignment> constraints,
                           const std::span<const db::NetId> ppi_nets) {
    const std::unique_ptr<ISatSolver> solver = make_internal_sat_solver();
    FaultMiter miter(netlist, fault, observables, now, constraints, *solver, ppi_nets);
    return miter.run(max_conflicts, max_time_ms);
}

std::unique_ptr<ISatSolver> make_internal_sat_solver() { return std::make_unique<CdclSolver>(); }

}  // namespace gmax::atpg
