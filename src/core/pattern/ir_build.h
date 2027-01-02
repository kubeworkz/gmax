#pragma once

#include <span>
#include <vector>

#include "core/db/db.h"
#include "core/dft/capture.h"
#include "core/dft/scan_frame.h"
#include "core/dft/scan_map.h"
#include "core/pattern/ir.h"
#include "core/pattern/pattern.h"

namespace gmax::pattern {

// WP-106: builds the canonical IR from a run's recorded pattern set and the
// inputs that produced it. The scan-frame section consumes scan::ScanFrame
// directly (WP-104's model), so the IR inherits the frame sequence, PPI/PPO
// positions and masks instead of keeping a second representation.
//
// The top-level signal map is the design's ports in declaration order, mapped by
// the `logical-1` pin map (pin name equal to logical name). A scan chain's cells
// are named by the net that drives them, as the scan map names them.
//
// What the record can supply is copied; what it cannot is X, never an invented 0
// or 1: a load frame lists the PPI nets in chain order and takes each bit from
// the pattern's recorded PPI seed value (X when the search left the PPI
// unassigned, and masked when the frame already marks the seed Unknown). Unload
// and capture frame values come from the pattern's observations and carry the
// observation's capture mask.
PatternIr build_pattern_ir(const db::DesignDb& database, const dft::CaptureProcedure& procedure,
                           const scan::ChainMap& chain_map,
                           const std::vector<scan::ScanFrame>& frames, const PatternSet& set,
                           std::span<const sim::Fault> collapsed_faults);

}  // namespace gmax::pattern
