#pragma once

#include <string>
#include <vector>

#include "core/bist/march.h"

namespace gmax::bist {

// WP-513: Verilog-2001 generator for the BIST controller that executes a March
// sequence against one SRAM macro through its collar interface. The controller
// issues one operation per clock, compares read data against the operation's
// background, and folds every read word into the same CRC-32 signature that
// run_march computes.
//
// The memory interface is combinational on the read side: mem_en, mem_we,
// mem_addr and mem_wdata are valid in the same cycle, and mem_rdata must be
// valid for mem_addr in that cycle. A read operation samples mem_rdata on the
// clock edge. The collar (WP-512) sits between this controller and the macro.

struct ControllerOptions {
    std::string module_name = "sram_bist_controller";
};

struct ControllerRtl {
    bool ok = false;
    std::string text;
    std::vector<std::string> errors;
};

// Generates the controller module for `sequence` and `shape`. The module keeps
// the macro's width as parameters ADDR_W and DATA_W with defaults from `shape`.
// The result carries one error per refused input; `text` is empty when refused.
ControllerRtl generate_controller(const MarchSequence& sequence, MemoryShape shape,
                                  const ControllerOptions& options = {});

}  // namespace gmax::bist
