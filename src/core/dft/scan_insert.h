#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/db/db.h"
#include "core/db/design.h"
#include "core/dft/scan_map.h"
#include "core/frontend/liberty.h"

namespace gmax::dft {

// WP-101 scan replacement and WP-102 chain stitching. The pass consumes a
// flattened design database, the Liberty library that names its cells, the
// scan-cell mapping table (G0 sign-off package section 6.2, one row per
// sequential cell type) and a scan specification (TBD-03 fields in the
// provisional JSON shape the capture profile already uses).
//
// The pass replaces every rising-edge flip-flop with GateType::ScanCell and
// keeps its output net, clock, enable and asynchronous controls. The default
// mux-D style inserts one Mux2 before each scan cell with fanins
// {scan-in, functional D, scan enable}; a dedicated scan-flop row uses the
// scan-equivalent library cell and needs no mux. Latches are refused in v1.
// Every chain holds one clock domain, so insertion never mixes clocks and adds
// no lockup latch. Chains are packed deterministically (see ScanReport).

struct ScanMappingRow {
    // Columns of the G0 sign-off package section 6.2 table.
    std::string library_cell;
    std::string sequential_type;  // "dff" or "latch"
    std::string data_pin;
    std::string clock_pin;
    std::string enable_pin;
    std::vector<std::string> async_pins;
    std::string scan_data_pin;
    std::string scan_enable_pin;
    std::string scan_out_pin;
    std::string active_levels;
    std::string scan_equivalent_cell;
    std::string source;  // "test_cell" or "fallback"

    friend bool operator==(const ScanMappingRow&, const ScanMappingRow&) = default;
};

struct ScanMapping {
    std::vector<ScanMappingRow> rows;

    const ScanMappingRow* find(std::string_view library_cell) const;
};

struct ScanMappingReadResult {
    bool ok = false;
    ScanMapping mapping;
    std::vector<std::string> errors;
};

//   {
//     "rows": [
//       {"library_cell": "DFF_X1", "sequential_type": "dff",
//        "data_pin": "D", "clock_pin": "CLK", "enable_pin": "",
//        "async_pins": [], "scan_data_pin": "SI", "scan_enable_pin": "SE",
//        "scan_out_pin": "Q", "active_levels": "CLK rising; SE high",
//        "scan_equivalent_cell": "SDFF_X1", "source": "test_cell"}
//     ]
//   }
ScanMappingReadResult read_scan_mapping(std::string_view text);
ScanMappingReadResult read_scan_mapping_file(const std::string& path);

struct ScanSpec {
    std::string chip;
    std::string block;
    std::string scan_style = "mux_d";  // mux_d, dedicated or hybrid
    std::string scan_enable;
    std::vector<std::string> test_clocks;
    std::uint32_t chain_count = 0;
    double max_chain_skew = 0.05;
    std::string lockup = "auto";  // auto, always or never
    std::string scan_in_prefix = "si_";
    std::string scan_out_prefix = "so_";
    // A mapping row whose source is fallback must be acknowledged in the
    // profile (architecture 7.2).
    bool acknowledge_fallback = false;
};

struct ScanSpecReadResult {
    bool ok = false;
    ScanSpec spec;
    std::vector<std::string> errors;
};

//   {
//     "chip": "grx930", "block": "top", "scan_style": "mux_d",
//     "scan_enable": "se", "test_clocks": ["clk"], "chain_count": 8,
//     "max_chain_skew": 0.05, "lockup": "auto",
//     "scan_in_prefix": "si_", "scan_out_prefix": "so_",
//     "acknowledge_fallback": false
//   }
ScanSpecReadResult read_scan_spec(std::string_view text);
ScanSpecReadResult read_scan_spec_file(const std::string& path);

struct InsertedScanCell {
    std::string gate_name;
    std::string out_net;
    std::string library_cell;
    // Physical/library cell the scan cell reports: the dedicated scan cell
    // when style is dedicated, otherwise the original flip-flop cell.
    std::string scan_cell;
    std::string style;  // "mux_d" or "dedicated"
    std::uint32_t chain = 0;
    // 1-based position from the chain scan-in pin (TBD-03 convention).
    std::uint32_t bit_from_scan_in = 0;
    std::string scan_in_net;
    std::string scan_enable_net;
    std::string data_pin = "D";
    std::string clock_pin = "CLK";
    std::string enable_pin;
    std::vector<std::string> async_pins;
    std::string scan_data_pin;
    std::string scan_enable_pin;
    std::string scan_out_pin;
    std::string mux_name;  // empty for a dedicated scan cell
};

struct ChainSummary {
    std::string name;
    std::string clock;
    std::size_t length = 0;
    std::string scan_in;
    std::string scan_out;
};

struct ScanReport {
    std::string chip;
    std::string block;
    std::string scan_style;
    std::string scan_enable;
    std::string lockup;
    std::size_t flops = 0;
    std::size_t scan_cells = 0;
    std::size_t mux_d_cells = 0;
    std::size_t dedicated_cells = 0;
    std::size_t latches = 0;
    std::size_t clock_partitions = 0;
    std::size_t lockups = 0;
    std::size_t chain_count = 0;
    std::size_t chain_length_min = 0;
    std::size_t chain_length_max = 0;
    double max_chain_skew = 0.0;
    double achieved_skew = 0.0;
    std::uint32_t chain_map_hash = 0;
    std::vector<ChainSummary> chains;
    std::vector<InsertedScanCell> cells;
    std::string cost_function;
    std::vector<std::string> tie_breaks;
    std::string equivalence_proof;
};

struct InsertResult {
    bool ok = false;
    std::vector<std::string> errors;
    db::DesignDb database;
    scan::ChainMap map;
    ScanReport report;
    std::vector<InsertedScanCell> cells;
};

// Runs scanning replacement and stitching on `input`. On failure `out.ok` is
// false and `errors` names every refused condition; `out.database` and the
// artifacts are unspecified then and must not be used.
InsertResult insert_scan(const db::DesignDb& input, const frontend::Library& library,
                         const ScanMapping& mapping, const ScanSpec& spec);

// The scan map in the `read_chain_map` JSON shape: chains in order, each chain's
// cells in bit order with bit 0 nearest scan-out, named by the net the cell
// drives.
std::string scan_map_json(const InsertResult& result);

// Deterministic scan report JSON: filter settings, chain plan, cost function,
// tie-breaks and one entry per scan cell.
std::string scan_report_json(const ScanReport& report);

// Structural Verilog for the scan-inserted top module. Mux-D scan cells emit
// the inserted Mux2 and the flip-flop behavior; dedicated scan cells emit an
// instance of the mapped scan-equivalent library cell with its scan pins.
std::string scan_netlist_verilog(const InsertResult& result);

// DEF 5.8 with one component per scan cell and one net per chain segment. The
// placement is a deterministic synthetic grid because TBD-12 physical data is
// not an input yet; the header comment says so.
std::string scan_layout_def(const InsertResult& result);

}  // namespace gmax::dft
