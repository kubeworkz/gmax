#include "core/pattern/compact.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/atpg/logic5.h"
#include "core/atpg/podem.h"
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

// Seeds the frame's values from a pattern's drive and PPI values. A known name
// is written; an X stays X, which is the unseeded value.
void seed_values(const db::FlatNetlist& netlist, const db::StringTable& strings,
                 const FrameView& frame, std::vector<sim::Logic4>& values) {
    for (const PatternDrive& entry : frame.drive) {
        const NetId net = net_named(netlist, strings, entry.name);
        if (net != db::kInvalidId && sim::logic4_known(entry.value)) {
            values[net] = entry.value;
        }
    }
    for (const PatternPpi& entry : frame.ppi) {
        const NetId net = net_named(netlist, strings, entry.name);
        if (net != db::kInvalidId && sim::logic4_known(entry.value)) {
            values[net] = entry.value;
        }
    }
}

// The observation expected values come from a fresh good-machine simulation of
// the pattern's frame; a masked observation and an unknown observation stay X.
void recompute_observations(const db::FlatNetlist& netlist, const db::StringTable& strings,
                            const FrameView& frame, Pattern& pattern) {
    std::vector<sim::Logic4> values(netlist.net_count(), sim::Logic4::X);
    seed_values(netlist, strings, frame, values);
    const db::Status evaluated = sim::evaluate(netlist, values);
    for (PatternObservation& observation : pattern.observations) {
        observation.expected = sim::Logic4::X;
        if (observation.masked_cycle != kNoMaskCycle || !evaluated.ok()) {
            continue;
        }
        const NetId net = net_named(netlist, strings, observation.name);
        if (net != db::kInvalidId && net < values.size() && sim::logic4_known(values[net])) {
            observation.expected = values[net];
        }
    }
}

