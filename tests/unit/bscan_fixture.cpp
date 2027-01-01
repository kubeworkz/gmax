// Process-level CLI fixture for WP-501..WP-506: save a small design with TAP
// ports and functional pins that a package map can describe.

#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "core/db/db.h"

namespace db = gmax::db;

namespace {

db::Gate buffer(const std::string& name, const std::string& input, const std::string& output) {
    db::Gate gate;
    gate.type = db::GateType::Buf;
    gate.name = name;
    gate.fanins = {input};
    gate.out = output;
    return gate;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: bscan_fixture <output.dfdb>" << std::endl;
        return 1;
    }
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
