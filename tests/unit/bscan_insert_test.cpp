// WP-501 netlist insertion unit tests: BoundaryCell gates, boundary-cell
// records, the additive .dfdb 1.8 section, functional bypass equivalence and
// refusal cases.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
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

db::Design make_design(const bool with_trst = true) {
    db::Design design;
    design.top = "bscan_top";
    db::Module top;
    top.name = "bscan_top";
    top.inputs = {"tck", "tms", "tdi", "a", "b", "rx", "oe"};
    if (with_trst) {
        top.inputs.insert(top.inputs.begin() + 3, "trst_n");
    }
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

// Clocked gate-level simulator for the inserted TAP netlist. DFF outputs hold
// state; asynchronously active clear and preset controls settle before and
// after every clock edge. Rising TCK captures each DFF data input and then
// evaluates the combinational cones again.
class ClockedNetlist {
  public:
    explicit ClockedNetlist(const db::DesignDb& database)
        : flat_(database.flat()), values_(flat_.net_count(), gmax::sim::Logic4::X) {
        for (db::NetId net = 0; net < flat_.net_count(); ++net) {
            nets_[std::string(database.strings().at(flat_.name_id[net]))] = net;
        }
        for (db::GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            if (flat_.type[gate] == db::GateType::Dff) {
                dffs_.push_back(gate);
            }
        }
    }

    void set_input(const std::string& name, const gmax::sim::Logic4 value) {
        const auto it = nets_.find(name);
        expect(it != nets_.end(), "clocked simulator finds input net " + name);
        if (it != nets_.end()) {
            values_[it->second] = value;
        }
    }

    gmax::sim::Logic4 get(const std::string& name) const {
        const auto it = nets_.find(name);
        if (it == nets_.end()) {
            return gmax::sim::Logic4::X;
        }
        return values_[it->second];
    }

    void settle() {
        for (int pass = 0; pass < 64; ++pass) {
            const db::Status evaluated =
                gmax::sim::evaluate(flat_, std::span<gmax::sim::Logic4>(values_));
            expect(evaluated.ok(), "clocked simulation evaluates combinational gates");
            bool changed = false;
            for (const db::GateId gate : dffs_) {
                const db::NetId out = flat_.out_net[gate];
                gmax::sim::Logic4 next = values_[out];
                const db::NetId clear = flat_.async_clear[gate];
                const db::NetId preset = flat_.async_preset[gate];
                if (clear != db::kInvalidId && values_[clear] == gmax::sim::Logic4::One) {
                    next = gmax::sim::Logic4::Zero;
                } else if (preset != db::kInvalidId && values_[preset] == gmax::sim::Logic4::One) {
                    next = gmax::sim::Logic4::One;
                }
                if (next != values_[out]) {
                    values_[out] = next;
                    changed = true;
                }
            }
            if (!changed) {
                break;
            }
        }
    }

    void drive(const bool tms, const bool tdi, const bool trst_n) {
        set_input("tck", gmax::sim::Logic4::Zero);
        set_input("tms", tms ? gmax::sim::Logic4::One : gmax::sim::Logic4::Zero);
        set_input("tdi", tdi ? gmax::sim::Logic4::One : gmax::sim::Logic4::Zero);
        set_input("trst_n", trst_n ? gmax::sim::Logic4::One : gmax::sim::Logic4::Zero);
        settle();
    }

    void rising_edge() {
        std::vector<gmax::sim::Logic4> next_values(dffs_.size(), gmax::sim::Logic4::X);
        for (std::size_t index = 0; index < dffs_.size(); ++index) {
            const db::GateId gate = dffs_[index];
            const std::uint32_t fanin = flat_.fanin_begin[gate];
            expect(fanin < flat_.fanin_begin[gate + 1], "DFF has a data fanin");
            if (fanin < flat_.fanin_begin[gate + 1]) {
                next_values[index] = values_[flat_.fanins[fanin]];
            }
        }
        set_input("tck", gmax::sim::Logic4::One);
        for (std::size_t index = 0; index < dffs_.size(); ++index) {
            const db::GateId gate = dffs_[index];
            const db::NetId out = flat_.out_net[gate];
            gmax::sim::Logic4 next = next_values[index];
            const db::NetId clear = flat_.async_clear[gate];
            const db::NetId preset = flat_.async_preset[gate];
            if (clear != db::kInvalidId && values_[clear] == gmax::sim::Logic4::One) {
                next = gmax::sim::Logic4::Zero;
            } else if (preset != db::kInvalidId && values_[preset] == gmax::sim::Logic4::One) {
                next = gmax::sim::Logic4::One;
            }
            values_[out] = next;
        }
        settle();
    }

  private:
    const db::FlatNetlist& flat_;
    std::vector<gmax::sim::Logic4> values_;
    std::map<std::string, db::NetId> nets_;
    std::vector<db::GateId> dffs_;
};

bool net_bit(const ClockedNetlist& net, const std::string& name) {
    const gmax::sim::Logic4 value = net.get(name);
    expect(value == gmax::sim::Logic4::Zero || value == gmax::sim::Logic4::One,
           "net " + name + " is a known bit");
    return value == gmax::sim::Logic4::One;
}

db::NetId clocked_net(const db::DesignDb& database, const std::string& name) {
    return find_net(database, name);
}

void capture_values_from_netlist(const db::DesignDb& database, const db::Module& top,
                                 const ClockedNetlist& net, std::vector<bool>& values) {
    values.clear();
    for (const db::BoundaryCellRecord& record : database.boundary().cells) {
        const db::Gate* gate = find_gate(top, record.gate);
        expect(gate != nullptr && !gate->fanins.empty(), "boundary cell has a capture net");
        if (gate == nullptr || gate->fanins.empty()) {
            values.push_back(false);
            continue;
        }
        const db::NetId capture_net = clocked_net(database, gate->fanins[0]);
        expect(capture_net != db::kInvalidId, "boundary capture net is in the flat netlist");
        values.push_back(net_bit(net, gate->fanins[0]));
    }
}

void check_tap_matches_model(const ClockedNetlist& net, const bscan::TapConfig& config,
                             const bscan::TapModel& model, const std::string& label) {
    unsigned state = 0;
    for (std::size_t bit = 0; bit < 4; ++bit) {
        if (net_bit(net, "bscan_tap_state_" + std::to_string(bit))) {
            state |= 1u << bit;
        }
    }
    expect(state == static_cast<unsigned>(model.state()), label + ": TAP state matches TapModel");
    std::uint32_t ir_shift = 0;
    std::uint32_t ir_update = 0;
    for (std::uint32_t bit = 0; bit < config.ir_length; ++bit) {
        if (net_bit(net, "bscan_ir_shift_" + std::to_string(bit))) {
            ir_shift |= 1u << bit;
        }
        if (net_bit(net, "bscan_ir_update_" + std::to_string(bit))) {
            ir_update |= 1u << bit;
        }
    }
    expect(ir_shift == model.ir_shift(), label + ": IR shift register matches TapModel");
    const std::optional<std::uint32_t> opcode = bscan::tap_opcode(config, model.instruction());
    const std::uint32_t mask = (1u << config.ir_length) - 1u;
    expect(opcode.has_value() && (ir_update & mask) == *opcode,
           label + ": IR update register matches the TapModel instruction");
}

bool step_checked(ClockedNetlist& net, const db::DesignDb& database, const db::Module& top,
                  const bscan::TapConfig& config, bscan::TapModel& model, const bool tms,
                  const bool tdi) {
    net.drive(tms, tdi, true);
    if (bscan::tap_next(model.state(), tms) == bscan::TapState::CaptureDr) {
        std::vector<bool> capture;
        capture_values_from_netlist(database, top, net, capture);
        expect(model.set_capture_values(capture), "TapModel accepts the fixture capture values");
    }
    const bool shifting =
        model.state() == bscan::TapState::ShiftIr || model.state() == bscan::TapState::ShiftDr;
    const bool expected_tdo = model.step(tms, tdi);
    const bool net_tdo = net_bit(net, "tdo");
    if (shifting) {
        expect(net_tdo == expected_tdo, "TAP tdo matches TapModel during shift");
    }
    net.rising_edge();
    check_tap_matches_model(net, config, model, "TAP cycle");
    return net_tdo;
}

void test_clocked_tap() {
    const db::DesignDb input = make_database();
    const bscan::PackageReadResult package = bscan::read_package_map(package_json());
    expect(package.ok, "package map parses for TAP clocked simulation");
    if (!package.ok) {
        return;
    }
    const bscan::BsrInsertOptions options;
    const bscan::NetlistInsertResult result =
        bscan::insert_bsr_netlist(input, package.map, options);
    expect(result.ok, "inserted design is built for TAP clocked simulation");
    if (!result.ok) {
        return;
    }
    const db::Module* top = db::find_module(result.database.design(), result.database.design().top);
    expect(top != nullptr, "inserted TAP design has a top module");
    if (top == nullptr) {
        return;
    }
    std::vector<bscan::CellType> cell_types;
    for (const bscan::BoundaryCell& cell : result.bsr.cells) {
        cell_types.push_back(cell.cell);
    }
    const bscan::TapConfig config;
    bscan::TapModel model(config, cell_types);
    ClockedNetlist net(result.database);
    net.set_input("a", gmax::sim::Logic4::One);
    net.set_input("b", gmax::sim::Logic4::Zero);
    net.set_input("rx", gmax::sim::Logic4::One);
    net.set_input("oe", gmax::sim::Logic4::One);

    // Asynchronous reset clears the TAP state, bypass and data registers and
    // presets the instruction register to the reset instruction (IDCODE).
    net.drive(false, false, false);
    model.reset();
    check_tap_matches_model(net, config, model, "reset");
    expect(net.get("tdo") == gmax::sim::Logic4::Zero,
           "reset selects IDCODE and drives tdo from the cleared IDCODE register");

    // Release reset and walk every TAP state through both pause paths.
    net.drive(false, false, true);
    const std::vector<bool> tour = {false, true, false, false, false, true,  false, true,  false,
                                    true,  true, true,  true,  false, false, true,  false, true,
                                    false, true, true,  false, true,  true,  true};
    for (const bool tms : tour) {
        step_checked(net, result.database, *top, config, model, tms, false);
    }
    expect(model.state() == bscan::TapState::TestLogicReset, "state tour ends in Test-Logic-Reset");

    // Assert reset again and scan the 32-bit IDCODE register out of the netlist.
    net.drive(false, false, false);
    model.reset();
    check_tap_matches_model(net, config, model, "second reset");
    net.drive(false, false, true);
    step_checked(net, result.database, *top, config, model, false, false);
    step_checked(net, result.database, *top, config, model, true, false);
    step_checked(net, result.database, *top, config, model, false, false);
    step_checked(net, result.database, *top, config, model, false, false);
    std::uint32_t shifted_idcode = 0;
    for (std::uint32_t bit = 0; bit < 32; ++bit) {
        const bool tdo = step_checked(net, result.database, *top, config, model, bit == 31, false);
        if (tdo) {
            shifted_idcode |= 1u << bit;
        }
    }
    expect(shifted_idcode == config.idcode, "inserted TAP shifts out the IDCODE");

    // Scan EXTEST into the instruction register and check capture and shift of
    // the IR against TapModel on every cycle.
    const std::vector<bool> to_ir_shift = {true, false, true, true, false, false};
    for (const bool tms : to_ir_shift) {
        step_checked(net, result.database, *top, config, model, tms, false);
    }
    std::uint32_t captured_ir = 0;
    for (std::uint32_t bit = 0; bit < config.ir_length; ++bit) {
        const bool tdo = step_checked(net, result.database, *top, config, model, bit == 3, false);
        if (tdo) {
            captured_ir |= 1u << bit;
        }
    }
    expect(captured_ir == 1u, "inserted TAP captures the IR pattern 0001");
    step_checked(net, result.database, *top, config, model, true, false);
    step_checked(net, result.database, *top, config, model, false, false);
    expect(model.instruction() == bscan::Instruction::Extest,
           "TapModel selects EXTEST after Update-IR");

    // EXTEST selects the boundary register: capture the fixture cell data,
    // shift six bits out of cell 0, and compare tdo with TapModel.
    step_checked(net, result.database, *top, config, model, true, false);
    net.drive(false, false, true);
    std::vector<bool> expected_boundary;
    capture_values_from_netlist(result.database, *top, net, expected_boundary);
    step_checked(net, result.database, *top, config, model, false, false);
    step_checked(net, result.database, *top, config, model, false, false);
    std::vector<bool> shifted_boundary;
    for (std::uint32_t bit = 0; bit < 6; ++bit) {
        shifted_boundary.push_back(
            step_checked(net, result.database, *top, config, model, bit == 5, false));
    }
    expect(shifted_boundary == expected_boundary,
           "inserted TAP shifts out the boundary register from cell 0");
    step_checked(net, result.database, *top, config, model, true, false);
    step_checked(net, result.database, *top, config, model, false, false);

    // Scan BYPASS and shift a short pattern through the bypass register.
    step_checked(net, result.database, *top, config, model, true, false);
    step_checked(net, result.database, *top, config, model, true, false);
    step_checked(net, result.database, *top, config, model, false, false);
    step_checked(net, result.database, *top, config, model, false, false);
    for (std::uint32_t bit = 0; bit < config.ir_length; ++bit) {
        step_checked(net, result.database, *top, config, model, bit == 3, true);
    }
    step_checked(net, result.database, *top, config, model, true, false);
    step_checked(net, result.database, *top, config, model, false, false);
    expect(model.instruction() == bscan::Instruction::Bypass,
           "TapModel selects BYPASS after Update-IR");
    step_checked(net, result.database, *top, config, model, true, false);
    step_checked(net, result.database, *top, config, model, false, false);
    step_checked(net, result.database, *top, config, model, false, false);
    std::vector<bool> bypass_tdo;
    const std::vector<bool> bypass_tdi = {true, false, true, true};
    for (std::size_t bit = 0; bit < bypass_tdi.size(); ++bit) {
        bypass_tdo.push_back(step_checked(net, result.database, *top, config, model,
                                          bit + 1 == bypass_tdi.size(), bypass_tdi[bit]));
    }
    expect(bypass_tdo == std::vector<bool>({false, true, false, true}),
           "inserted TAP shifts the bypass register and selects it on tdo");

    // Asynchronous reset from Shift-DR clears the state and restores IDCODE.
    step_checked(net, result.database, *top, config, model, true, false);
    step_checked(net, result.database, *top, config, model, false, false);
    step_checked(net, result.database, *top, config, model, true, false);
    step_checked(net, result.database, *top, config, model, false, false);
    step_checked(net, result.database, *top, config, model, false, false);
    expect(model.state() == bscan::TapState::ShiftDr, "TAP reaches Shift-DR before reset");
    net.drive(false, false, false);
    model.reset();
    check_tap_matches_model(net, config, model, "reset from Shift-DR");
    expect(net.get("tdo") == gmax::sim::Logic4::Zero,
           "reset from Shift-DR selects the reset IDCODE register");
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

    // WP-502: TAP controller and instruction register are instantiated and
    // connected to the boundary register and tdo.
    const db::Gate* tdo_original = find_gate(*top, "g_tdo");
    expect(tdo_original != nullptr && tdo_original->out == "tdo_core",
           "original tdo driver moves to the tdo core net");
    const db::Gate* tdo_mux = find_gate(*top, "bscan_tap_tdo_mux");
    expect(tdo_mux != nullptr && tdo_mux->type == db::GateType::Mux2 && tdo_mux->out == "tdo",
           "TAP tdo mux drives the tdo output");
    const db::Gate* tap_reset = find_gate(*top, "bscan_tap_reset");
    expect(tap_reset != nullptr && tap_reset->type == db::GateType::Not &&
               tap_reset->fanins.size() == 1 && tap_reset->fanins[0] == "trst_n",
           "trst_n is inverted into the TAP reset net");
    for (std::size_t bit = 0; bit < 4; ++bit) {
        const db::Gate* state_ff = find_gate(*top, "bscan_tap_state_ff_" + std::to_string(bit));
        expect(state_ff != nullptr && state_ff->type == db::GateType::Dff &&
                   state_ff->fanins.size() >= 2 && state_ff->fanins[1] == "tck" &&
                   !state_ff->async_clear.empty() &&
                   state_ff->out == "bscan_tap_state_" + std::to_string(bit),
               "TAP state flop is clocked by tck and has the reset control");
    }
    for (std::size_t bit = 0; bit < 4; ++bit) {
        const db::Gate* shift_ff = find_gate(*top, "bscan_ir_shift_ff_" + std::to_string(bit));
        const db::Gate* update_ff = find_gate(*top, "bscan_ir_update_ff_" + std::to_string(bit));
        expect(shift_ff != nullptr && shift_ff->type == db::GateType::Dff &&
                   shift_ff->fanins[1] == "tck" &&
                   shift_ff->out == "bscan_ir_shift_" + std::to_string(bit),
               "instruction register shift flop exists");
        expect(update_ff != nullptr && update_ff->type == db::GateType::Dff &&
                   update_ff->fanins[1] == "tck" &&
                   update_ff->out == "bscan_ir_update_" + std::to_string(bit),
               "instruction register update flop exists");
    }
    expect(find_gate(*top, "bscan_ir_capture") != nullptr &&
               find_gate(*top, "bscan_ir_shift") != nullptr &&
               find_gate(*top, "bscan_ir_update") != nullptr,
           "TAP state decodes connect to the instruction register");
    expect(find_gate(*top, "bscan_bypass_ff") != nullptr &&
               find_gate(*top, "bscan_idcode_ff_0") != nullptr &&
               find_gate(*top, "bscan_idcode_ff_31") != nullptr,
           "bypass and IDCODE registers are instantiated");
    const auto driven_by = [&](const std::string& net, const db::GateType type) {
        const db::NetId id = find_net(result.database, net);
        if (id == db::kInvalidId) {
            return false;
        }
        const db::FlatNetlist& flat = result.database.flat();
        const std::uint32_t driver = flat.driver[id];
        return driver != db::kInvalidId && driver < flat.gate_count() && flat.type[driver] == type;
    };
    expect(driven_by("bscan_capture", db::GateType::And2) &&
               driven_by("bscan_shift", db::GateType::And2) &&
               driven_by("bscan_update", db::GateType::And2),
           "boundary-register test-mode nets are driven by TAP decode gates");
    expect(driven_by("tdo", db::GateType::Mux2), "tdo is driven by the TAP mux");
    expect(find_net(result.database, "bscan_bsr_shift_out") != db::kInvalidId,
           "boundary chain shift-out net reaches the TAP");

    // Functional-mode bypass equivalence: every input pattern gives the same
    // functional outputs in the input and inserted designs with test mode off.
    // tdo is a TAP pin and is driven by the TAP mux, so it is not compared.
    const std::vector<std::string> outputs = {"y", "io"};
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
    expect(report.find("\"tap\":true") != std::string::npos, "insert report records the TAP");
    expect(report.find("\"ir_length\":4") != std::string::npos,
           "insert report records the IR length");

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

void test_tap_options() {
    const bscan::PackageReadResult package = bscan::read_package_map(package_json());
    expect(package.ok, "package map parses for TAP option tests");
    if (!package.ok) {
        return;
    }
    bscan::BsrInsertOptions options;
    options.tap.ir_length = 5;
    const bscan::NetlistInsertResult five =
        bscan::insert_bsr_netlist(make_database(), package.map, options);
    expect(five.ok && five.tap_inserted && five.ir_length == 5,
           "custom IR length is recorded and inserted");
    const db::Module* top =
        five.ok ? db::find_module(five.database.design(), five.database.design().top) : nullptr;
    expect(top != nullptr && find_gate(*top, "bscan_ir_shift_ff_4") != nullptr &&
               find_gate(*top, "bscan_ir_update_ff_4") != nullptr &&
               find_gate(*top, "bscan_ir_shift_ff_5") == nullptr,
           "custom IR length creates exactly five shift and update flops");

    // A design without trst_n ties the TAP reset inactive.
    db::DesignDb no_trst;
    no_trst.design() = make_design(false);
    expect(no_trst.flatten().ok(), "no-trst fixture flattens");
    bscan::BsrInsertOptions plain_options;
    const bscan::NetlistInsertResult no_reset =
        bscan::insert_bsr_netlist(no_trst, package.map, plain_options);
    expect(no_reset.ok, "insertion works without trst_n");
    const db::Module* no_reset_top =
        no_reset.ok ? db::find_module(no_reset.database.design(), no_reset.database.design().top)
                    : nullptr;
    const db::Gate* reset_tie =
        no_reset_top == nullptr ? nullptr : find_gate(*no_reset_top, "bscan_tap_reset_tie");
    expect(reset_tie != nullptr && reset_tie->type == db::GateType::Tie0 &&
               reset_tie->out == "bscan_tap_reset",
           "missing trst_n uses a tie-low TAP reset net");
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
    test_tap_options();
    test_clocked_tap();
    test_refusals();
    if (failures == 0) {
        std::cout << "bscan_insert: all tests passed\n";
        return 0;
    }
    std::cerr << failures << " test(s) failed\n";
    return 1;
}
