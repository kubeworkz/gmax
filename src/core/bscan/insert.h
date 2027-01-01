#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/bscan/cells.h"
#include "core/bscan/tap.h"
#include "core/db/db.h"

namespace gmax::bscan {

// WP-501: boundary-scan cell netlist insertion (spec section 11). The pass
// materializes the flattened design, builds the BSR map, refuses any BSC001-
// BSC004 error, and inserts one BoundaryCell gate per non-TAP package pin
// between the pad net and the core port. Cell 0 is nearest TDO and the highest
// index receives TDI. Every cell also carries the named capture/shift/update
// test-mode nets; a three-state or bidir cell connects its control cell output
// as the last fanin.
//
// BoundaryCell gate fanin layout:
//   0 functional data (input cell: pad net; output/bidir cell: core net)
//   1 capture net (bscan_capture)
//   2 shift net (bscan_shift)
//   3 update net (bscan_update)
//   4 shift-in data (tdi for the highest index, else bscan_shift_in_<index+1>)
//   5 optional control cell output net for output/bidir cells with a control
//
// The functional path is preserved as a bypass: the inserted design is
// functionally equivalent to the input design with test mode off.
struct BsrInsertOptions {
    TapConfig tap;
};

struct NetlistInsertResult {
    bool ok = false;
    std::vector<std::string> errors;
    db::DesignDb database;
    BoundaryScan bsr;
    std::uint32_t bsr_hash = 0;
    std::size_t cells = 0;
};

NetlistInsertResult insert_bsr_netlist(const db::DesignDb& input, const PackageMap& package,
                                       const BsrInsertOptions& options);

std::string insert_report_json(const NetlistInsertResult& result, const PackageMap& package);

}  // namespace gmax::bscan
