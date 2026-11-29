// WP-104 slice 2: the frame model, its PPI seeding and the observation lists
// derived from it. Library only: no grading result and no CLI surface is
// exercised here. Framework-free like the other unit tests.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/db.h"
#include "core/db/flat.h"
#include "core/db/ids.h"
#include "core/dft/capture.h"
#include "core/dft/scan_frame.h"
#include "core/dft/scan_map.h"

namespace db = gmax::db;
namespace dft = gmax::dft;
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

// Three scan cells on two clocks plus one ordinary flop, so a frame has both a
// mapped domain and an unmapped state element beside it, and a two-chain map can
// have a chain shorter than the longest.
db::DesignDb make_database() {
    db::Design source;
    source.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"d", "clk_a", "clk_b"};
    top.outputs = {"q_x", "q_a0", "q_a1", "q_b0"};
    top.gates = {
        gate(db::GateType::Dff, "ff_x", {"d", "clk_a"}, "n_x"),
        gate(db::GateType::Buf, "g_x", {"n_x"}, "q_x"),
        gate(db::GateType::ScanCell, "ff_a0", {"d", "clk_a"}, "n_a0"),
        gate(db::GateType::Buf, "g_a0", {"n_a0"}, "q_a0"),
        gate(db::GateType::ScanCell, "ff_a1", {"q_a0", "clk_a"}, "n_a1"),
        gate(db::GateType::Buf, "g_a1", {"n_a1"}, "q_a1"),
        gate(db::GateType::ScanCell, "ff_b0", {"n_x", "clk_b"}, "n_b0"),
        gate(db::GateType::Buf, "g_b0", {"n_b0"}, "q_b0"),
    };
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

// Two chains of different lengths, ordered so the view is chain 0 then chain 1:
// the longer chain's bit 0 sits nearest scan-out and the shorter chain has no
// bit 1, which is the padding position.
scan::ScanView two_chain_view(const db::DesignDb& database) {
    scan::ScanChain first;
    first.name = "first";
    first.cells = {gate_named(database, "n_a1"), gate_named(database, "n_a0")};
    scan::ScanChain second;
    second.name = "second";
    second.cells = {gate_named(database, "n_b0")};

    scan::ChainMap map;
    map.chains = {first, second};
    scan::ScanView view;
    (void)scan::build_scan_view(map, database.flat(), view);
    return view;
}

std::vector<scan::FrameClock> clocks_of(const db::DesignDb& database) {
    return {{"clk_a", net_named(database, "clk_a")}, {"clk_b", net_named(database, "clk_b")}};
}

dft::CaptureGroup group_of(std::vector<std::string> clocks, const double edge) {
    dft::CaptureGroup group;
    group.timing.clocks = std::move(clocks);
    group.timing.edge = edge;
    return group;
}

dft::CaptureCycle cycle_of(std::vector<dft::CaptureGroup> groups) {
    dft::CaptureCycle cycle;
    cycle.groups = std::move(groups);
    return cycle;
}

dft::CaptureProcedure simultaneous_procedure() {
    dft::CaptureProcedure procedure;
    procedure.kind = dft::CaptureKind::Simultaneous;
    procedure.derived = false;
    procedure.cycles = {cycle_of({group_of({"clk_a"}, 0.0)})};
    return procedure;
}

// The groups are stored with the later edge first, so only edge ordering can
// produce the sequence the tests expect.
dft::CaptureProcedure grouped_procedure() {
    dft::CaptureProcedure procedure;
    procedure.kind = dft::CaptureKind::Grouped;
    procedure.derived = false;
    procedure.cycles = {cycle_of({group_of({"clk_b"}, 5.0), group_of({"clk_a"}, 0.0)})};
    return procedure;
}

dft::CaptureProcedure sequential_procedure(const bool mask_a = false) {
    dft::CaptureProcedure procedure;
    procedure.kind = dft::CaptureKind::Sequential;
    procedure.derived = false;
    dft::CaptureCycle first = cycle_of({group_of({"clk_a"}, 0.0)});
    if (mask_a) {
        first.intermediate = {{"clk_a", dft::CaptureIntermediateState::Masked}};
    }
    procedure.cycles = {first, cycle_of({group_of({"clk_b"}, 0.0)})};
    return procedure;
}

