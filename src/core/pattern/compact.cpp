#include "core/pattern/compact.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/db/ids.h"
#include "core/sim/fault.h"
#include "core/sim/logic.h"

namespace gmax::pattern {
namespace {

using db::NetId;

NetId net_named(const db::FlatNetlist& netlist, const db::StringTable& strings,
                const std::string& name) {
    for (NetId net = 0; net < netlist.net_count(); ++net) {
        if (strings.at(netlist.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

// Only two known opposite values conflict; X (and the unsupported Z) agree with
// anything, so no don't-care is ever filled to unlock a merge.
bool conflict(const sim::Logic4 left, const sim::Logic4 right) {
    return sim::logic4_known(left) && sim::logic4_known(right) && left != right;
}

sim::Logic4 merged_value(const sim::Logic4 left, const sim::Logic4 right) {
    if (sim::logic4_known(left)) {
        return left;
    }
    if (sim::logic4_known(right)) {
        return right;
    }
    return sim::Logic4::X;
}

const sim::Logic4* value_named(const std::vector<PatternDrive>& drive, const std::string& name) {
    for (const PatternDrive& entry : drive) {
        if (entry.name == name) {
            return &entry.value;
        }
    }
    return nullptr;
}

const sim::Logic4* value_named(const std::vector<PatternPpi>& ppi, const std::string& name) {
    for (const PatternPpi& entry : ppi) {
        if (entry.name == name) {
            return &entry.value;
        }
    }
    return nullptr;
}

std::vector<PatternDrive> merge_drive(const std::vector<PatternDrive>& left,
                                      const std::vector<PatternDrive>& right) {
    std::vector<PatternDrive> out = left;
    for (PatternDrive& entry : out) {
        if (const sim::Logic4* other = value_named(right, entry.name)) {
            entry.value = merged_value(entry.value, *other);
        }
    }
    return out;
}

std::vector<PatternPpi> merge_ppi(const std::vector<PatternPpi>& left,
                                  const std::vector<PatternPpi>& right) {
    std::vector<PatternPpi> out = left;
    for (PatternPpi& entry : out) {
        if (const sim::Logic4* other = value_named(right, entry.name)) {
            entry.value = merged_value(entry.value, *other);
        }
    }
    return out;
}

// Seeds the frame's values from the candidate's drive and PPI values. A known
// name is written; an X stays X, which is the unseeded value.
void seed_values(const db::FlatNetlist& netlist, const db::StringTable& strings,
                 const MergeCandidate& candidate, std::vector<sim::Logic4>& values) {
    for (const PatternDrive& entry : candidate.pattern.drive) {
        const NetId net = net_named(netlist, strings, entry.name);
        if (net != db::kInvalidId && sim::logic4_known(entry.value)) {
            values[net] = entry.value;
        }
    }
    for (const PatternPpi& entry : candidate.pattern.ppi) {
        const NetId net = net_named(netlist, strings, entry.name);
        if (net != db::kInvalidId && sim::logic4_known(entry.value)) {
            values[net] = entry.value;
        }
    }
}

const GradedFault* fault_with_id(const std::span<const GradedFault> faults,
                                 const std::uint32_t id) {
    for (const GradedFault& fault : faults) {
        if (fault.id == id) {
            return &fault;
        }
    }
    return nullptr;
}

}  // namespace

bool compatible(const MergeCandidate& a, const MergeCandidate& b) {
    if (a.pattern.cycle != b.pattern.cycle || a.pattern.group != b.pattern.group) {
        return false;
    }
    for (const PatternDrive& entry : a.pattern.drive) {
        if (const sim::Logic4* other = value_named(b.pattern.drive, entry.name)) {
            if (conflict(entry.value, *other)) {
                return false;
            }
        }
    }
    for (const PatternPpi& entry : a.pattern.ppi) {
        if (const sim::Logic4* other = value_named(b.pattern.ppi, entry.name)) {
            if (conflict(entry.value, *other)) {
                return false;
            }
        }
    }
    return true;
}

MergeCandidate merge(const db::FlatNetlist& netlist, const db::StringTable& strings,
                     const MergeCandidate& a, const MergeCandidate& b) {
    const Pattern& lower = a.pattern.id <= b.pattern.id ? a.pattern : b.pattern;
    MergeCandidate out;
    Pattern& merged = out.pattern;
    merged.id = lower.id;
    merged.fault = lower.fault;
    merged.fault_name = lower.fault_name;
    merged.covers = a.pattern.covers;
    merged.covers.insert(merged.covers.end(), b.pattern.covers.begin(), b.pattern.covers.end());
    std::sort(merged.covers.begin(), merged.covers.end());
    merged.covers.erase(std::unique(merged.covers.begin(), merged.covers.end()),
                        merged.covers.end());
    merged.cycle = lower.cycle;
    merged.group = lower.group;
    merged.drive = merge_drive(a.pattern.drive, b.pattern.drive);
    merged.ppi = merge_ppi(a.pattern.ppi, b.pattern.ppi);

    // The expected values come from a fresh good-machine simulation of the merged
    // frame: a merged drive changes every internal value. The observation layout,
    // names and mask cycles stay the frame's; a masked observation keeps X.
    std::vector<sim::Logic4> values(netlist.net_count(), sim::Logic4::X);
    seed_values(netlist, strings, out, values);
    const db::Status evaluated = sim::evaluate(netlist, values);
    merged.observations = lower.observations;
    for (PatternObservation& observation : merged.observations) {
        observation.expected = sim::Logic4::X;
        if (observation.masked_cycle != kNoMaskCycle || !evaluated.ok()) {
            continue;
        }
        const NetId net = net_named(netlist, strings, observation.name);
        if (net != db::kInvalidId && net < values.size() && sim::logic4_known(values[net])) {
            observation.expected = values[net];
        }
    }
    return out;
}

std::vector<std::uint32_t> evaluate_pattern(const db::FlatNetlist& netlist,
                                            const db::StringTable& strings,
                                            const GradedFrame& frame,
                                            const MergeCandidate& candidate,
                                            const std::span<const GradedFault> faults) {
    std::vector<std::uint32_t> detected;
    if (faults.empty()) {
        return detected;
    }
    std::vector<sim::Logic4> values(netlist.net_count(), sim::Logic4::X);
    seed_values(netlist, strings, candidate, values);
    std::vector<sim::Fault> flat_faults;
    flat_faults.reserve(faults.size());
    for (const GradedFault& fault : faults) {
        flat_faults.push_back(fault.fault);
    }
    std::vector<sim::FaultResult> results(faults.size());
    const db::Status simulated =
        sim::simulate_scalar(netlist, values, frame.observation_nets, flat_faults, results);
    if (!simulated.ok()) {
        return detected;
    }
    for (std::size_t index = 0; index < faults.size(); ++index) {
        if (results[index].state == sim::FaultState::Detected) {
            detected.push_back(faults[index].id);
        }
    }
    return detected;
}

CompactResult compact_patterns(const db::FlatNetlist& netlist, const db::StringTable& strings,
                               const GradedFrame& frame, const std::span<const Pattern> patterns,
                               const std::span<const GradedFault> faults,
                               const std::chrono::milliseconds time_cap) {
    CompactResult result;
    const std::size_t count = patterns.size();
    std::vector<MergeCandidate> work;
    work.reserve(count);
    for (const Pattern& pattern : patterns) {
        work.push_back(MergeCandidate{pattern});
    }
    std::vector<char> alive(count, 1);
    const auto start = std::chrono::steady_clock::now();
    bool stopped = false;
    for (std::size_t i = 0; i < count && !stopped; ++i) {
        if (alive[i] == 0) {
            continue;
        }
        for (std::size_t j = i + 1; j < count; ++j) {
            if (time_cap.count() > 0 && std::chrono::steady_clock::now() - start >= time_cap) {
                stopped = true;
                break;
            }
            if (alive[j] == 0 || !compatible(work[i], work[j])) {
                continue;
            }
            MergeCandidate merged = merge(netlist, strings, work[i], work[j]);
            std::vector<GradedFault> covered;
            bool known = true;
            for (const std::uint32_t id : merged.pattern.covers) {
                if (const GradedFault* fault = fault_with_id(faults, id)) {
                    covered.push_back(*fault);
                } else {
                    known = false;
                    break;
                }
            }
            const std::vector<std::uint32_t> detected =
                known ? evaluate_pattern(netlist, strings, frame, merged, covered)
                      : std::vector<std::uint32_t>();
            if (known && detected.size() == covered.size()) {
                work[i] = std::move(merged);
                alive[j] = 0;
                ++result.merged;
            } else {
                ++result.refused;
            }
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (alive[i] != 0) {
            result.patterns.push_back(std::move(work[i].pattern));
        }
    }
    std::stable_sort(result.patterns.begin(), result.patterns.end(),
                     [](const Pattern& left, const Pattern& right) { return left.id < right.id; });
    return result;
}

}  // namespace gmax::pattern
