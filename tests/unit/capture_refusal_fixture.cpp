// Process-level design fixture for ADR-013 sections 2 and 4:
//
//   no-clock      both declared clocks clock no state-holding gate, so the
//                 clock-level exclusion would leave nothing to pulse and condition
//                 5 refuses the run;
//   boundary      clk_a clocks a flop and clk_b clocks nothing, so the list is not
//                 emptied and the run must grade;
//   partial-scan  eight clk_a elements, three of them scan cells, so condition 2
//                 refuses a sequential procedure that captures clk_a first;
//   full-scan     the same design with all eight scanned, so that procedure grades;
//   masking       the full-scan design plus one clk_b element nothing reads, so a
//                 run can mask clk_a and have a genuinely untestable fault beside
//                 the masked ones;
//   masked-combinational
//                 a masked clk_a element beside a fault fed only by the primary
//                 inputs, so the surviving pattern can be replayed from the drive
//                 plane instead of needing a state seed;
//   masked-crossing
//                 the same primary-input fault but observed after a clk_b flop, so
//                 a pattern for it needs a state seed at the observation;
//   masked-seeded a masked clk_a element beside a loaded clk_b scan cell feeding
//                 a primary output, so a pattern for a fault behind that cell is
//                 state-seeded by a PPI value the record carries.
//
// usage: capture_refusal_fixture
//            <no-clock|boundary|partial-scan|full-scan|masking|masked-combinational|
//             masked-crossing|masked-seeded>
//            <output.dfdb> <output.faults>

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
        std::cerr << "usage: capture_refusal_fixture "
                     "<no-clock|boundary|partial-scan|full-scan|masking|"
                     "masked-combinational|masked-crossing|masked-seeded> "
                     "<output.dfdb> <output.faults>"
                  << std::endl;
        return 1;
    }
    const std::string mode = argv[1];
    if (mode != "no-clock" && mode != "boundary" && mode != "partial-scan" && mode != "full-scan" &&
        mode != "masking" && mode != "masked-combinational" && mode != "masked-crossing" &&
        mode != "masked-seeded" && mode != "frame-observation" && mode != "frame-seed" &&
        mode != "frame-unseeded" && mode != "frame-mask") {
        std::cerr << "unknown mode '" << mode << "'" << std::endl;
        return 1;
    }

    db::Design design;
    design.top = "top";

    db::Module top;
    top.name = "top";
    top.inputs = {"a", "b", "clk_a", "clk_b"};
    top.outputs = {"y"};
    top.gates = {
        gate(db::GateType::And2, "g_and", {"a", "b"}, "n1"),
    };
    const bool scan_design = mode == "partial-scan" || mode == "full-scan" || mode == "masking";
    const bool comb_mask = mode == "masked-combinational";
    const bool crossing_mask = mode == "masked-crossing";
    const bool seeded_mask = mode == "masked-seeded";
    // WP-104 slice 3: three frame-model designs. `frame-observation` puts a fault
    // where only a scan cell's D input can see it; `frame-seed` and `frame-unseeded`
    // are the same logic sampled by a scan cell and by a plain flop, so the only
    // difference is whether the load frame can seed the net; `frame-mask` adds a
    // second domain so a sequential procedure can mask the first one.
    const bool frame_observation = mode == "frame-observation";
    const bool frame_seed =
        mode == "frame-seed" || mode == "frame-unseeded" || mode == "frame-mask";
    if (frame_observation) {
        top.inputs = {"a", "b", "clk_a"};
        top.outputs = {"q"};
        top.gates = {
            gate(db::GateType::And2, "g_d", {"a", "b"}, "n_d"),
            gate(db::GateType::ScanCell, "ff_q", {"n_d", "clk_a"}, "n_q"),
            gate(db::GateType::Buf, "g_q", {"n_q"}, "q"),
        };
    } else if (frame_seed) {
        // Only the unseeded control samples with a plain flop; the mask design
        // needs the sampled cell scanned or the intermediate-state condition would
        // refuse the sequential procedure before the mask is applied.
        const db::GateType sampled =
            mode == "frame-unseeded" ? db::GateType::Dff : db::GateType::ScanCell;
        top.inputs = {"a", "b", "clk_a", "clk_b"};
        top.outputs = {"q_t"};
        top.gates = {
            gate(sampled, "ff_s", {"a", "clk_a"}, "n_s"),
            gate(db::GateType::And2, "g_t", {"n_s", "b"}, "n_t"),
            gate(db::GateType::Buf, "g_qt", {"n_t"}, "q_t"),
        };
        if (mode == "frame-mask") {
            top.gates.push_back(gate(db::GateType::ScanCell, "ff_b", {"a", "clk_b"}, "n_b"));
        }
    } else if (comb_mask) {
        // A masked clk_a element beside a detection that reads only the primary
        // inputs: the surviving pattern replays from the drive plane, which is the
        // property the sequential `masking` design cannot offer.
        top.inputs = {"clk_a", "clk_b", "a", "b"};
        top.outputs = {"q_a0", "q_c"};
        top.gates = {
            gate(db::GateType::ScanCell, "ff_a0", {"a", "clk_a"}, "n_a0"),
            gate(db::GateType::Buf, "g_a0", {"n_a0"}, "q_a0"),
            gate(db::GateType::And2, "g_c", {"a", "b"}, "n_c"),
            gate(db::GateType::Buf, "g_qc", {"n_c"}, "q_c"),
            gate(db::GateType::ScanCell, "ff_dead", {"a", "clk_b"}, "n_dead"),
        };
    } else if (crossing_mask) {
        // The same primary-input fault as `masked-combinational`, but it reaches the
        // observation only through a clk_b flop: a pattern for it needs the flop's
        // seeded value, which this pattern IR slice does not record.
        top.inputs = {"clk_a", "clk_b", "a", "b"};
        top.outputs = {"q_a0", "q_d"};
        top.gates = {
            gate(db::GateType::ScanCell, "ff_a0", {"a", "clk_a"}, "n_a0"),
            gate(db::GateType::Buf, "g_a0", {"n_a0"}, "q_a0"),
            gate(db::GateType::And2, "g_d", {"a", "b"}, "n_d"),
            gate(db::GateType::Dff, "ff_d", {"n_d", "clk_b"}, "n_dq"),
            gate(db::GateType::Buf, "g_qd", {"n_dq"}, "q_d"),
        };
    } else if (seeded_mask) {
        // A masked clk_a cell beside a loaded clk_b scan cell whose Q feeds a
        // primary output. The mask removes clk_a, while the final capture frame's
        // clk_b cell is still seeded by the load frame, so a fault behind it is
        // detected and replay needs the recorded PPI value.
        top.inputs = {"clk_a", "clk_b", "a", "b"};
        top.outputs = {"q_a0", "q_t"};
        top.gates = {
            gate(db::GateType::ScanCell, "ff_a0", {"a", "clk_a"}, "n_a0"),
            gate(db::GateType::Buf, "g_a0", {"n_a0"}, "q_a0"),
            gate(db::GateType::ScanCell, "ff_s", {"b", "clk_b"}, "n_s"),
            gate(db::GateType::And2, "g_t", {"n_s", "b"}, "n_t"),
            gate(db::GateType::Buf, "g_qt", {"n_t"}, "q_t"),
        };
    } else if (mode == "boundary") {
        // clk_a clocks the only state-holding gate; clk_b clocks nothing.
        top.gates.push_back(gate(db::GateType::Dff, "ff", {"n1", "clk_a"}, "q"));
        top.gates.push_back(gate(db::GateType::Buf, "g_y", {"q"}, "y"));
    } else if (scan_design) {
        // Eight edge elements on clk_a and one on clk_b, with a lockup latch on the
        // path from a clk_a element: a sequential capture is DFT003-clean, so the
        // only question left is section 2's intermediate state. `full-scan` marks all
        // eight elements as scan cells; `partial-scan` marks three.
        const db::GateType repeated =
            mode == "partial-scan" ? db::GateType::Dff : db::GateType::ScanCell;
        top.inputs = {"clk_a", "clk_b", "d"};
        top.outputs.clear();
        top.gates.clear();
        for (std::size_t i = 0; i < 8; ++i) {
            const std::string name = "a" + std::to_string(i);
            top.gates.push_back(gate(i < 3 ? db::GateType::ScanCell : repeated, "ff_" + name,
                                     {"d", "clk_a"}, "n_" + name));
            top.gates.push_back(gate(db::GateType::Buf, "g_" + name, {"n_" + name}, "q_" + name));
            top.outputs.push_back("q_" + name);
        }
        top.gates.push_back(gate(db::GateType::Dlat, "dl_cross", {"n_a0", "clk_b"}, "n_hold"));
        top.gates.push_back(gate(db::GateType::Dff, "ff_b", {"n_hold", "clk_b"}, "n_b"));
        top.gates.push_back(gate(db::GateType::Buf, "g_b", {"n_b"}, "q_b"));
        top.outputs.push_back("q_b");
        if (mode == "masking") {
            // Nothing reads this element, so its fault is untestable in every run:
            // the masked run's per-fault list carries it beside the masked faults.
            top.gates.push_back(gate(db::GateType::ScanCell, "ff_dead", {"d", "clk_b"}, "n_dead"));
        }
    } else {
        top.gates.push_back(gate(db::GateType::Buf, "g_y", {"n1"}, "y"));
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
    constraints.clocks = {clock("clk_a", 10.0), clock("clk_b", 10.0)};
    database.constraints() = std::move(constraints);

    const db::Status saved = database.save(argv[2]);
    if (!saved.ok()) {
        std::cerr << "fixture save failed: " << saved.message() << std::endl;
        return 1;
    }

    std::vector<db::NetId> nets;
    if (frame_observation) {
        // `n_d` is reachable only at the scan cell's D input, `n_q` the cell's own
        // output, so the two outcomes are distinguishable.
        nets = {net_named(database, "n_d"), net_named(database, "n_q")};
    } else if (frame_seed) {
        // `n_t` needs the sampled value to be 1, which only a seeded PPI can
        // justify; a plain flop there cannot be set and leaves it untestable.
        nets = {net_named(database, "n_t")};
    } else if (comb_mask) {
        // `n_a0` is masked away, `n_c` is fed only by the primary inputs, `n_dead`
        // an element nothing reads, and `q_a0` a primary output whose own fault no
        // run can detect, so every outcome is distinguishable.
        nets = {net_named(database, "n_a0"), net_named(database, "n_c"),
                net_named(database, "n_dead"), net_named(database, "q_a0")};
    } else if (crossing_mask) {
        // `n_a0` is masked away, `n_d` is fed only by the primary inputs, and both
        // observation nets are untestable by the structural engine, so a synthetic
        // pattern can hold a known fault with an unknown observation.
        nets = {net_named(database, "n_a0"), net_named(database, "n_d"),
                net_named(database, "q_a0"), net_named(database, "q_d")};
    } else if (seeded_mask) {
        // `n_a0` is masked away; `n_t` needs the loaded clk_b PPI to be 1, so the
        // detection is only replayable if the record carries that PPI value.
        nets = {net_named(database, "n_a0"), net_named(database, "n_t")};
    } else if (scan_design) {
        nets = {net_named(database, "q_a0"), net_named(database, "n_a0"),
                net_named(database, "q_b")};
        if (mode == "masking") {
            // `n_a0` is the observation the mask removes from use, `n_b` another
            // domain's element that stays observable, `n_dead` an element nothing
            // reads, and `q_a0` a primary output whose own fault no run can detect,
            // so the masked list is distinguishable from every other outcome.
            nets = {net_named(database, "n_a0"), net_named(database, "n_b"),
                    net_named(database, "n_dead"), net_named(database, "q_a0")};
        }
    } else {
        nets = {net_named(database, "y"), net_named(database, "n1")};
    }
    for (const db::NetId net : nets) {
        if (net == db::kInvalidId) {
            std::cerr << "fixture is missing an expected net" << std::endl;
            return 1;
        }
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
