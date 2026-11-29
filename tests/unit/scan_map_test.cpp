// WP-104 slice 1: the chain map, the fallback map derivation and the PPI/PPO
// view built over them. Library only: no frame, no grading result and no CLI
// surface is exercised here. Framework-free like the other unit tests.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/db.h"
#include "core/db/flat.h"
#include "core/db/ids.h"
#include "core/db/string_table.h"
#include "core/dft/scan_map.h"

namespace db = gmax::db;
namespace scan = gmax::scan;

namespace {

int failures = 0;

void expect(const bool ok, const std::string_view what) {
    if (!ok) {
        std::cerr << "FAIL " << what << std::endl;
        ++failures;
    }
}

db::Gate gate(db::GateType type, std::string name, std::vector<std::string> fanins,
              std::string out) {
    db::Gate result;
    result.type = type;
    result.name = std::move(name);
    result.fanins = std::move(fanins);
    result.out = std::move(out);
    return result;
}

// Two scan cells in series and one ordinary flop, so the view has a mapped pair,
// an unmapped element beside it and a D input that is itself another cell's Q.
// `with_scan_cells` false removes the two scan cells and keeps the flop, which is
// the design the empty fallback map is derived from.
db::DesignDb make_database(const bool with_scan_cells = true) {
    db::Design source;
    source.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"d", "clk_a"};
    top.outputs = {"q_a0", "q_a1", "q_x"};
    top.gates = {
        gate(db::GateType::Dff, "ff_x", {"d", "clk_a"}, "n_x"),
        gate(db::GateType::Buf, "g_x", {"n_x"}, "q_x"),
    };
    if (with_scan_cells) {
        top.gates.push_back(gate(db::GateType::ScanCell, "ff_a0", {"d", "clk_a"}, "n_a0"));
        top.gates.push_back(gate(db::GateType::Buf, "g_a0", {"n_a0"}, "q_a0"));
        top.gates.push_back(gate(db::GateType::ScanCell, "ff_a1", {"q_a0", "clk_a"}, "n_a1"));
        top.gates.push_back(gate(db::GateType::Buf, "g_a1", {"n_a1"}, "q_a1"));
    }
    source.modules = {top};

    db::DesignDb database;
    database.design() = std::move(source);
    (void)database.flatten();
    return database;
}

db::GateId gate_named(const db::DesignDb& database, const std::string_view name) {
    const db::FlatNetlist& flat = database.flat();
    for (db::GateId gate = 0; gate < flat.gate_count(); ++gate) {
        if (database.strings().at(flat.name_id[flat.out_net[gate]]) == name) {
            return gate;
        }
    }
    return db::kInvalidId;
}

