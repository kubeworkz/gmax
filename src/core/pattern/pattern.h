#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/sim/fault.h"
#include "core/sim/logic.h"

namespace gmax::pattern {

// ADR-010's pattern IR, smallest slice: one combinational compare frame per
// detected fault. A pattern carries the cycle and group it compares in, the
// input drive, its observation points with expected values, and the capture mask
// ADR-013 section 2 records on the cycle and observation it applies to.
//
// The slice deliberately omits what no engine can fill yet: scan frames (chain,
// bit order, load/unload), timing sets (the procedure's hash covers them), and
// state seeding. A pattern is therefore a claim about the frame the run graded,
// not yet a vector a state-seeded replay can reproduce; scan frames close that.

// A drive entry: a top-level input by logical name and its value. X is a
// don't-care, never a substituted 0 or 1 (architecture 12.4).
struct PatternDrive {
    std::string name;
    sim::Logic4 value = sim::Logic4::X;

    friend bool operator==(const PatternDrive&, const PatternDrive&) = default;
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

// One pattern: the vector that proves one detected fault, in the frame the run
// graded. `cycle` indexes the procedure cycle the frame compares in and `group`
// the group inside that cycle; the set carries the procedure hash, so a pattern
// never restates the timing.
struct Pattern {
    // The collapsed-fault index the pattern was computed for. Stable across runs
    // and thread counts because that list order is deterministic (ADR-011).
    std::uint32_t id = 0;
    sim::Fault fault;
    std::string fault_name;
    std::uint32_t cycle = 0;
    std::uint32_t group = 0;
    // Top-level inputs in design order. A clock the cycle pulses is still listed;
    // its value is the group's, not the vector's.
    std::vector<PatternDrive> drive;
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
