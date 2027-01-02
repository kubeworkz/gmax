#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "core/bist/integration.h"
#include "core/db/db.h"

namespace gmax::bist {

// WP-515: inserts the BIST collar logic and one shared BIST controller into a
// copy of the design database. The macro instance paths and attached metadata
// stay intact, so instance planning, mode DRC and verification still walk the
// same SRAM instances. Each attached macro module gets a collar around its
// MEMORY gate, every instance connects the collar to the shared controller,
// and the top module gains per-instance select decode, retained pass/fail and
// signature registers, and the controller instance.
struct BistNetlistInsertResult {
    bool ok = false;
    std::vector<std::string> errors;
    db::DesignDb database;
    DesignBistRtl rtl;
    std::size_t controller_instances = 0;
    std::size_t collar_instances = 0;
    std::size_t collar_gates = 0;
    std::size_t inserted_gates = 0;
};

// Refuses a design that already carries BIST integration, an invalid plan or a
// DRC error. On failure `database` is not modified and `errors` names every
// refused condition.
BistNetlistInsertResult insert_bist_netlist(const db::DesignDb& input,
                                            const DesignBistOptions& options = {});

}  // namespace gmax::bist