bool find_ppi(const scan::ScanFrame& frame, const db::GateId cell, scan::PpiSeed& seed) {
    for (const scan::FramePpi& ppi : frame.ppis) {
        if (ppi.cell == cell) {
            seed = ppi.seed;
            return true;
        }
    }
    return false;
}

bool find_observation(const scan::ScanFrame& frame, const db::NetId net,
                      scan::FrameObservation& observation) {
    for (const scan::FrameObservation& candidate : frame.observations) {
        if (candidate.net == net) {
            observation = candidate;
            return true;
        }
    }
    return false;
}

std::vector<db::NetId> observation_nets(const scan::ScanFrame& frame) {
    std::vector<db::NetId> nets;
    for (const scan::FrameObservation& observation : frame.observations) {
        nets.push_back(observation.net);
    }
    return nets;
}

void test_single_capture_has_four_phases() {
    const db::DesignDb database = make_database();
    const std::vector<scan::FrameClock> clocks = clocks_of(database);
    const scan::ScanView view = two_chain_view(database);
    const std::vector<scan::ScanFrame> frames =
        scan::build_frames(simultaneous_procedure(), view, clocks);

    expect(frames.size() == 4, "a single-cycle procedure yields four frames");
    if (frames.size() != 4) {
        return;
    }
    expect(frames[0].phase == scan::FramePhase::Load, "the pattern loads first");
    expect(frames[1].phase == scan::FramePhase::Capture, "then captures");
    expect(frames[2].phase == scan::FramePhase::Unload, "then unloads");
    expect(frames[3].phase == scan::FramePhase::Compare, "then compares");
    expect(frames[2].cycle == 0 && frames[3].cycle == 0, "unload and compare serve cycle 0");

    expect(frames[0].ppis.size() == view.cells.size(), "the load frame seeds every mapped cell");
    expect(frames[0].group == scan::kNoGroup, "a load frame belongs to no group");
    expect(frames[0].observations.empty(), "a load frame compares nothing");
    for (const scan::FramePpi& ppi : frames[0].ppis) {
        expect(ppi.seed == scan::PpiSeed::Loaded, "the load frame loads every PPI");
    }
    expect(frames[1].pulses == std::vector<std::string>{"clk_a"}, "the capture pulses clk_a");
    for (const scan::FramePpi& ppi : frames[1].ppis) {
        expect(ppi.seed == scan::PpiSeed::Loaded, "a first capture reads the loaded state");
    }
    expect(frames[1].observations.size() == 2, "the capture observes the two clk_a cells");
}

void test_grouped_orders_capture_by_edge() {
    const db::DesignDb database = make_database();
    const std::vector<scan::FrameClock> clocks = clocks_of(database);
    const std::vector<scan::ScanFrame> frames =
        scan::build_frames(grouped_procedure(), two_chain_view(database), clocks);

    expect(frames.size() == 5, "two groups yield load, two captures, unload, compare");
    if (frames.size() != 5) {
        return;
    }
    expect(frames[1].phase == scan::FramePhase::Capture, "the first group captures first");
    expect(frames[1].pulses == std::vector<std::string>{"clk_a"},
           "the earlier edge's group is pulsed first");
    expect(frames[1].group == 1, "the group index is the profile's, so the second entry is first");
    expect(frames[2].pulses == std::vector<std::string>{"clk_b"}, "the later edge follows");
    expect(frames[2].group == 0, "the first entry carries the later edge");
    expect(frames[1].observations.size() == 2, "the clk_a group observes its two cells");
    expect(frames[2].observations.size() == 1, "the clk_b group observes its one cell");
}

