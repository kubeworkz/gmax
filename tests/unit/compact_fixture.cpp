// Process-level design fixture for WP-105 slices 2 and 3:
//
//   static        two independent cones with a conflict between them, y1 = a AND b
//                 and y2 = NOT(a) AND c, with two faults in each cone. The faults
//                 in one cone share one pattern, and the two cones disagree on `a`,
//                 so the greedy merge pass packs four patterns into two.
//   dynamic       two faults that share one capture frame but whose individual
//                 patterns fix conflicting values of `x`: nC = x AND c (needs x=1)
//                 and n2 = b AND c (whose search sets x=0 to pass yX = n2 XOR x).
//                 Merge leaves two patterns; absorb packs both into the first.
//
// usage: compact_fixture <static|dynamic> <output.dfdb> <output.faults>

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/atpg/fault_file.h"
#include "core/db/constraints.h"
#include "core/db/db.h"
#include "core/sim/fault.h"

namespace db = gmax::db;
namespace atpg = gmax::atpg;
namespace sim = gmax::sim;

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

db::NetId net_named(const db::DesignDb& database, const std::string_view name) {
    const db::FlatNetlist& flat = database.flat();
    for (db::NetId net = 0; net < flat.net_count(); ++net) {
        if (database.strings().at(flat.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

db::ConstraintClock clock(const std::string& name, const double period) {
    db::ConstraintClock result;
    result.name = name;
    result.period = period;
    result.source = name;
    return result;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        std::cerr << "usage: compact_fixture <static> <output.dfdb> <output.faults>" << std::endl;
        return 1;
    }
    const std::string mode = argv[1];
    if (mode != "static" && mode != "dynamic") {
        std::cerr << "unknown mode '" << mode << "'" << std::endl;
        return 1;
    }

    db::Design design;
    design.top = "top";
    db::Module top;
    top.name = "top";
    std::vector<std::string> fault_nets;
    if (mode == "static") {
        top.inputs = {"a", "b", "c", "clk"};
        top.outputs = {"y1", "y2"};
        top.gates = {
            gate(db::GateType::And2, "g_n1", {"a", "b"}, "n1"),
            gate(db::GateType::Buf, "g_y1", {"n1"}, "y1"),
            gate(db::GateType::Not, "g_ai", {"a"}, "ai"),
            gate(db::GateType::And2, "g_n2", {"ai", "c"}, "n2"),
            gate(db::GateType::Buf, "g_y2", {"n2"}, "y2"),
            // One state element keeps the declared clock non-idle so the derived
            // capture procedure has a frame; nothing reads its output.
            gate(db::GateType::Dff, "ff_dead", {"a", "clk"}, "n_dead"),
        };
        fault_nets = {"n1", "y1", "n2", "y2"};
    } else {
        top.inputs = {"b", "c", "x", "clk"};
        top.outputs = {"yC", "yX"};
        top.gates = {
            // A fault on n2 propagates through XOR whatever `x` is, but PODEM
            // sets the unknown side to 0, so its pattern fixes x=0.
            gate(db::GateType::And2, "g_n2", {"b", "c"}, "n2"),
            gate(db::GateType::Xor2, "g_yX", {"n2", "x"}, "yX"),
            gate(db::GateType::And2, "g_nC", {"x", "c"}, "nC"),
            gate(db::GateType::Buf, "g_yC", {"nC"}, "yC"),
            gate(db::GateType::Dff, "ff_dead", {"b", "clk"}, "n_dead"),
        };
        fault_nets = {"nC", "n2"};
    }
    design.modules = {top};

    db::DesignDb database;
    database.design() = std::move(design);
    const db::Status flattened = database.flatten();
    if (!flattened.ok()) {
        std::cerr << "fixture flatten failed: " << flattened.message() << std::endl;
        return 1;
    }

    db::Constraints constraints;
    constraints.present = true;
    constraints.complete = true;
    constraints.clocks = {clock("clk", 10.0)};
    database.constraints() = std::move(constraints);

    const db::Status saved = database.save(argv[2]);
    if (!saved.ok()) {
        std::cerr << "fixture save failed: " << saved.message() << std::endl;
        return 1;
    }

    std::vector<db::NetId> nets;
    for (const std::string& name : fault_nets) {
        const db::NetId net = net_named(database, name);
        if (net == db::kInvalidId) {
            std::cerr << "fixture is missing expected net '" << name << "'" << std::endl;
            return 1;
        }
        nets.push_back(net);
    }

    std::vector<sim::Fault> raw;
    std::vector<std::uint32_t> mapping;
    for (std::size_t i = 0; i < nets.size(); ++i) {
        raw.push_back({nets[i], sim::StuckValue::Zero});
        mapping.push_back(static_cast<std::uint32_t>(i));
    }
    atpg::CollapsedFaultList collapsed;
    collapsed.faults = raw;
    collapsed.raw_to_collapsed = mapping;
    const db::Status written = atpg::write_faults(argv[3], database, raw, collapsed);
    if (!written.ok()) {
        std::cerr << "fixture write_faults failed: " << written.message() << std::endl;
        return 1;
    }
    return 0;
}
