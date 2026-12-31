// Process-level CLI fixture for WP-101/WP-102: save a 64-flop design whose Dff
// gates carry the Liberty DFF_X1 cell index, so insert_scan can resolve the
// scan-cell mapping row and produce eight chains of eight cells.

#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "core/db/db.h"
#include "core/frontend/liberty.h"

namespace db = gmax::db;

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: scan_fixture <output.dfdb> <liberty.lib>" << std::endl;
        return 1;
    }
    gmax::frontend::Library library;
    const db::Status read = gmax::frontend::read_library_file(argv[2], library);
    if (!read.ok()) {
        std::cerr << "fixture liberty failed: " << read.message() << std::endl;
        return 1;
    }
    const gmax::frontend::Cell* dff = library.find_cell("DFF_X1");
    if (dff == nullptr) {
        std::cerr << "fixture liberty has no DFF_X1" << std::endl;
        return 1;
    }

    db::Design design;
    design.top = "scan_top";
    db::Module top;
    top.name = design.top;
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
        gate.lib_cell = dff->index;
        top.gates.push_back(std::move(gate));
    }
    design.modules.push_back(std::move(top));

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