db::NetId net_named(const db::DesignDb& database, const std::string_view name) {
    const db::FlatNetlist& flat = database.flat();
    for (db::NetId net = 0; net < flat.net_count(); ++net) {
        if (database.strings().at(flat.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

// The gate order the flattening produced, which is what "netlist gate order"
// means once the design is canonical.
std::vector<db::GateId> scan_gates(const db::FlatNetlist& flat) {
    std::vector<db::GateId> result;
    for (db::GateId gate = 0; gate < flat.gate_count(); ++gate) {
        if (flat.type[gate] == db::GateType::ScanCell) {
            result.push_back(gate);
        }
    }
    return result;
}

void test_derived_map_follows_gate_order() {
    const db::DesignDb database = make_database();
    const scan::ChainMap map = scan::derive_chain_map(database.flat());

    expect(map.derived, "the fallback map says it was derived");
    expect(map.chains.size() == 1, "the fallback map is one chain");
    if (map.chains.size() != 1) {
        return;
    }
    const scan::ScanChain& chain = map.chains.front();
    expect(chain.cells == scan_gates(database.flat()),
           "every scan cell appears once, in netlist gate order");
    expect(chain.cells.size() == 2, "both scan cells are in the fallback chain");
    expect(chain.name.empty(), "a derived chain has no physical name");
    expect(chain.scan_in.empty() && chain.scan_out.empty(), "a derived chain names no scan pin");
    expect(map.scan_enable.empty(), "the fallback map leaves scan-enable unresolved");
}

void test_view_roles() {
    const db::DesignDb database = make_database();
    const db::FlatNetlist& flat = database.flat();
    const scan::ChainMap map = scan::derive_chain_map(flat);

    scan::ScanView view;
    const db::Status built = scan::build_scan_view(map, flat, view);
    expect(built.ok(), "the derived map builds a view");
    expect(view.derived, "the view keeps the map's provenance");
    expect(view.cells.size() == 2, "one view entry per mapped cell");

    for (const scan::ScanCellView& cell : view.cells) {
        expect(flat.type[cell.cell] == db::GateType::ScanCell, "a view entry names a scan cell");
        expect(cell.q_net == flat.out_net[cell.cell], "Q is the gate's output net");
        const std::uint32_t begin = flat.fanin_begin[cell.cell];
        expect(cell.d_net == flat.fanins[begin], "D is the first fanin");
        expect(cell.clock_net == flat.fanins[begin + 1], "the clock is the second fanin");
        expect(cell.chain == 0, "the fallback chain is chain 0");
        expect(cell.bit == static_cast<std::uint32_t>(&cell - view.cells.data()),
               "bit order equals the fallback chain's cell order");
        expect(cell.q_net != cell.d_net, "Q and D are different nets");
    }

    const scan::ScanCellView& first = view.cells.front();
    expect(first.q_net == net_named(database, "n_a0"), "the first cell's Q is n_a0");
    expect(first.d_net == net_named(database, "d"), "the first cell's D is the primary input");
    expect(first.clock_net == net_named(database, "clk_a"), "the first cell's clock is clk_a");
}

void test_unmapped_element_is_absent() {
    const db::DesignDb database = make_database();
    const db::FlatNetlist& flat = database.flat();
    const db::GateId flop = gate_named(database, "n_x");
    expect(flop != db::kInvalidId, "the fixture has an ordinary flop");
    expect(flat.type[flop] == db::GateType::Dff, "the ordinary flop is a Dff in the netlist");

    const scan::ChainMap map = scan::derive_chain_map(flat);
    scan::ScanView view;
    (void)scan::build_scan_view(map, flat, view);
    for (const scan::ScanCellView& cell : view.cells) {
        expect(cell.cell != flop, "an unmapped Dff is not in the view");
    }
}

void test_design_without_scan_cells() {
    const db::DesignDb database = make_database(false);
    const scan::ChainMap map = scan::derive_chain_map(database.flat());
    expect(map.derived, "an empty fallback map is still derived");
    expect(map.chains.empty(), "a design with no scan cell yields no chain");

    scan::ScanView view;
    const db::Status built = scan::build_scan_view(map, database.flat(), view);
    expect(built.ok(), "an empty map builds an empty view");
    expect(view.cells.empty(), "the view holds no cell");
    expect(view.derived, "the empty view records its provenance");
}

void test_derivation_is_deterministic() {
    const db::DesignDb database = make_database();
    const scan::ChainMap first = scan::derive_chain_map(database.flat());
    const scan::ChainMap second = scan::derive_chain_map(database.flat());
    expect(first == second, "the same design always yields the same map");

    scan::ScanView view_a;
    scan::ScanView view_b;
    (void)scan::build_scan_view(first, database.flat(), view_a);
    (void)scan::build_scan_view(second, database.flat(), view_b);
    expect(view_a == view_b, "the same map always yields the same view");
}

void test_chain_and_bit_positions() {
    const db::DesignDb database = make_database();
    const db::FlatNetlist& flat = database.flat();
    const db::GateId a0 = gate_named(database, "n_a0");
    const db::GateId a1 = gate_named(database, "n_a1");

    scan::ChainMap map;
    map.scan_enable = "se";
    scan::ScanChain first;
    first.name = "first";
    first.cells = {a1, a0};
    first.scan_in = "si_first";
    first.scan_out = "so_first";
    scan::ScanChain second;
    second.name = "second";
    second.cells = {};
    map.chains = {first, second};

    scan::ScanView view;
    const db::Status built = scan::build_scan_view(map, flat, view);
    expect(built.ok(), "a stitched map builds a view");
    expect(!view.derived, "the view inherits derived: false");
    expect(view.cells.size() == 2, "an empty chain contributes no position");
    if (view.cells.size() != 2) {
        return;
    }
    expect(view.cells[0].cell == a1 && view.cells[0].chain == 0 && view.cells[0].bit == 0,
           "the first chain's bit 0 is the cell nearest scan-out");
    expect(view.cells[1].cell == a0 && view.cells[1].chain == 0 && view.cells[1].bit == 1,
           "bit order follows the map, not gate order");
}

void test_unusable_map_is_refused() {
    const db::DesignDb database = make_database();
    const db::FlatNetlist& flat = database.flat();
    const db::GateId a0 = gate_named(database, "n_a0");
    const db::GateId flop = gate_named(database, "n_x");

    scan::ChainMap wrong_gate;
    scan::ScanChain chain;
    chain.name = "bad";
    chain.cells = {flop};
    wrong_gate.chains = {chain};
    scan::ScanView view;
    const db::Status not_scan = scan::build_scan_view(wrong_gate, flat, view);
    expect(!not_scan.ok(), "a Dff in a chain is refused");
    expect(not_scan.message().find("bad") != std::string::npos, "the refusal names the chain");

    scan::ChainMap duplicate;
    chain.cells = {a0, a0};
    duplicate.chains = {chain};
    const db::Status repeated = scan::build_scan_view(duplicate, flat, view);
    expect(!repeated.ok(), "a cell named twice in one chain is refused");

    scan::ChainMap missing;
    chain.cells = {a0, static_cast<db::GateId>(flat.gate_count()) + 7};
    missing.chains = {chain};
    const db::Status absent = scan::build_scan_view(missing, flat, view);
    expect(!absent.ok(), "a gate id the netlist does not have is refused");
}

}  // namespace

int main() {
    test_derived_map_follows_gate_order();
    test_view_roles();
    test_unmapped_element_is_absent();
    test_design_without_scan_cells();
    test_derivation_is_deterministic();
    test_chain_and_bit_positions();
    test_unusable_map_is_refused();
    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "scan_map: all tests passed" << std::endl;
    return 0;
}
