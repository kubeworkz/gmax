#pragma once

#include <string>
#include <vector>

#include "core/bist/march.h"

namespace gmax::bist {

// WP-513/WP-515: Verilog-2001 generator for the BIST controller that executes a
// March sequence against an SRAM macro through its collar interface. The
// controller issues one operation per clock (writes take one clock, reads take
// two: request then capture), compares read data against the operation's
// background, and folds every read word into the same CRC-32 signature that
// run_march computes.
//
// The memory read path is synchronous: mem_en, mem_we, mem_addr and mem_wdata
// are presented in the request cycle, and mem_rdata must hold the addressed
// word in the following cycle for a read. `fail` is sticky for a run.
//
// With ControllerOptions::configurable_shape the module also takes
// cfg_addr_mask and cfg_data_mask inputs. A shared multi-macro controller uses
// these to run a smaller macro with the same generated controller instance.

struct ControllerOptions {
    std::string module_name = "sram_bist_controller";
    bool configurable_shape = false;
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
