// WP-101/WP-102 unit tests: scan replacement, chain stitching, report and DRC
// cleanliness over a synthetic 64-flop design built from the embedded Liberty
// subset. Framework-free like the other unit tests.

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/constraints.h"
#include "core/db/db.h"
#include "core/db/flat.h"
#include "core/dft/drc.h"
#include "core/dft/scan_insert.h"
#include "core/dft/scan_map.h"
#include "core/frontend/liberty.h"

namespace db = gmax::db;
namespace drc = gmax::drc;
namespace dft = gmax::dft;
namespace scan = gmax::scan;

namespace {

int failures = 0;

void expect(const bool ok, const std::string_view what) {
    if (!ok) {
        std::cerr << "FAIL " << what << std::endl;
        ++failures;
    }
}

const char* kLiberty = R"LIB(
library (fixture) {
  cell (DFF_X1) {
    pin (D) { direction : input; }
    pin (CLK) { direction : input; clock : true; }
    pin (Q) {
      direction : output;
      ff (IQ) { next_state : "D"; clocked_on : "CLK"; }
    }
  }
  cell (DFF_B_X1) {
    pin (D) { direction : input; }
    pin (CLK) { direction : input; clock : true; }
    pin (Q) {
      direction : output;
      ff (IQ) { next_state : "D"; clocked_on : "CLK"; }
    }
  }
  cell (LAT_X1) {
    pin (D) { direction : input; }
    pin (G) { direction : input; }
    pin (Q) {
      direction : output;
      function : "IQ";
      latch (IQ, IQN) { enable : "G"; }
    }
  }
  cell (SDFF_X1) {
    test_cell () {
      pin (Q) { signal_type : test_scan_out; }
      pin (SI) { signal_type : test_scan_in; }
      pin (SE) { signal_type : test_scan_enable; }
    }
    pin (D) { direction : input; }
    pin (CLK) { direction : input; clock : true; }
    pin (SI) { direction : input; }
    pin (SE) { direction : input; }
    pin (Q) {
      direction : output;
      ff (IQ) { next_state : "D"; clocked_on : "CLK"; }
    }
  }
}
)LIB";

const char* kMapping = R"JSON(
{
  "rows": [
    {"library_cell": "DFF_X1", "sequential_type": "dff", "data_pin": "D",
     "clock_pin": "CLK", "enable_pin": "", "async_pins": [],
     "scan_data_pin": "SI", "scan_enable_pin": "SE", "scan_out_pin": "Q",
     "active_levels": "CLK rising; SE high", "scan_equivalent_cell": "SDFF_X1",
     "source": "test_cell"},
    {"library_cell": "DFF_B_X1", "sequential_type": "dff", "data_pin": "D",
     "clock_pin": "CLK", "enable_pin": "", "async_pins": [],
     "scan_data_pin": "SI", "scan_enable_pin": "SE", "scan_out_pin": "Q",
     "active_levels": "CLK rising; SE high", "scan_equivalent_cell": "",
     "source": "fallback"}
  ]
}
)JSON";

const char* kSpec = R"JSON(
{
  "chip": "grx930", "block": "fixture", "scan_style": "mux_d",
  "scan_enable": "se", "test_clocks": ["clk"], "chain_count": 8,
  "max_chain_skew": 0.05, "lockup": "auto",
  "scan_in_prefix": "si_", "scan_out_prefix": "so_",
  "acknowledge_fallback": false
}
)JSON";

std::uint32_t count_type(const db::FlatNetlist& flat, const db::GateType type) {
    std::uint32_t count = 0;
    for (const db::GateType item : flat.type) {
        if (item == type) {
            ++count;
        }
    }
    return count;
}

db::DesignDb make_database(const gmax::frontend::Library& library, const bool with_latch = false) {
    const gmax::frontend::Cell* dff = library.find_cell("DFF_X1");
    const gmax::frontend::Cell* latch = library.find_cell("LAT_X1");
    db::Design design;
    design.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"d", "clk"};
    for (std::uint32_t i = 0; i < 64; ++i) {
        const std::string suffix = i < 10 ? "0" + std::to_string(i) : std::to_string(i);
        const std::string out = "q" + suffix;
        top.outputs.push_back(out);
        db::Gate gate;
        gate.type = db::GateType::Dff;
        gate.name = "ff" + suffix;
        gate.fanins = {"d", "clk"};
        gate.out = out;
        gate.lib_cell = dff == nullptr ? db::kInvalidId : dff->index;
        top.gates.push_back(std::move(gate));
    }
    if (with_latch && latch != nullptr) {
        top.outputs.push_back("q_latch");
        db::Gate gate;
        gate.type = db::GateType::Dlat;
        gate.name = "lat0";
        gate.fanins = {"d", "clk"};
        gate.out = "q_latch";
        gate.lib_cell = latch->index;
        top.gates.push_back(std::move(gate));
    }
    design.modules.push_back(std::move(top));
    db::DesignDb database;
    database.design() = std::move(design);
    (void)database.flatten();
    return database;
}