void test_sequential_reuses_captured_state() {
    const db::DesignDb database = make_database();
    const std::vector<scan::FrameClock> clocks = clocks_of(database);
    const std::vector<scan::ScanFrame> frames =
        scan::build_frames(sequential_procedure(), two_chain_view(database), clocks);

    expect(frames.size() == 5, "two cycles yield load, two captures, unload, compare");
    if (frames.size() != 5) {
        return;
    }
    int loads = 0;
    for (const scan::ScanFrame& frame : frames) {
        if (frame.phase == scan::FramePhase::Load) {
            ++loads;
        }
    }
    expect(loads == 1, "a sequential procedure inserts no second load");
    expect(frames[2].cycle == 1, "the second capture serves cycle 1");

    const db::GateId a0 = gate_named(database, "n_a0");
    const db::GateId a1 = gate_named(database, "n_a1");
    const db::GateId b0 = gate_named(database, "n_b0");
    scan::PpiSeed seed = scan::PpiSeed::Loaded;
    expect(find_ppi(frames[2], a0, seed) && seed == scan::PpiSeed::Captured,
           "cycle 1 reuses cycle 0's captured clk_a state");
    expect(find_ppi(frames[2], a1, seed) && seed == scan::PpiSeed::Captured,
           "every cell of the captured domain is reused");
    expect(find_ppi(frames[2], b0, seed) && seed == scan::PpiSeed::Loaded,
           "a clock no earlier cycle pulsed still holds the loaded value");
    expect(frames[2].observations.size() == 1, "cycle 1 captures only its own clk_b cell");
}

void test_masked_domain_is_unknown_in_the_next_frame() {
    const db::DesignDb database = make_database();
    const std::vector<scan::FrameClock> clocks = clocks_of(database);
    const std::vector<scan::ScanFrame> frames =
        scan::build_frames(sequential_procedure(true), two_chain_view(database), clocks);

    expect(frames.size() == 5, "a masked procedure still yields the same frames");
    if (frames.size() != 5) {
        return;
    }
    const db::GateId a0 = gate_named(database, "n_a0");
    const db::GateId b0 = gate_named(database, "n_b0");
    scan::PpiSeed seed = scan::PpiSeed::Loaded;
    expect(find_ppi(frames[2], a0, seed) && seed == scan::PpiSeed::Unknown,
           "a masked domain's PPIs are X in the next frame");
    expect(find_ppi(frames[2], b0, seed) && seed == scan::PpiSeed::Loaded,
           "an unmasked domain keeps its loaded state");

    const db::NetId d_net = net_named(database, "d");
    scan::FrameObservation observation;
    expect(find_observation(frames[1], d_net, observation),
           "the masked domain's D observation survives in the capturing frame");
    expect(observation.mask_cycle == 0, "the observation records the masking cycle");
}

void test_observation_order_follows_netlist_order() {
    const db::DesignDb database = make_database();
    const std::vector<scan::FrameClock> clocks = clocks_of(database);
    const std::vector<scan::ScanFrame> frames =
        scan::build_frames(simultaneous_procedure(), two_chain_view(database), clocks);

    // q_a0 is both a primary output and a cell's D net, so the list must not
    // report it twice; the rest are ordered by net id, not by chain position.
    const std::vector<db::NetId> primary_outputs = {
        net_named(database, "q_x"), net_named(database, "q_a0"), net_named(database, "q_b0")};
    const scan::FrameObservables observables = scan::frame_observables(frames, primary_outputs);

    // Only the clk_a cells are captured by this procedure, so the clk_b cell's D
    // net is not an observation: the set follows the procedure, not the map.
    expect(observables.capture.size() == 4, "three outputs and one new D net are observed");
    bool ascending = true;
    for (std::size_t i = 1; i < observables.capture.size(); ++i) {
        ascending = ascending && observables.capture[i - 1].net < observables.capture[i].net;
    }
    expect(ascending, "the capture list is in netlist order and holds no duplicate");
    for (const db::NetId net : primary_outputs) {
        bool found = false;
        for (const scan::FrameObservation& observed : observables.capture) {
            found = found || observed.net == net;
        }
        expect(found, "every primary output is observed");
    }
    for (const scan::FrameObservation& observed : observables.capture) {
        if (observed.net == net_named(database, "q_a0")) {
            expect(observed.mask_cycle == scan::kNoCycle,
                   "a net that is also a primary output is observable");
            expect(observed.chain == 0, "the merged entry keeps the chain it leaves on");
        }
    }
}

