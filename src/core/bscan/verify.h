#pragma once

#include <string>
#include <vector>

#include "core/bscan/bsdl.h"
#include "core/bscan/cells.h"
#include "core/bscan/drc.h"
#include "core/bscan/tap.h"
#include "core/bscan/vectors.h"
#include "core/db/design.h"

namespace gmax::bscan {

// WP-506: boundary-scan verification. Runs the TAP FSM and IDCODE/instruction
// scans, validates the BSDL, generates and replays the EXTEST and
// SAMPLE/PRELOAD vectors against the board model with every injected fault,
// inserts the boundary-scan netlist and replays the generated vectors on the
// inserted netlist through the TAP, and reports the boundary-scan DRC result.
// The inserted-netlist replay does not prove functional-mode bypass equivalence.

struct VerifyCheck {
    std::string name;
    bool ok = false;
    std::string detail;
};

struct VerifyReport {
    bool ok = false;
    std::vector<VerifyCheck> checks;
    std::size_t faults = 0;
    std::size_t detected_faults = 0;
};

VerifyReport verify_bscan(const db::Design& design, const BoundaryScan& bsr,
                          const BoardModel& board, const BsdlOptions& bsdl_options,
                          const std::vector<TapConfig>& tap_cases, const Report& drc_report,
                          const PackageMap* package_map = nullptr);
std::string verify_json(const VerifyReport& report);

}  // namespace gmax::bscan