db::Constraints constraints_with_clock() {
    db::Constraints constraints;
    constraints.present = true;
    constraints.complete = true;
    db::ConstraintClock clock;
    clock.name = "clk";
    clock.period = 10.0;
    clock.has_waveform = true;
    clock.rise = 0.0;
    clock.fall = 5.0;
    clock.source = "clk";
    constraints.clocks.push_back(clock);
    return constraints;
}

void test_mux_d_insertion(const gmax::frontend::Library& library) {
    const dft::ScanMappingReadResult mapping = dft::read_scan_mapping(kMapping);
    const dft::ScanSpecReadResult spec = dft::read_scan_spec(kSpec);
    expect(mapping.ok, "mapping parses");
    expect(spec.ok, "spec parses");
    if (!mapping.ok || !spec.ok) {
        return;
    }

    const dft::InsertResult result =
        dft::insert_scan(make_database(library), library, mapping.mapping, spec.spec);
    expect(result.ok, "mux-D insertion succeeds");
    if (!result.ok) {
        for (const std::string& error : result.errors) {
            std::cerr << "  " << error << std::endl;
        }
        return;
    }
    expect(result.report.flops == 64, "all 64 flops are reported");
    expect(result.report.scan_cells == 64, "all 64 flops become scan cells");
    expect(result.report.mux_d_cells == 64, "all cells use the mux-D style");
    expect(result.report.dedicated_cells == 0, "no dedicated cells in mux-D style");
    expect(result.report.chain_count == 8, "eight chains are built");
    expect(result.report.chain_length_min == 8 && result.report.chain_length_max == 8,
           "each chain holds eight cells");
    expect(result.report.achieved_skew == 0.0, "the chain skew is zero");
    expect(result.report.lockups == 0, "single-clock chains need no lockup");

    const db::FlatNetlist& flat = result.database.flat();
    expect(count_type(flat, db::GateType::ScanCell) == 64, "64 ScanCell gates");
    expect(count_type(flat, db::GateType::Dff) == 0, "no Dff gates remain");
    expect(count_type(flat, db::GateType::Mux2) == 64, "one scan mux per flop");

    expect(result.map.derived == false, "the map is stitched, not derived");
    expect(result.map.chains.size() == 8, "the map has eight chains");
    expect(result.map.scan_enable == "se", "the map carries the scan enable");
    std::size_t mapped = 0;
    for (const scan::ScanChain& chain : result.map.chains) {
        expect(chain.cells.size() == 8, "each map chain has eight cells");
        mapped += chain.cells.size();
    }
    expect(mapped == 64, "every scan cell is in the map");
    scan::ScanView view;
    const db::Status view_status = scan::build_scan_view(result.map, flat, view);
    expect(view_status.ok(), "the chain map builds a scan view");
    expect(view.cells.size() == 64, "the scan view holds 64 cells");

    const db::Constraints constraints = constraints_with_clock();
    const drc::Report drc_report =
        drc::run_drc(flat, result.database.strings(), constraints, &result.map,
                     &result.database.design(), {}, drc::Options{});
    expect(drc_report.clean, "post-insertion DRC is clean");
    expect(drc_report.findings.empty(), "post-insertion DRC has zero findings");
    if (!drc_report.findings.empty()) {
        std::cerr << drc::report_table(drc_report);
    }

    const dft::ScanMappingReadResult read_mapping = dft::read_scan_mapping(kMapping);
    (void)read_mapping;
    const scan::ChainMapReadResult read_back =
        scan::read_chain_map(dft::scan_map_json(result), flat, result.database.strings());
    expect(read_back.ok, "the written scan map reads back");
    expect(read_back.map.chains.size() == 8, "the written map has eight chains");
    expect(read_back.map.derived == false, "the written map is not derived");

    const std::string report_json = dft::scan_report_json(result.report);
    expect(report_json.find("\"chains\":8") != std::string::npos, "report has chain count");
    expect(report_json.find("\"equivalence_proof\"") != std::string::npos,
           "report carries the equivalence statement");
    expect(dft::scan_netlist_verilog(result).find("scan_mux_ff00") != std::string::npos,
           "the netlist contains the first scan mux");
    expect(dft::scan_layout_def(result).find("COMPONENTS 64 ;") != std::string::npos,
           "the DEF lists 64 scan components");
}

