#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/bist/march.h"
#include "core/bist/sram.h"
#include "core/db/db.h"

namespace gmax::bist {

// WP-515: full-design BIST integration and mode DRC. The integration planner
// walks every attached SRAM instance in a design and prepares one shared
// controller that selects instances through a mux. `generate_design_bist`
// emits the controller plus one collar per instance; each collar preserves the
// functional bypass and the controller keeps a retained pass/fail bit and
// signature per instance. `run_bist_mode_drc` reports mode and pin problems,
// and `run_design_bist` executes the shared sequence over every instance.

struct BistInstance {
    std::string path;
    std::string macro;
    MemoryShape shape;
    MacroPins pins;

    friend bool operator==(const BistInstance&, const BistInstance&) = default;
};

struct DesignBistOptions {
    MarchSequence sequence = march_c_minus();
    std::string module_name = "sram_bist_subsystem";
    std::string controller_module = "sram_bist_controller";
    std::uint32_t pipeline_stages = 0;
};

struct DesignBistPlan {
    bool ok = false;
    std::vector<std::string> errors;
    std::vector<BistInstance> instances;
    MarchSequence sequence;
    std::uint32_t max_address_bits = 0;
    std::uint32_t max_data_bits = 0;
    std::uint32_t select_bits = 1;
};

struct BistDrcIssue {
    std::string code;
    std::string severity;  // "error" or "warning"
    std::string instance;
    std::string message;
};

struct BistDrcReport {
    std::vector<BistDrcIssue> issues;
    std::uint32_t errors = 0;
    std::uint32_t warnings = 0;

    bool clean() const { return errors == 0; }
};

struct DesignBistRtl {
    bool ok = false;
    std::vector<std::string> errors;
    DesignBistPlan plan;
    BistDrcReport drc;
    std::string controller_text;
    std::string text;
    // WP-515 netlist insertion results; false and zero until insert_bist_netlist
    // has added the controller and collars to a design database.
    bool netlist_inserted = false;
    std::size_t controller_instances = 0;
    std::size_t collar_instances = 0;
    std::size_t inserted_gates = 0;
};

// Finds every attached SRAM instance in the hierarchy in deterministic path
// order. A module whose gates are MEMORY must have attached metadata; duplicate
// instance paths, invalid shapes and sequence/shape mismatches are refused.
DesignBistPlan plan_design_bist(const db::DesignDb& database, const MarchSequence& sequence);

// Checks the integration modes: attached instances, macro pin connections,
// one shared clock, reserved test-mode pin conflicts, valid shape and pipeline
// depth, and the sequence warning for MATS+ coupling coverage.
BistDrcReport run_bist_mode_drc(const db::DesignDb& database, const DesignBistPlan& plan,
                                const DesignBistOptions& options);

// Emits the shared configurable controller and the collared subsystem. The
// subsystem exposes functional and macro-side ports for each instance so the
// design's SRAM instances can be wired behind their collars.
DesignBistRtl generate_design_bist(const db::DesignDb& database,
                                   const DesignBistOptions& options = {});

struct InstanceBistResult {
    std::string path;
    std::string macro;
    MemoryShape shape;
    bool executed = false;
    bool passed = false;
    std::uint32_t signature = 0;
    std::uint64_t operations = 0;
    std::uint64_t read_operations = 0;
    std::uint64_t mismatches = 0;
};

struct DesignBistRun {
    bool ok = false;
    std::string error;
    std::string sequence;
    std::vector<InstanceBistResult> instances;
    std::uint32_t executed = 0;
    std::uint64_t total_operations = 0;
};

// Runs one March sequence through one logical shared controller schedule over
// every instance in `plan`, in path order. Faults are keyed by instance path;
// an entry with an empty path applies to every instance.
DesignBistRun
run_design_bist(const DesignBistPlan& plan, const MarchSequence& sequence,
                const std::vector<std::pair<std::string, std::vector<MemoryFault>>>& faults = {});

std::string design_bist_report_json(const DesignBistRtl& rtl, const db::DesignDb& database);

}  // namespace gmax::bist
