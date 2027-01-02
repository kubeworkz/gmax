// Full-design ATPG fixture for WP-2xx: a small glued-logic design around one
// attached SRAM macro. The macro is a BLACKBOX module until attach_memory turns
// it into a MEMORY gate and stores the geometry metadata. The logic before and
// after the macro is testable through the memory cut boundary; the SRAM array
// itself is excluded as MEMORY_ARRAY.

#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "core/bist/sram.h"
#include "core/db/db.h"

namespace db = gmax::db;

namespace {

db::Gate gate(db::GateType type, std::string name, std::vector<std::string> fanins,
              std::string out) {
    db::Gate result;
    result.type = type;
    result.name = std::move(name);
    result.fanins = std::move(fanins);
    result.out = std::move(out);
    return result;
}

db::Module memory_module() {
    db::Module module;
    module.name = "sram_a";
    module.inputs = {"clk", "en", "we", "addr", "wdata"};
    module.outputs = {"rdata"};
    module.gates = {
        gate(db::GateType::Blackbox, "g_sram", {"clk", "en", "we", "addr", "wdata"}, "rdata")};
    return module;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: full_design_fixture <output.dfdb>" << std::endl;
        return 1;
    }
    db::Design design;
    design.top = "full_top";
    db::Module top;
    top.name = design.top;
    top.inputs = {"clk", "en", "we", "addr", "wdata", "a", "b", "c"};
    top.outputs = {"y", "z"};
    top.gates = {
        gate(db::GateType::Xor2, "g_n1", {"a", "b"}, "n1"),
        gate(db::GateType::And2, "g_n2", {"n1", "c"}, "n2"),
        gate(db::GateType::Buf, "g_y", {"n2"}, "y"),
        gate(db::GateType::Xor2, "g_n3", {"rdata", "a"}, "n3"),
        gate(db::GateType::And2, "g_n4", {"n3", "b"}, "n4"),
        gate(db::GateType::Not, "g_z", {"n4"}, "z"),
    };
    db::Instance memory;
    memory.path = "u_mem";
    memory.module = "sram_a";
    memory.connections = {{"clk", "clk"},   {"en", "en"},       {"we", "we"},
                          {"addr", "addr"}, {"wdata", "wdata"}, {"rdata", "rdata"}};
    design.modules = {top, memory_module()};
    design.instances = {memory};

    db::DesignDb database;
    database.design() = std::move(design);
    const db::Status flattened = database.flatten();
    if (!flattened.ok()) {
        std::cerr << "fixture flatten failed: " << flattened.message() << std::endl;
        return 1;
    }
    const gmax::bist::MacroIntakeResult intake = gmax::bist::parse_macro(R"({
      "name": "sram_a",
      "address_bits": 2,
      "data_bits": 4,
      "pins": {"clock": "clk", "enable": "en", "write_enable": "we",
               "address": "addr", "write_data": "wdata", "read_data": "rdata"}
    })");
    if (!intake.ok) {
        std::cerr << "fixture macro metadata failed" << std::endl;
        return 1;
    }
    const gmax::bist::MemoryAttachResult attached =
        gmax::bist::attach_memory(database, intake.macro);
    if (!attached.ok) {
        std::cerr << "fixture attach failed: "
                  << (attached.errors.empty() ? std::string("unknown") : attached.errors.front())
                  << std::endl;
        return 1;
    }
    const db::Status saved = database.save(argv[1]);
    if (!saved.ok()) {
        std::cerr << "fixture save failed: " << saved.message() << std::endl;
        return 1;
    }
    return 0;
}