// The decision slice 2 records: a masked PPO stays in the capture list and carries
// its mask, so the next slice's collapse can grade the D net and mask the compare
// instead of discovering after the fact that the net was dropped.
void test_capture_list_carries_the_mask() {
    const db::DesignDb database = make_database();
    const std::vector<scan::FrameClock> clocks = clocks_of(database);
    const std::vector<scan::ScanFrame> frames =
        scan::build_frames(sequential_procedure(true), two_chain_view(database), clocks);
    const std::vector<db::NetId> no_primary_outputs;
    const scan::FrameObservables observables = scan::frame_observables(frames, no_primary_outputs);

    expect(observables.capture.size() == 3, "every captured D net is an entry");
    const db::NetId masked_net = net_named(database, "d");
    const db::NetId same_domain_net = net_named(database, "q_a0");
    const db::NetId unmasked_net = net_named(database, "n_x");
    for (const scan::FrameObservation& observed : observables.capture) {
        if (observed.net == masked_net) {
            expect(observed.mask_cycle == 0, "the masked domain's PPO keeps its mask cycle");
            expect(observed.chain == 0, "the entry still names the chain the value leaves on");
        } else if (observed.net == same_domain_net) {
            expect(observed.mask_cycle == 0, "every cell of the masked domain is masked");
        } else {
            expect(observed.net == unmasked_net, "the third entry is the unmasked cell's D net");
            expect(observed.mask_cycle == scan::kNoCycle, "an unmasked PPO carries no mask");
        }
    }
    bool masked_position = false;
    for (const scan::FrameObservation& position : observables.unload) {
        if (position.net == net_named(database, "d")) {
            masked_position = position.mask_cycle == 0;
        }
    }
    expect(masked_position, "the chain position of the masked value compares as X");
}

void test_unload_lists_ppos_in_bit_order() {
    const db::DesignDb database = make_database();
    const std::vector<scan::FrameClock> clocks = clocks_of(database);
    const std::vector<scan::ScanFrame> frames =
        scan::build_frames(simultaneous_procedure(), two_chain_view(database), clocks);

    expect(frames.size() == 4, "the fixture has one capture");
    if (frames.size() != 4) {
        return;
    }
    const std::vector<db::NetId> nets = observation_nets(frames[2]);
    const std::vector<db::NetId> expected = {net_named(database, "q_a0"), net_named(database, "d"),
                                             net_named(database, "n_x"), db::kInvalidId};
    expect(nets == expected, "the unload shift follows chain and bit order with padding last");
    expect(frames[2].observations.size() == 4, "the short chain pads to the longest");
    expect(frames[2].observations[3].chain == 1 && frames[2].observations[3].bit == 1,
           "the padding bit keeps its shift position");

    const std::vector<db::NetId> primary_outputs = {net_named(database, "q_x")};
    const scan::FrameObservables observables = scan::frame_observables(frames, primary_outputs);
    expect(observables.unload == frames[2].observations,
           "the unload list is the shift the frame describes");
    expect(frames[3].observations.empty(), "the compare frame compares the unload values");
}

void test_frames_are_deterministic() {
    const db::DesignDb database = make_database();
    const std::vector<scan::FrameClock> clocks = clocks_of(database);
    const scan::ScanView view = two_chain_view(database);
    const std::vector<scan::ScanFrame> first =
        scan::build_frames(sequential_procedure(), view, clocks);
    const std::vector<scan::ScanFrame> second =
        scan::build_frames(sequential_procedure(), view, clocks);
    expect(first == second, "the same input always yields the same frames");
}

void test_empty_procedure_has_no_frame() {
    const db::DesignDb database = make_database();
    const std::vector<scan::FrameClock> clocks = clocks_of(database);
    dft::CaptureProcedure procedure;
    procedure.kind = dft::CaptureKind::None;
    const std::vector<scan::ScanFrame> frames =
        scan::build_frames(procedure, two_chain_view(database), clocks);
    expect(frames.empty(), "a procedure with no cycle describes no frame");
}

}  // namespace

int main() {
    test_single_capture_has_four_phases();
    test_grouped_orders_capture_by_edge();
    test_sequential_reuses_captured_state();
    test_masked_domain_is_unknown_in_the_next_frame();
    test_observation_order_follows_netlist_order();
    test_capture_list_carries_the_mask();
    test_unload_lists_ppos_in_bit_order();
    test_frames_are_deterministic();
    test_empty_procedure_has_no_frame();
    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "scan_frame: all tests passed" << std::endl;
    return 0;
}
