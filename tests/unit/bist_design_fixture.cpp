// WP-515/516 process fixture: a full design with 41 attached SRAM instances
// around a shared clock, matching the plan's 41-macro count. Forty instances
// use sram_a (2 x 4) and one uses sram_b (1 x 2).

#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "core/bist/sram.h"
#include "core/db/db.h"

namespace db = gmax::db;
namespace bist = gmax::bist;

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: bist_design_fixture <output.dfdb>" << std::endl;
        return 1;
    }
    db::Design design;
    design.top = "bist_top";
    db::Module top;
    top.name = design.top;
    top.inputs = {"clk", "en", "we", "addr", "wdata"};
    top.outputs = {"rdata"};
    design.modules.push_back(top);
    const auto add_macro = [&](const std::string& name) {
        db::Module module;
        module.name = name;
        module.inputs = {"clk", "en", "we", "addr", "wdata"};
        module.outputs = {"rdata"};
        db::Gate gate;
        gate.type = db::GateType::Blackbox;
        gate.name = "g_sram";
        gate.fanins = {"clk", "en", "we", "addr", "wdata"};
        gate.out = "rdata";
        module.gates = {gate};
        design.modules.push_back(module);
    };
    add_macro("sram_a");
    add_macro("sram_b");
    for (int index = 0; index < 40; ++index) {
        db::Instance instance;
        instance.path = "u_mem_" + std::string(index < 10 ? "0" : "") + std::to_string(index);
        instance.module = "sram_a";
        instance.connections = {{"clk", "clk"},     {"en", "en"},
                                {"we", "we"},       {"addr", "addr"},
                                {"wdata", "wdata"}, {"rdata", instance.path + "_rdata"}};
        design.instances.push_back(instance);
    }
    db::Instance small;
    small.path = "u_small";
    small.module = "sram_b";
    small.connections = {{"clk", "clk"},   {"en", "en"},       {"we", "we"},
                         {"addr", "addr"}, {"wdata", "wdata"}, {"rdata", "u_small_rdata"}};
    design.instances.push_back(small);

    db::DesignDb database;
    database.design() = std::move(design);
    if (!database.flatten().ok()) {
        std::cerr << "fixture flatten failed" << std::endl;
        return 1;
    }
    const auto attach = [&](const std::string& text) {
        const bist::MacroIntakeResult parsed = bist::parse_macro(text);
        if (!parsed.ok || !bist::attach_memory(database, parsed.macro).ok) {
            std::cerr << "fixture attach failed for " << text << std::endl;
            return false;
        }
        return true;
    };
    if (!attach("{\"name\":\"sram_a\",\"address_bits\":2,\"data_bits\":4}") ||
        !attach("{\"name\":\"sram_b\",\"address_bits\":1,\"data_bits\":2}")) {
        return 1;
    }
    if (!database.save(argv[1]).ok()) {
        std::cerr << "fixture save failed" << std::endl;
        return 1;
    }
    return 0;
}
