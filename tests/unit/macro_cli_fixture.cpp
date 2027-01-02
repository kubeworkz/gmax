// Process-level CLI fixture for WP-511: save a design with one functionless
// SRAM macro module (`sram_a`) instantiated once, next to a generic black-box
// module that must stay untouched by `read_macro`.

#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "core/db/db.h"

namespace db = gmax::db;

namespace {

db::Module blackbox_module(const std::string& name) {
    db::Module module;
    module.name = name;
    module.inputs = {"clk", "en", "we", "addr", "wdata"};
    module.outputs = {"rdata"};
    db::Gate gate;
    gate.type = db::GateType::Blackbox;
    gate.name = "g_bb";
    gate.fanins = {"clk", "en", "we", "addr", "wdata"};
    gate.out = "rdata";
    module.gates = {gate};
    return module;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: macro_cli_fixture <output.dfdb>" << std::endl;
        return 1;
    }

    db::Design design;
    design.top = "top";

    db::Module top;
    top.name = "top";
    top.inputs = {"clk", "en", "we", "addr", "wdata"};
    top.outputs = {"rdata", "other_rdata"};

    db::Instance memory;
    memory.path = "u_mem";
    memory.module = "sram_a";
    memory.connections = {{"clk", "clk"},   {"en", "en"},       {"we", "we"},
                          {"addr", "addr"}, {"wdata", "wdata"}, {"rdata", "rdata"}};
    db::Instance other;
    other.path = "u_other";
    other.module = "sram_b";
    other.connections = {{"clk", "clk"},   {"en", "en"},       {"we", "we"},
                         {"addr", "addr"}, {"wdata", "wdata"}, {"rdata", "other_rdata"}};

    design.modules = {top, blackbox_module("sram_a"), blackbox_module("sram_b")};
    design.instances = {memory, other};

    db::DesignDb database;
    database.design() = std::move(design);
    const db::Status flattened = database.flatten();
    if (!flattened.ok()) {
        std::cerr << "fixture flatten failed: " << flattened.message() << std::endl;
        return 1;
    }
    const db::Status saved = database.save(argv[1]);
    if (!saved.ok()) {
        std::cerr << "fixture save failed: " << saved.message() << std::endl;
        return 1;
    }
    return 0;
}
