#pragma once

#include <string>

#include "core/db/flat.h"
#include "core/db/string_table.h"
#include "core/pattern/pattern.h"

namespace gmax::pattern {

// Why a recorded pattern did or did not reproduce its fault. A pattern carries
// the PPI values the search seeded, so replay seeds mapped scan-cell state from
// them; a state whose value the record does not carry still makes replay report
// NeedsStateSeeding instead of claiming a detection.
enum class ReplayStatus : std::uint8_t {
    Detected,
    // The drive and the recorded PPI seeds leave an unmasked observation unknown.
    // That is the value a state seed supplies, whether the fault itself sits
    // behind a state element or only the observation does, so the pattern is a
    // claim still missing a seed rather than a broken vector.
    NeedsStateSeeding,
    // The drive is complete at the fault site but the recorded fault is not
    // detected at an unmasked observation, or an expected value disagrees.
    Undetected,
    // The pattern or the design cannot be resolved (unknown signal, bad net).
    Invalid,
};

struct ReplayResult {
    ReplayStatus status = ReplayStatus::Invalid;
    // Names the observation, signal or expectation that decided the status. Empty
    // only for Detected.
    std::string detail;
};

// Replays one pattern against a netlist: the drive plane seeds the primary
// inputs and the recorded PPI values seed their nets (X is a don't-care), the
// good machine is evaluated, the fault is injected, and only observations the
// capture mask left alone are compared. The
// semantics are the conservative ones of sim::simulate_scalar -- a fault is
// detected only when both sides are known and differ -- so a pattern that needs
// state seeding returns NeedsStateSeeding instead of being counted as detected.
ReplayResult replay_pattern(const db::FlatNetlist& netlist, const db::StringTable& strings,
                            const Pattern& pattern);

}  // namespace gmax::pattern
