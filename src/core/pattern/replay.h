#pragma once

#include <string>

#include "core/db/flat.h"
#include "core/db/string_table.h"
#include "core/pattern/pattern.h"

namespace gmax::pattern {

// Why a recorded pattern did or did not reproduce its fault. The distinction is
// the documented limit of this IR slice: a pattern whose fault site is a state
// element's output cannot be replayed from the drive plane alone, because the
// run assumed a seeded value the record does not carry.
enum class ReplayStatus : std::uint8_t {
    Detected,
    // The drive leaves an unmasked observation unknown. That is the value a state
    // seed supplies, whether the fault itself sits behind a state element or only
    // the observation does, so the pattern is a claim still missing a seed rather
    // than a broken vector.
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
// inputs (X is a don't-care), the good machine is evaluated, the fault is
// injected, and only observations the capture mask left alone are compared. The
// semantics are the conservative ones of sim::simulate_scalar -- a fault is
// detected only when both sides are known and differ -- so a pattern that needs
// state seeding returns NeedsStateSeeding instead of being counted as detected.
ReplayResult replay_pattern(const db::FlatNetlist& netlist, const db::StringTable& strings,
                            const Pattern& pattern);

}  // namespace gmax::pattern
