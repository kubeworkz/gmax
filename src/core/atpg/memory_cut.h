#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/db/flat.h"
#include "core/db/memory.h"

namespace gmax::atpg {

// Full-design ATPG cut model for attached SRAM macros.
//
// A MEMORY gate is not a combinational gate, so a plain ATPG run treats its
// read-data output as an opaque X boundary. The cut model turns each attached
// macro into a virtual scan boundary instead: the read-data output becomes a
// controllable pseudo-primary input (the search may set it) and the macro's
// non-clock input pins become observable pseudo-primary outputs (logic before
// the macro is graded at the macro pins). The SRAM array itself is not a logic
// fault site; its cells are reported separately as the MEMORY_ARRAY exclusion
// count and are covered by the memory BIST path.
struct MemoryCut {
    // Read-data nets driven by MEMORY gates, made controllable PPI-like nets.
    std::vector<db::NetId> read_data;
    // Non-clock input-pin nets of MEMORY gates, made observable PPO-like nets.
    std::vector<db::NetId> pin_observables;
    std::size_t memory_gates = 0;
    // Excluded SRAM array bit-cell count from attached macro metadata.
    std::uint64_t memory_array_bits = 0;
};

// Finds every MEMORY gate in the flat netlist. `macros` supplies the geometry
// used for the exclusion count; an empty span still builds the cut points and
// leaves the count at zero.
MemoryCut find_memory_cut(const db::FlatNetlist& netlist,
                          std::span<const db::MemoryMacro> macros = {});

// Stable JSON object for the run's coverage/report block.
std::string memory_cut_json(const MemoryCut& cut);

}  // namespace gmax::atpg