sim::Logic4 good_value(const atpg::Logic5 value) {
    switch (atpg::logic5_good(value)) {
    case 0:
        return sim::Logic4::Zero;
    case 1:
        return sim::Logic4::One;
    default:
        return sim::Logic4::X;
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
    for (const PatternDrive& entry : a.frame.drive) {
        if (const sim::Logic4* other = value_named(b.frame.drive, entry.name)) {
            if (conflict(entry.value, *other)) {
                return false;
            }
        }
    }
    for (const PatternPpi& entry : a.frame.ppi) {
        if (const sim::Logic4* other = value_named(b.frame.ppi, entry.name)) {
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
    out.frame.drive = merge_drive(a.frame.drive, b.frame.drive);
    out.frame.ppi = merge_ppi(a.frame.ppi, b.frame.ppi);
    merged.drive = out.frame.drive;
    merged.ppi = out.frame.ppi;

    // The expected values come from a fresh good-machine simulation of the merged
    // frame: a merged drive changes every internal value. The observation layout,
    // names and mask cycles stay the frame's; a masked observation keeps X.
    merged.observations = lower.observations;
    recompute_observations(netlist, strings, out.frame, merged);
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
    seed_values(netlist, strings, candidate.frame, values);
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
                               const GradedFrame& frame,
                               const std::span<const MergeCandidate> candidates,
                               const std::span<const GradedFault> faults,
                               const std::chrono::milliseconds time_cap) {
    CompactResult result;
    const std::size_t count = candidates.size();
    std::vector<MergeCandidate> work(candidates.begin(), candidates.end());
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

AbsorbOutcome absorb(const db::FlatNetlist& netlist, const db::StringTable& strings,
                     const GradedFrame& frame, const MergeCandidate& candidate,
                     const GradedFault& objective, const std::span<const GradedFault> faults,
                     const atpg::PodemBudget& budget) {
    AbsorbOutcome out;
    out.candidate = candidate;
    // The frame view's fixed values become hard constraints for the search, and
    // the PPIs it names are the free sources it may still set.
    std::vector<db::CaseAssignment> constraints;
    std::vector<NetId> ppi_nets;
    for (const PatternPpi& entry : candidate.frame.ppi) {
        const NetId net = net_named(netlist, strings, entry.name);
        if (net == db::kInvalidId) {
            continue;
        }
        ppi_nets.push_back(net);
        if (sim::logic4_known(entry.value)) {
            constraints.push_back({net, entry.value == sim::Logic4::One});
        }
    }
    for (const PatternDrive& entry : candidate.frame.drive) {
        const NetId net = net_named(netlist, strings, entry.name);
        if (net == db::kInvalidId || !sim::logic4_known(entry.value)) {
            continue;
        }
        constraints.push_back({net, entry.value == sim::Logic4::One});
    }

    const atpg::PodemResult search = atpg::run_podem(
        netlist, objective.fault, frame.observation_nets, budget, constraints, ppi_nets);
    if (search.status != atpg::PodemStatus::Detected) {
        return out;
    }

    // Fold the search's newly specified values into the candidate; a value that
    // disagrees with what the pattern already fixed makes the objective
    // unabsorbable.
    MergeCandidate trial = candidate;
    bool agrees = true;
    const auto fold = [&](auto& entries) {
        for (auto& entry : entries) {
            const NetId net = net_named(netlist, strings, entry.name);
            if (net == db::kInvalidId || net >= search.values.size()) {
                continue;
            }
            const atpg::Logic5 value = search.values[net];
            if (!atpg::logic5_known(value)) {
                continue;
            }
            const sim::Logic4 good = good_value(value);
            if (!sim::logic4_known(good)) {
                continue;
            }
            if (sim::logic4_known(entry.value)) {
                if (entry.value != good) {
                    agrees = false;
                    return;
                }
            } else {
                entry.value = good;
            }
        }
    };
    fold(trial.frame.drive);
    fold(trial.frame.ppi);
    if (!agrees) {
        return out;
    }

    Pattern& absorbed = trial.pattern;
    absorbed.drive = trial.frame.drive;
    absorbed.ppi = trial.frame.ppi;
    absorbed.covers.push_back(objective.id);
    std::sort(absorbed.covers.begin(), absorbed.covers.end());
    absorbed.covers.erase(std::unique(absorbed.covers.begin(), absorbed.covers.end()),
                          absorbed.covers.end());
    recompute_observations(netlist, strings, trial.frame, absorbed);

    std::vector<GradedFault> covered;
    for (const std::uint32_t id : absorbed.covers) {
        if (const GradedFault* fault = fault_with_id(faults, id)) {
            covered.push_back(*fault);
        } else if (id == objective.id) {
            covered.push_back(objective);
        } else {
            return out;
        }
    }
    const std::vector<std::uint32_t> detected =
        evaluate_pattern(netlist, strings, frame, trial, covered);
    if (detected.size() != covered.size()) {
        return out;
    }

    out.candidate = std::move(trial);
    out.absorbed = true;
    return out;
}

AbsorbResult absorb_patterns(const db::FlatNetlist& netlist, const db::StringTable& strings,
                             const GradedFrame& frame,
                             const std::span<const MergeCandidate> candidates,
                             const std::span<const GradedFault> faults,
                             const atpg::PodemBudget& budget, const std::size_t objective_cap,
                             const std::chrono::milliseconds time_cap) {
    AbsorbResult result;
    std::vector<MergeCandidate> work(candidates.begin(), candidates.end());

    // Objective faults in fault-id order, independent of the order the caller's
    // span gives them.
    std::vector<const GradedFault*> objectives;
    objectives.reserve(faults.size());
    for (const GradedFault& fault : faults) {
        objectives.push_back(&fault);
    }
    std::stable_sort(
        objectives.begin(), objectives.end(),
        [](const GradedFault* left, const GradedFault* right) { return left->id < right->id; });

    std::stable_sort(work.begin(), work.end(),
                     [](const MergeCandidate& left, const MergeCandidate& right) {
                         return left.pattern.id < right.pattern.id;
                     });

    // `covered` is what the patterns finalised so far prove. A pattern tries to
    // absorb the detected faults no earlier pattern covers and it does not cover
    // itself; after the pattern's pass, its every covered fault that no earlier
    // pattern covers keeps it alive, otherwise it is redundant and is dropped.
    std::vector<std::uint32_t> covered;
    const auto is_covered = [&](const std::uint32_t id) {
        return std::binary_search(covered.begin(), covered.end(), id);
    };
    const auto add_covered = [&](const std::vector<std::uint32_t>& ids) {
        covered.insert(covered.end(), ids.begin(), ids.end());
        std::sort(covered.begin(), covered.end());
        covered.erase(std::unique(covered.begin(), covered.end()), covered.end());
    };

    const auto start = std::chrono::steady_clock::now();
    bool stopped = false;
    for (MergeCandidate& candidate : work) {
        if (!stopped) {
            std::size_t attempted = 0;
            for (const GradedFault* objective : objectives) {
                if (attempted >= objective_cap) {
                    break;
                }
                if (time_cap.count() <= 0 || std::chrono::steady_clock::now() - start >= time_cap) {
                    stopped = true;
                    break;
                }
                if (is_covered(objective->id) ||
                    std::find(candidate.pattern.covers.begin(), candidate.pattern.covers.end(),
                              objective->id) != candidate.pattern.covers.end()) {
                    continue;
                }
                ++attempted;
                // Bound the search by the wall-clock time left in the pass, so one
                // objective cannot spend the whole cap on its own.
                atpg::PodemBudget call_budget = budget;
                const auto remaining =
                    time_cap - std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - start);
                const std::uint64_t remaining_ms =
                    remaining.count() > 0 ? static_cast<std::uint64_t>(remaining.count()) : 1;
                if (call_budget.max_time_ms == 0 || call_budget.max_time_ms > remaining_ms) {
                    call_budget.max_time_ms = remaining_ms;
                }
                AbsorbOutcome outcome =
                    absorb(netlist, strings, frame, candidate, *objective, faults, call_budget);
                if (!outcome.absorbed) {
                    continue;
                }
                candidate = std::move(outcome.candidate);
                ++result.absorbed;
            }
        }
        const Pattern& pattern = candidate.pattern;
        const bool redundant = std::all_of(pattern.covers.begin(), pattern.covers.end(),
                                           [&](const std::uint32_t id) { return is_covered(id); });
        if (redundant) {
            continue;
        }
        add_covered(pattern.covers);
        result.patterns.push_back(pattern);
    }
    std::stable_sort(result.patterns.begin(), result.patterns.end(),
                     [](const Pattern& left, const Pattern& right) { return left.id < right.id; });
    return result;
}

}  // namespace gmax::pattern
