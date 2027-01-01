// WP-501 netlist insertion unit tests: BoundaryCell gates, boundary-cell
// records, the additive .dfdb 1.8 section, functional bypass equivalence and
// refusal cases.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "core/bscan/cells.h"
#include "core/bscan/insert.h"
#include "core/db/db.h"
#include "core/db/dfdb.h"
#include "core/sim/logic.h"

namespace bscan = gmax::bscan;
namespace db = gmax::db;

namespace {

int failures = 0;

void expect(const bool condition, const std::string& label) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

std::string package_json() {
    return R"({
  "package": "qfp16",
  "tap": {"tck": "TCK", "tms": "TMS", "tdi": "TDI", "tdo": "TDO", "trst_n": "TRST_N"},
  "pins": [
    {"pin": "1", "port": "a", "direction": "input"},
    {"pin": "2", "port": "y", "direction": "output", "control": "oe"},
    {"pin": "3", "port": "b", "direction": "input"},
    {"pin": "4", "port": "io", "direction": "bidir", "cell": "BC_7", "control": "oe"},
    {"pin": "5", "port": "rx", "direction": "input"},
    {"pin": "6", "port": "oe", "direction": "input"}
  ]
})";
}

db::Gate buffer(const std::string& name, const std::string& input, const std::string& output) {
    db::Gate gate;
    gate.type = db::GateType::Buf;
    gate.name = name;
    gate.fanins = {input};
    gate.out = output;
    return gate;
}

db::Design make_design() {
    db::Design design;
    design.top = "bscan_top";
    db::Module top;
    top.name = "bscan_top";
    top.inputs = {"tck", "tms", "tdi", "trst_n", "a", "b", "rx", "oe"};
    top.outputs = {"tdo", "y", "io"};
    top.gates = {
        buffer("g_tdo", "rx", "tdo"),
        buffer("g_y", "a", "y"),
        buffer("g_io", "b", "io"),
    };
    design.modules = {top};
    return design;
}

db::DesignDb make_database() {
    db::DesignDb database;
    database.design() = make_design();
    const db::Status flattened = database.flatten();
    expect(flattened.ok(), "fixture flattens");
    return database;
}

