#include "core/sim/fault_report.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/sim/logic.h"

namespace gmax::sim {
namespace {

std::string json_escape(const std::string_view text) {
    std::string out;
    out.push_back('"');
    for (const char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
        }
        switch (c) {
        case '\n':
            out += "\\n";
            continue;
        case '\r':
            out += "\\r";
            continue;
        case '\t':
            out += "\\t";
            continue;
        default:
            if (c < 0x20) {
                constexpr char kHex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(kHex[(c >> 4) & 0x0Fu]);
                out.push_back(kHex[c & 0x0Fu]);
            } else {
                out.push_back(raw);
            }
        }
    }
    out.push_back('"');
    return out;
}

db::NetId net_named(const db::FlatNetlist& netlist, const db::StringTable& strings,
                    const std::string_view name) {
    for (db::NetId net = 0; net < netlist.net_count(); ++net) {
        const db::StringId id = netlist.name_id[net];
        if (id < strings.size() && strings.at(id) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

std::string net_name(const db::FlatNetlist& netlist, const db::StringTable& strings,
                     const db::NetId net) {
    if (net >= netlist.net_count()) {
        return {};
    }
    const db::StringId id = netlist.name_id[net];
    if (id >= strings.size()) {
        return {};
    }
    return std::string(strings.at(id));
}

}  // namespace

FaultSimulationReport simulate_patterns(const db::FlatNetlist& netlist,
                                        const db::StringTable& strings,
                                        const std::span<const db::NetId> observables,
                                        const pattern::PatternSet& patterns,
                                        const std::span<const Fault> collapsed_faults,
                                        const std::span<const std::string> reasons) {
    FaultSimulationReport report;
    report.pattern_count = patterns.patterns.size();
    report.total_faults = collapsed_faults.size();
    report.faults.reserve(collapsed_faults.size());
    std::vector<Fault> remaining =
        std::vector<Fault>(collapsed_faults.begin(), collapsed_faults.end());
    std::vector<std::size_t> remaining_index;
    remaining_index.reserve(collapsed_faults.size());
    for (std::size_t index = 0; index < collapsed_faults.size(); ++index) {
        remaining_index.push_back(index);
        report.faults.push_back(PatternFaultResult{static_cast<std::uint32_t>(index),
                                                   collapsed_faults[index].net,
                                                   collapsed_faults[index].stuck == StuckValue::One,
                                                   false, db::kInvalidId, "not detected", ""});
    }
    (void)observables;

    for (std::size_t pattern_index = 0; pattern_index < patterns.patterns.size(); ++pattern_index) {
        if (remaining.empty()) {
            break;
        }
        const pattern::Pattern& item = patterns.patterns[pattern_index];
        std::vector<Logic4> values(netlist.net_count(), Logic4::X);
        for (const pattern::PatternDrive& drive : item.drive) {
            if (drive.value != Logic4::Zero && drive.value != Logic4::One) {
                continue;
            }
            const db::NetId net = net_named(netlist, strings, drive.name);
            if (net != db::kInvalidId) {
                values[net] = drive.value;
            }
        }
        for (const pattern::PatternPpi& seed : item.ppi) {
            if (seed.value != Logic4::Zero && seed.value != Logic4::One) {
                continue;
            }
            const db::NetId net = net_named(netlist, strings, seed.name);
            if (net != db::kInvalidId) {
                values[net] = seed.value;
            }
        }
        std::vector<db::NetId> pattern_observables;
        for (const pattern::PatternObservation& observation : item.observations) {
            if (observation.masked_cycle != pattern::kNoMaskCycle) {
                continue;
            }
            const db::NetId net = net_named(netlist, strings, observation.name);
            if (net != db::kInvalidId) {
                pattern_observables.push_back(net);
            }
        }
        if (pattern_observables.empty()) {
            continue;
        }
        std::vector<FaultResult> results(remaining.size());
        const db::Status status =
            simulate_scalar(netlist, values, pattern_observables, remaining, results);
        if (!status.ok()) {
            continue;
        }
        std::vector<Fault> next_remaining;
        std::vector<std::size_t> next_index;
        next_remaining.reserve(remaining.size());
        next_index.reserve(remaining.size());
        for (std::size_t position = 0; position < remaining.size(); ++position) {
            if (results[position].state == FaultState::Detected) {
                const std::size_t fault_index = remaining_index[position];
                report.faults[fault_index].detected = true;
                report.faults[fault_index].first_pattern =
                    static_cast<std::uint32_t>(pattern_index);
                report.faults[fault_index].status = "detected";
            } else {
                next_remaining.push_back(remaining[position]);
                next_index.push_back(remaining_index[position]);
            }
        }
        remaining = std::move(next_remaining);
        remaining_index = std::move(next_index);
    }

    for (std::size_t index = 0; index < report.faults.size(); ++index) {
        PatternFaultResult& result = report.faults[index];
        if (result.detected) {
            ++report.detected_faults;
            continue;
        }
        ++report.undetected_faults;
        std::string reason =
            index < reasons.size() && !reasons[index].empty() ? reasons[index] : "not detected";
        result.status = reason;
        if (reason.rfind("masked", 0) == 0) {
            ++report.masked_faults;
        }
        report.uncovered.push_back(UncoveredFault{result.index, result.net,
                                                  net_name(netlist, strings, result.net),
                                                  result.stuck_one, std::move(reason), ""});
    }
    return report;
}

FaultSimulationReport simulate_transition_patterns(
    const db::FlatNetlist& netlist, const db::StringTable& strings,
    const std::span<const db::NetId> observables, const pattern::PatternIr& patterns,
    const std::span<const TransitionFaultSpec> faults, const std::span<const std::string> reasons) {
    FaultSimulationReport report;
    report.fault_model = "transition";
    report.pattern_count = patterns.patterns.size();
    report.total_faults = faults.size();
    report.faults.reserve(faults.size());
    std::vector<std::size_t> remaining_index;
    remaining_index.reserve(faults.size());
    for (std::size_t index = 0; index < faults.size(); ++index) {
        remaining_index.push_back(index);
        const std::string kind = faults[index].slow_to_fall ? "slow-to-fall" : "slow-to-rise";
        report.faults.push_back(PatternFaultResult{static_cast<std::uint32_t>(index),
                                                   faults[index].net, faults[index].slow_to_fall,
                                                   false, db::kInvalidId, "not detected", kind});
    }

    std::vector<db::NetId> signal_nets(patterns.signals.size(), db::kInvalidId);
    for (std::size_t index = 0; index < patterns.signals.size(); ++index) {
        if (patterns.signals[index].direction == pattern::SignalDirection::Input) {
            signal_nets[index] = net_named(netlist, strings, patterns.signals[index].name);
        }
    }

    for (std::size_t pattern_index = 0; pattern_index < patterns.patterns.size(); ++pattern_index) {
        if (remaining_index.empty()) {
            break;
        }
        const pattern::IrPattern& item = patterns.patterns[pattern_index];
        if (item.cycles.size() < 2) {
            continue;
        }
        const auto seed_cycle = [&](const pattern::Cycle& cycle, std::vector<Logic4>& values) {
            values.assign(netlist.net_count(), Logic4::X);
            const std::size_t count = std::min(signal_nets.size(), cycle.drive.size());
            for (std::size_t index = 0; index < count; ++index) {
                const db::NetId net = signal_nets[index];
                if (net == db::kInvalidId || net >= values.size()) {
                    continue;
                }
                const Logic4 value = cycle.drive[index];
                if (value == Logic4::Zero || value == Logic4::One) {
                    values[net] = value;
                }
            }
        };
        std::vector<Logic4> launch_seed;
        std::vector<Logic4> capture_seed;
        seed_cycle(item.cycles[0], launch_seed);
        seed_cycle(item.cycles[1], capture_seed);
        std::vector<Logic4> launch_values = launch_seed;
        std::vector<Logic4> capture_values = capture_seed;
        if (!evaluate_preserving_memory(netlist, launch_values).ok() ||
            !evaluate_preserving_memory(netlist, capture_values).ok()) {
            continue;
        }

        std::vector<Fault> active_faults;
        std::vector<std::size_t> active_index;
        for (const std::size_t fault_index : remaining_index) {
            const TransitionFaultSpec& spec = faults[fault_index];
            if (spec.net >= netlist.net_count()) {
                continue;
            }
            const Logic4 launch_expected = spec.slow_to_fall ? Logic4::One : Logic4::Zero;
            const Logic4 capture_expected = spec.slow_to_fall ? Logic4::Zero : Logic4::One;
            if (launch_values[spec.net] != launch_expected ||
                capture_values[spec.net] != capture_expected) {
                continue;
            }
            active_faults.push_back(
                Fault{spec.net, spec.slow_to_fall ? StuckValue::One : StuckValue::Zero});
            active_index.push_back(fault_index);
        }
        if (active_faults.empty()) {
            continue;
        }
        // Only faults activated by this pair of frames are handed to the
        // bit-parallel capture simulator. It grades every remaining active
        // fault independently of ATPG annotations and evaluates at most one
        // word group per 64 faults.
        std::vector<Logic4> capture_for_sim = capture_seed;
        FaultSimulator simulator(netlist, active_faults, observables);
        const db::Status sim_status = simulator.simulate(capture_for_sim);
        std::vector<std::uint8_t> active_detected(active_faults.size(), 0);
        if (sim_status.ok()) {
            for (std::size_t position = 0; position < active_faults.size(); ++position) {
                active_detected[position] =
                    simulator.result(position).state == FaultState::Detected ? 1 : 0;
            }
        }
        std::vector<std::size_t> next_remaining;
        next_remaining.reserve(remaining_index.size());
        for (const std::size_t fault_index : remaining_index) {
            bool detected = false;
            for (std::size_t position = 0; position < active_index.size(); ++position) {
                if (active_index[position] == fault_index && active_detected[position] != 0) {
                    detected = true;
                    break;
                }
            }
            if (detected) {
                report.faults[fault_index].detected = true;
                report.faults[fault_index].first_pattern =
                    static_cast<std::uint32_t>(pattern_index);
                report.faults[fault_index].status = "detected";
            } else {
                next_remaining.push_back(fault_index);
            }
        }
        remaining_index = std::move(next_remaining);
    }

    for (std::size_t index = 0; index < report.faults.size(); ++index) {
        PatternFaultResult& result = report.faults[index];
        if (result.detected) {
            ++report.detected_faults;
            continue;
        }
        ++report.undetected_faults;
        std::string reason =
            index < reasons.size() && !reasons[index].empty() ? reasons[index] : "not detected";
        result.status = reason;
        if (reason.rfind("masked", 0) == 0) {
            ++report.masked_faults;
        }
        report.uncovered.push_back(
            UncoveredFault{result.index, result.net, net_name(netlist, strings, result.net),
                           result.stuck_one, std::move(reason), result.kind});
    }
    return report;
}

std::string fault_simulation_json(const FaultSimulationReport& report) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax-faultsim-1\"";
    out << ",\"design\":" << json_escape(report.design);
    out << ",\"fault_model\":" << json_escape(report.fault_model);
    out << ",\"pattern_count\":" << report.pattern_count;
    out << ",\"total_faults\":" << report.total_faults;
    out << ",\"detected_faults\":" << report.detected_faults;
    out << ",\"undetected_faults\":" << report.undetected_faults;
    out << ",\"masked_faults\":" << report.masked_faults;
    out << ",\"faults\":[";
    for (std::size_t index = 0; index < report.faults.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const PatternFaultResult& fault = report.faults[index];
        out << "{\"index\":" << fault.index << ",\"net\":" << fault.net
            << ",\"stuck\":" << (fault.stuck_one ? 1 : 0)
            << ",\"detected\":" << (fault.detected ? "true" : "false") << ",\"first_pattern\":";
        if (fault.first_pattern == db::kInvalidId) {
            out << "null";
        } else {
            out << fault.first_pattern;
        }
        out << ",\"status\":" << json_escape(fault.status);
        if (!fault.kind.empty()) {
            out << ",\"kind\":" << json_escape(fault.kind);
        }
        out << '}';
    }
    out << "],\"uncovered\":[";
    for (std::size_t index = 0; index < report.uncovered.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const UncoveredFault& fault = report.uncovered[index];
        out << "{\"index\":" << fault.index << ",\"net\":" << fault.net
            << ",\"name\":" << json_escape(fault.name) << ",\"stuck\":" << (fault.stuck_one ? 1 : 0)
            << ",\"reason\":" << json_escape(fault.reason);
        if (!fault.kind.empty()) {
            out << ",\"kind\":" << json_escape(fault.kind);
        }
        out << '}';
    }
    out << "]}";
    return out.str();
}

std::string uncovered_faults_text(const FaultSimulationReport& report) {
    std::ostringstream out;
    for (const UncoveredFault& fault : report.uncovered) {
        out << fault.index << ' ' << fault.net << ' ' << fault.name << ' ';
        if (!fault.kind.empty()) {
            out << fault.kind;
        } else {
            out << (fault.stuck_one ? "sa1" : "sa0");
        }
        out << ' ' << fault.reason << '\n';
    }
    return out.str();
}

}  // namespace gmax::sim
