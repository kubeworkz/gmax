#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/atpg/podem.h"
#include "core/db/flat.h"
#include "core/db/string_table.h"
#include "core/pattern/pattern.h"
#include "core/sim/fault.h"

namespace gmax::pattern {

// WP-106: the graded capture frame's seed view, built from the scan frames and
// the values the search assigned. `drive` is the cycle's primary-input plane;
// `ppi` lists the seedable pseudo-primary inputs in capture-frame order. This is
// the only seed source compaction reads; `Pattern` carries the report copies.
struct FrameView {
    std::vector<PatternDrive> drive;
    std::vector<PatternPpi> ppi;
};

// One pattern plus the frame view its seeds and re-grade use.
struct MergeCandidate {
    Pattern pattern;
    FrameView frame;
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
                               const GradedFrame& frame, std::span<const MergeCandidate> candidates,
                               std::span<const GradedFault> faults,
                               std::chrono::milliseconds time_cap = kDefaultMergeCap);

// WP-105 slice 3: one pattern's attempt to absorb one already-detected objective
// fault. The search runs under the values the pattern already fixes (drive and
// PPI) as hard constraints; when it detects the objective, newly specified values
// are folded in, the observations are recomputed, and the whole covered set is
// re-graded. A conflicting value, a missed detection, or a failed re-grade leaves
// `absorbed` false and returns the candidate unchanged.
struct AbsorbOutcome {
    bool absorbed = false;
    MergeCandidate candidate;
};

AbsorbOutcome absorb(const db::FlatNetlist& netlist, const db::StringTable& strings,
                     const GradedFrame& frame, const MergeCandidate& candidate,
                     const GradedFault& objective, std::span<const GradedFault> faults,
                     const atpg::PodemBudget& budget = {});

// The dynamic pass over a run's patterns in fault-id order: for each pattern, for
// each uncovered fault in fault-id order, up to a per-pattern objective cap and a
// wall-clock cap, try `absorb`. After the pass a pattern whose every covered fault
// is already covered by an earlier surviving pattern is dropped, so the covered
// set stays the same while the count falls.
struct AbsorbResult {
    std::vector<Pattern> patterns;
    std::size_t absorbed = 0;
};

// Per-pattern cap on absorb attempts and wall-clock cap of the pass, architecture
// 9.8. A zero or negative wall-clock cap stops before the first attempt; a zero
// objective cap allows no attempt.
inline constexpr std::size_t kDefaultAbsorbObjectives = 32;
inline constexpr std::chrono::milliseconds kDefaultAbsorbCap{5000};

AbsorbResult absorb_patterns(const db::FlatNetlist& netlist, const db::StringTable& strings,
                             const GradedFrame& frame, std::span<const MergeCandidate> candidates,
                             std::span<const GradedFault> faults,
                             const atpg::PodemBudget& budget = {},
                             std::size_t objective_cap = kDefaultAbsorbObjectives,
                             std::chrono::milliseconds time_cap = kDefaultAbsorbCap);

}  // namespace gmax::pattern