db::NetId find_net(const db::DesignDb& database, const std::string& name) {
    const db::FlatNetlist& flat = database.flat();
    for (db::NetId net = 0; net < flat.net_count(); ++net) {
        if (database.strings().at(flat.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

std::map<std::string, gmax::sim::Logic4>
simulate(const db::DesignDb& database, const std::map<std::string, gmax::sim::Logic4>& inputs,
         const std::vector<std::string>& outputs) {
    const db::FlatNetlist& flat = database.flat();
    std::vector<gmax::sim::Logic4> values(flat.net_count(), gmax::sim::Logic4::X);
    for (const auto& [name, value] : inputs) {
        const db::NetId net = find_net(database, name);
        if (net != db::kInvalidId) {
            values[net] = value;
        }
    }
    const db::Status evaluated = gmax::sim::evaluate(flat, std::span<gmax::sim::Logic4>(values));
    expect(evaluated.ok(), "simulation evaluates the design");
    std::map<std::string, gmax::sim::Logic4> result;
    for (const std::string& name : outputs) {
        const db::NetId net = find_net(database, name);
        result[name] = net == db::kInvalidId ? gmax::sim::Logic4::X : values[net];
    }
    return result;
}

const db::Gate* find_gate(const db::Module& top, const std::string& name) {
    for (const db::Gate& gate : top.gates) {
        if (gate.name == name) {
            return &gate;
        }
    }
    return nullptr;
}

void test_insertion() {
    const db::DesignDb input = make_database();
    const db::Design original_design = input.design();
    const bscan::PackageReadResult package = bscan::read_package_map(package_json());
    expect(package.ok, "package map parses");
    if (!package.ok) {
        return;
    }
    bscan::BsrInsertOptions options;
    const bscan::NetlistInsertResult result =
        bscan::insert_bsr_netlist(input, package.map, options);
    expect(result.ok, "netlist insertion succeeds");
    if (!result.ok) {
        for (const std::string& error : result.errors) {
            std::cerr << "  " << error << '\n';
        }
        return;
    }
    expect(input.design() == original_design, "insertion does not change the input design");
    expect(result.cells == 6, "six boundary cells inserted");
    expect(result.bsr.cells.size() == 6, "BSR map kept in the result");
    const db::Module* top = db::find_module(result.database.design(), result.database.design().top);
    expect(top != nullptr, "inserted design has a top module");
    if (top == nullptr) {
        return;
    }
    expect(top->inputs == original_design.modules[0].inputs &&
               top->outputs == original_design.modules[0].outputs,
           "top ports are unchanged");
    expect(result.database.boundary().package == "qfp16", "boundary metadata keeps the package");
    expect(result.database.boundary().cells.size() == 6, "boundary metadata has six records");
    expect(result.database.flat().boundary_cells.size() == 6,
           "flat netlist exposes the boundary_cells view");

    std::size_t cell_gates = 0;
    for (const db::Gate& gate : top->gates) {
        if (gate.type == db::GateType::BoundaryCell) {
            ++cell_gates;
            expect(gate.fanins.size() >= 5, "boundary cell has data and test-mode fanins");
            if (gate.fanins.size() >= 5) {
                expect(gate.fanins[1] == "bscan_capture" && gate.fanins[2] == "bscan_shift" &&
                           gate.fanins[3] == "bscan_update",
                       "boundary cell carries the named capture/shift/update nets");
            }
        }
    }
    expect(cell_gates == 6, "inserted design has six BoundaryCell gates");

    const db::BoundaryCellRecord& cell_a = result.database.boundary().cells[0];
    expect(cell_a.index == 0 && cell_a.port == "a" && cell_a.pin == "1" &&
               cell_a.cell_type == "BC_4" && cell_a.direction == "input",
           "cell 0 is input a on pin 1");
    const db::Gate* gate_a = find_gate(*top, cell_a.gate);
    expect(gate_a != nullptr && gate_a->type == db::GateType::BoundaryCell,
           "record names a BoundaryCell gate");
    if (gate_a != nullptr) {
        expect(gate_a->fanins.size() >= 5 && gate_a->fanins[0] == "a",
               "input cell reads the pad net");
        expect(gate_a->out == "a_core", "input cell drives the core net");
        expect(gate_a->fanins.size() >= 5 && gate_a->fanins[4] == "bscan_shift_in_1",
               "cell 0 shift-in comes from cell 1");
    }
    const db::Gate* gate_y_logic = find_gate(*top, "g_y");
    expect(gate_y_logic != nullptr && gate_y_logic->fanins[0] == "a_core" &&
               gate_y_logic->out == "y_core",
           "core logic moves to the core nets");

    const db::BoundaryCellRecord& cell_y = result.database.boundary().cells[1];
    expect(cell_y.direction == "output" && cell_y.control_index == 5 && cell_y.control_port == "oe",
           "output y control points at cell 5");
    const db::Gate* gate_y = find_gate(*top, cell_y.gate);
    expect(gate_y != nullptr && gate_y->fanins.size() >= 6 && gate_y->fanins[0] == "y_core" &&
               gate_y->out == "y" && gate_y->fanins[5] == "oe_core",
           "output cell sits between core and pad and connects its control cell");

    const db::BoundaryCellRecord& cell_oe = result.database.boundary().cells[5];
    expect(cell_oe.is_control && cell_oe.cell_type == "BC_1", "oe cell is marked as control");
    const db::Gate* gate_oe = find_gate(*top, cell_oe.gate);
    expect(gate_oe != nullptr && gate_oe->out == "oe_core", "control cell drives oe_core");

    const db::BoundaryCellRecord& cell_last = result.database.boundary().cells[5];
    const db::Gate* gate_last = find_gate(*top, cell_last.gate);
    expect(gate_last != nullptr && gate_last->fanins.size() >= 5 && gate_last->fanins[4] == "tdi",
           "highest-index cell receives TDI");

    const db::BoundaryCellRecord& cell_io = result.database.boundary().cells[3];
    expect(cell_io.direction == "bidir" && cell_io.cell_type == "BC_7", "bidir io keeps BC_7");
    const db::Gate* gate_io = find_gate(*top, cell_io.gate);
    expect(gate_io != nullptr && gate_io->fanins.size() >= 6 && gate_io->fanins[0] == "io_core" &&
               gate_io->out == "io" && gate_io->fanins[5] == "oe_core",
           "bidir cell connects its control cell");

    // Functional-mode bypass equivalence: every input pattern gives the same
    // outputs in the input and inserted designs with test mode off.
    const std::vector<std::string> outputs = {"tdo", "y", "io"};
    const gmax::sim::Logic4 zero = gmax::sim::Logic4::Zero;
    const gmax::sim::Logic4 one = gmax::sim::Logic4::One;
    for (const gmax::sim::Logic4 a : {zero, one}) {
        for (const gmax::sim::Logic4 b : {zero, one}) {
            for (const gmax::sim::Logic4 rx : {zero, one}) {
                for (const gmax::sim::Logic4 oe : {zero, one}) {
                    const std::map<std::string, gmax::sim::Logic4> inputs = {
                        {"a", a}, {"b", b}, {"rx", rx}, {"oe", oe}};
                    const auto before = simulate(input, inputs, outputs);
                    const auto after = simulate(result.database, inputs, outputs);
                    expect(before == after, "functional bypass equivalence holds");
                }
            }
        }
    }

    const std::string report = bscan::insert_report_json(result, package.map);
    expect(report.find("\"schema\":\"gmax-bscan-insert-1\"") != std::string::npos,
           "insert report schema");
    expect(report.find("\"ok\":true") != std::string::npos, "insert report ok");
    expect(report.find("\"boundary_length\":6") != std::string::npos,
           "insert report boundary length");
    expect(report.find("\"gate\":\"" + cell_a.gate + "\"") != std::string::npos,
           "insert report names the cell gate");

    // A second insertion on the inserted design is refused (occupied cells).
    const bscan::NetlistInsertResult again =
        bscan::insert_bsr_netlist(result.database, package.map, options);
    expect(!again.ok, "second insertion is refused");
    bool occupied = false;
    for (const std::string& error : again.errors) {
        if (error.find("already contains boundary cell") != std::string::npos) {
            occupied = true;
        }
    }
    expect(occupied, "second insertion reports the occupied boundary cell");

    // Database round trip: minor 1.8, boundary records and view survive.
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "gmax-bscan-insert-1.8.dfdb";
    const db::Status saved = result.database.save(path.string());
    expect(saved.ok(), "inserted database saves");
    std::ifstream in(path, std::ios::binary);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
    in.close();
    expect(bytes.size() > 8 && bytes[6] == db::dfdb::kSchemaMinorWithBoundaryCells && bytes[7] == 0,
           "a database with boundary cells writes minor 1.8");
    db::DesignDb loaded;
    expect(db::DesignDb::load(path.string(), loaded).ok(), "1.8 database loads");
    expect(loaded.design() == result.database.design(), "1.8 round trip keeps the design");
    expect(loaded.boundary() == result.database.boundary(),
           "1.8 round trip keeps the boundary records");
    expect(loaded.flat().boundary_cells.size() == 6,
           "1.8 round trip fills the flat boundary_cells view");
    std::filesystem::remove(path);

    // A newer minor is refused.
    bytes[6] = db::dfdb::kSchemaMinorWithBoundaryCells + 1;
    db::Design design_newer;
    db::FlatNetlist flat_newer;
    db::StringTable strings_newer;
    const db::Status newer = db::dfdb::parse(bytes, design_newer, flat_newer, strings_newer);
    expect(!newer.ok(), "a newer minor is refused");

    // Older minors still load, and a design without boundary cells keeps 1.3.
    const std::filesystem::path plain_path =
        std::filesystem::temp_directory_path() / "gmax-bscan-insert-plain.dfdb";
    expect(input.save(plain_path.string()).ok(), "plain database saves");
    std::ifstream plain_in(plain_path, std::ios::binary);
    std::vector<std::uint8_t> plain_bytes((std::istreambuf_iterator<char>(plain_in)),
                                          std::istreambuf_iterator<char>());
    plain_in.close();
    expect(plain_bytes.size() > 8 && plain_bytes[6] == db::dfdb::kSchemaMinorWithoutConstraints &&
               plain_bytes[7] == 0,
           "a database without boundary cells keeps minor 1.3");
    db::DesignDb plain_loaded;
    expect(db::DesignDb::load(plain_path.string(), plain_loaded).ok(),
           "older minor database loads");
    expect(plain_loaded.boundary().cells.empty() && plain_loaded.flat().boundary_cells.empty(),
           "older minor loads with no boundary cells");
    std::filesystem::remove(plain_path);
}

void test_refusals() {
    const bscan::PackageReadResult package = bscan::read_package_map(package_json());
    bscan::BsrInsertOptions options;

    // Missing TAP input.
    db::DesignDb no_tck;
    no_tck.design() = make_design();
    no_tck.design().modules[0].inputs.erase(no_tck.design().modules[0].inputs.begin());
    expect(no_tck.flatten().ok(), "no-tck fixture flattens");
    const bscan::NetlistInsertResult tap_bad =
        bscan::insert_bsr_netlist(no_tck, package.map, options);
    expect(!tap_bad.ok, "missing TAP input refuses insertion");

    // Unknown port in the package map.
    bscan::PackageReadResult unknown = bscan::read_package_map(package_json());
    unknown.map.pins.push_back(
        {"7", "missing", bscan::PinDirection::Input, bscan::CellType::BC_4, false, ""});
    const bscan::NetlistInsertResult unknown_result =
        bscan::insert_bsr_netlist(make_database(), unknown.map, options);
    expect(!unknown_result.ok, "unknown package port refuses insertion");

    // Bidir cell without a control.
    bscan::PackageReadResult no_control = bscan::read_package_map(package_json());
    no_control.map.pins[3].control.clear();
    const bscan::NetlistInsertResult control_result =
        bscan::insert_bsr_netlist(make_database(), no_control.map, options);
    expect(!control_result.ok, "bidir without control refuses insertion");

    // Occupied test-mode net.
    db::DesignDb occupied;
    occupied.design() = make_design();
    occupied.design().modules[0].inputs.push_back("bscan_capture");
    expect(occupied.flatten().ok(), "occupied-net fixture flattens");
    const bscan::NetlistInsertResult occupied_result =
        bscan::insert_bsr_netlist(occupied, package.map, options);
    expect(!occupied_result.ok, "existing test-mode net refuses insertion");
}

}  // namespace

int main() {
    test_insertion();
    test_refusals();
    if (failures == 0) {
        std::cout << "bscan_insert: all tests passed\n";
        return 0;
    }
    std::cerr << failures << " test(s) failed\n";
    return 1;
}
