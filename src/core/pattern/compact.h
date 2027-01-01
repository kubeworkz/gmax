#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/db/flat.h"
#include "core/db/string_table.h"
#include "core/pattern/pattern.h"
#include "core/sim/fault.h"

namespace gmax::pattern {

// WP-105 slice 2: one pattern plus the graded capture frame's pseudo-primary
// inputs and the values the search assigned them. Today the record carries both
// (`drive` for inputs, `ppi` for frame seeds), so the candidate wraps the record;
// WP-106's frame lands here and replaces the seed source in one place.
struct MergeCandidate {
    Pattern pattern;
};

// One detected fault the re-grade checks, keyed by its collapsed-fault id.
struct GradedFault {
    std::uint32_t id = 0;
    sim::Fault fault;
};

// The graded capture frame's comparison points: the run's graded observation
// list, already without the observations its mask removed. Re-grading compares
// against exactly this list, never a second derivation of it.
struct GradedFrame {
    std::vector<db::NetId> observation_nets;
};

// True when both candidates compare in the same cycle and group and agree
// wherever both specify a value: X is compatible with anything, so filling a
// don't-care is never needed to unlock a merge.
bool compatible(const MergeCandidate& a, const MergeCandidate& b);

// Merges two compatible candidates: the representative is the lower fault id,
// `covers` is the sorted union, and each value both specify or only one specifies
// becomes the merged value. The observations are recomputed from a fresh
// simulation of the merged frame, never union-ed.
MergeCandidate merge(const db::FlatNetlist& netlist, const db::StringTable& strings,
                     const MergeCandidate& a, const MergeCandidate& b);

// Scalar simulation of one frame from the candidate's drive and PPI values
// through the graded observation list. Returns the ids of `faults` the frame
// detects, in the order `faults` gives them.
std::vector<std::uint32_t> evaluate_pattern(const db::FlatNetlist& netlist,
                                            const db::StringTable& strings,
                                            const GradedFrame& frame,
                                            const MergeCandidate& candidate,
                                            std::span<const GradedFault> faults);

// The greedy merge pass over a run's patterns in fault-id order.
struct CompactResult {
    std::vector<Pattern> patterns;
    std::size_t merged = 0;
    std::size_t refused = 0;
};

// Wall-clock cap of the merge pass: the pass stops trying pairs once it is spent
// and keeps the patterns it produced so far (architecture 9.8).
inline constexpr std::chrono::milliseconds kDefaultMergeCap{5000};

CompactResult compact_patterns(const db::FlatNetlist& netlist, const db::StringTable& strings,
                               const GradedFrame& frame, std::span<const Pattern> patterns,
                               std::span<const GradedFault> faults,
                               std::chrono::milliseconds time_cap = kDefaultMergeCap);

}  // namespace gmax::pattern
