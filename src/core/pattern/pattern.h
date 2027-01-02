#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/sim/fault.h"
#include "core/sim/logic.h"

namespace gmax::pattern {

// ADR-010's pattern IR, smallest slice: one combinational compare frame per
// detected fault. A pattern carries the cycle and group it compares in, the
// input drive, the PPI values the search seeded, its observation points with
// expected values, and the capture mask ADR-013 section 2 records on the cycle
// and observation it applies to.
//
// The slice deliberately omits what no engine can fill yet: scan frames (chain,
// bit order, load/unload) and timing sets (the procedure's hash covers them).
// The PPI values are what the load frame shifts in, so a state-seeded replay can
// seed the same state the graded run assumed.

// A drive entry: a top-level input by logical name and its value. X is a
// don't-care, never a substituted 0 or 1 (architecture 12.4).
struct PatternDrive {
    std::string name;
    sim::Logic4 value = sim::Logic4::X;

    friend bool operator==(const PatternDrive&, const PatternDrive&) = default;
};

// One pseudo-primary input value the search seeded: a mapped scan cell's Q net
// and the value PODEM gave it. X means the search left the PPI unassigned, a
// don't-care never substituted with a 0 or 1 (architecture 12.4).
struct PatternPpi {
    std::string name;
    sim::Logic4 value = sim::Logic4::X;

    friend bool operator==(const PatternPpi&, const PatternPpi&) = default;
};

// Value of `masked_cycle` for an observation the capture mask leaves alone.
inline constexpr std::uint32_t kNoMaskCycle = 0xFFFFFFFFu;

// One observation point of the frame. `expected` is the fault-free value at that
// point; X means it is unknown, so the point cannot be compared. `masked_cycle`
// is ADR-013 section 2's mask: the capture cycle whose masked domain forced this
// observation to X, so a replay drops the comparison instead of inventing a
// value for it, or `kNoMaskCycle` when the observation is not masked.
struct PatternObservation {
    std::string name;
    sim::Logic4 expected = sim::Logic4::X;
    std::uint32_t masked_cycle = kNoMaskCycle;

    friend bool operator==(const PatternObservation&, const PatternObservation&) = default;
};

// One pattern: the vector that proves one or more detected faults, in the frame
// the run graded. `cycle` indexes the procedure cycle the frame compares in and
// `group` the group inside that cycle; the set carries the procedure hash, so a
// pattern never restates the timing.
struct Pattern {
    // The collapsed-fault index the pattern was computed for. Stable across runs
    // and thread counts because that list order is deterministic (ADR-011).
    std::uint32_t id = 0;
    sim::Fault fault;
    std::string fault_name;
    // WP-105 slice 1: the collapsed-fault ids this pattern proves, ascending.
    // Before compaction that is one id, and `id` is always the lowest covered id.
    std::vector<std::uint32_t> covers;
    std::uint32_t cycle = 0;
    std::uint32_t group = 0;
    // Top-level inputs in design order. A clock the cycle pulses is still listed;
    // its value is the group's, not the vector's.
    std::vector<PatternDrive> drive;
    // Seedable PPIs the search assigned, in chain order: the values the load
    // frame shifts in and a state-seeded replay applies before evaluation.
    std::vector<PatternPpi> ppi;
    // The design's observation points in declaration order, masked ones included,
    // so the mask is recorded beside the value it suppresses.
    std::vector<PatternObservation> observations;

    friend bool operator==(const Pattern&, const Pattern&) = default;
};

struct PatternSet {
    // Eight hex digits of the capture procedure hash the mask came from.
    std::string capture_hash;
    // The masked domains, bytewise sorted, as ADR-013 section 2 names them. The
    // procedure hash and these names together identify the cycles that masked.
    std::vector<std::string> masked_domains;
    // Ordered by `id`, one per detected fault PODEM produced a vector for. A fault
    // the SAT closer resolved has no vector and therefore no pattern.
    std::vector<Pattern> patterns;

    friend bool operator==(const PatternSet&, const PatternSet&) = default;
};

}  // namespace gmax::pattern