void test_dedicated_style(const gmax::frontend::Library& library) {
    dft::ScanSpecReadResult spec = dft::read_scan_spec(kSpec);
    expect(spec.ok, "spec parses for dedicated style");
    if (!spec.ok) {
        return;
    }
    spec.spec.scan_style = "hybrid";
    const dft::ScanMappingReadResult mapping = dft::read_scan_mapping(kMapping);
    const dft::InsertResult result =
        dft::insert_scan(make_database(library), library, mapping.mapping, spec.spec);
    expect(result.ok, "hybrid insertion succeeds");
    if (!result.ok) {
        return;
    }
    expect(result.report.mux_d_cells == 0, "no mux-D cells in hybrid dedicated path");
    expect(result.report.dedicated_cells == 64, "all cells use dedicated scan flops");
    expect(count_type(result.database.flat(), db::GateType::Mux2) == 0,
           "no mux is inserted for dedicated scan flops");
    const gmax::frontend::Cell* scan_cell = library.find_cell("SDFF_X1");
    bool has_scan_lib = false;
    for (db::GateId gate = 0; gate < result.database.flat().gate_count(); ++gate) {
        if (result.database.flat().type[gate] == db::GateType::ScanCell && scan_cell != nullptr &&
            result.database.flat().lib_cell[gate] == scan_cell->index) {
            has_scan_lib = true;
        }
    }
    expect(has_scan_lib, "dedicated cells carry the scan-equivalent library cell");
    const db::Constraints constraints = constraints_with_clock();
    const drc::Report drc_report =
        drc::run_drc(result.database.flat(), result.database.strings(), constraints, &result.map,
                     &result.database.design(), {}, drc::Options{});
    expect(drc_report.clean && drc_report.findings.empty(), "dedicated scan cells pass DRC");
    expect(dft::scan_netlist_verilog(result).find("SDFF_X1") != std::string::npos,
           "the netlist instantiates the dedicated scan cell");
}

void test_refusals(const gmax::frontend::Library& library) {
    const dft::ScanMappingReadResult mapping = dft::read_scan_mapping(kMapping);
    const dft::ScanSpecReadResult spec = dft::read_scan_spec(kSpec);
    if (!mapping.ok || !spec.ok) {
        expect(false, "mapping and spec parse for refusal tests");
        return;
    }

    const dft::InsertResult latch =
        dft::insert_scan(make_database(library, true), library, mapping.mapping, spec.spec);
    expect(!latch.ok, "a latch in the design is refused");
    bool latch_message = false;
    for (const std::string& error : latch.errors) {
        if (error.find("refuses latches") != std::string::npos) {
            latch_message = true;
        }
    }
    expect(latch_message, "the latch refusal names the latch policy");

    dft::ScanMapping empty = mapping.mapping;
    empty.rows.erase(
        std::remove_if(empty.rows.begin(), empty.rows.end(),
                       [](const dft::ScanMappingRow& row) { return row.library_cell == "DFF_X1"; }),
        empty.rows.end());
    const dft::InsertResult missing =
        dft::insert_scan(make_database(library), library, empty, spec.spec);
    expect(!missing.ok, "a flop without a mapping row is refused");

    dft::ScanMapping fallback = mapping.mapping;
    for (dft::ScanMappingRow& row : fallback.rows) {
        row.library_cell = "DFF_X1";
        row.source = "fallback";
    }
    const dft::InsertResult unacknowledged =
        dft::insert_scan(make_database(library), library, fallback, spec.spec);
    expect(!unacknowledged.ok, "an unacknowledged fallback row is refused");

    dft::ScanSpec bad_chains = spec.spec;
    bad_chains.chain_count = 17;
    const dft::InsertResult skew =
        dft::insert_scan(make_database(library), library, mapping.mapping, bad_chains);
    expect(!skew.ok, "a chain plan above the skew limit is refused");

    dft::ScanSpec bad_style = spec.spec;
    bad_style.scan_style = "dedicated";
    dft::ScanMapping no_scan = mapping.mapping;
    no_scan.rows[0].scan_equivalent_cell.clear();
    const dft::InsertResult dedicated =
        dft::insert_scan(make_database(library), library, no_scan, bad_style);
    expect(!dedicated.ok, "dedicated style without a usable scan equivalent is refused");

    expect(!dft::read_scan_spec("{\"scan_enable\":\"se\"}").ok,
           "a spec without test_clocks and chain_count is refused");
    expect(!dft::read_scan_mapping("{\"rows\":[]}").ok, "an empty mapping is refused");
}

}  // namespace

int main() {
    gmax::frontend::Library library;
    const db::Status read = gmax::frontend::read_library(kLiberty, library);
    expect(read.ok(), "embedded Liberty parses");
    if (!read.ok()) {
        std::cerr << read.message() << std::endl;
        return 1;
    }
    test_mux_d_insertion(library);
    test_dedicated_style(library);
    test_refusals(library);
    if (failures == 0) {
        std::cout << "scan_insert: all checks passed" << std::endl;
    }
    return failures == 0 ? 0 : 1;
}
