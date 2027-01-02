// WP-301/302: transition-delay fault list, launch/capture clocking and
// two-frame SAT detection on a small combinational fixture.

#include <cstdint>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/atpg/transition.h"
#include "core/db/db.h"
#include "core/sim/fault.h"
#include "core/sim/logic.h"

namespace db = gmax::db;
namespace atpg = gmax::atpg;
namespace sim = gmax::sim;

namespace {

int failures = 0;

void expect(const bool ok, const std::string_view what) {
    if (!ok) {
        std::cerr << "FAIL " << what << std::endl;
        ++failures;
    }
}

db::Gate gate(const db::GateType type, const std::string& name, std::vector<std::string> fanins,
              const std::string& out) {
    db::Gate result;
    result.type = type;
    result.name = name;
    result.fanins = std::move(fanins);
    result.out = out;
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

}  // namespace

int main() {
    db::Design design;
    design.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"a", "b"};
    top.outputs = {"y", "dead"};
    top.gates = {
        gate(db::GateType::And2, "g_n1", {"a", "b"}, "n1"),
        gate(db::GateType::Buf, "g_y", {"n1"}, "y"),
        gate(db::GateType::Tie0, "g_tie", {}, "t0"),
        gate(db::GateType::Buf, "g_dead", {"t0"}, "dead"),
    };
    design.modules = {top};

    db::DesignDb database;
    database.design() = std::move(design);
    const db::Status flattened = database.flatten();
    expect(flattened.ok(), "fixture flattens");
    if (!flattened.ok()) {
        return 1;
    }

    const db::NetId a = net_named(database, "a");
    const db::NetId n1 = net_named(database, "n1");
    const db::NetId y = net_named(database, "y");
    const db::NetId dead = net_named(database, "dead");
    expect(a != db::kInvalidId && n1 != db::kInvalidId && y != db::kInvalidId &&
               dead != db::kInvalidId,
           "fixture nets exist");

    const std::vector<atpg::TransitionFault> faults = atpg::transition_faults(database.flat());
    expect(faults.size() == 10, "five sites give ten transition faults");
    expect(faults.size() >= 2 && faults[0].net == a &&
               faults[0].kind == atpg::TransitionKind::SlowToRise && faults[1].net == a &&
               faults[1].kind == atpg::TransitionKind::SlowToFall,
           "slow-to-rise precedes slow-to-fall in net order");
    expect(atpg::transition_kind_name(atpg::TransitionKind::SlowToFall) == "slow-to-fall",
           "transition kind names");
    expect(atpg::transition_status_name(atpg::TransitionStatus::Detected) == "detected",
           "transition status names");

    const atpg::LaunchCapture loc =
        atpg::make_launch_capture(atpg::LaunchMode::Loc, "clk", "", 10.0);
    expect(loc.mode == atpg::LaunchMode::Loc && loc.launch_clock == "clk" &&
               loc.capture_clock == "clk" && loc.launch_edge == 0.0 && loc.capture_edge == 10.0,
           "LOC defaults capture to the launch clock one period later");
    const atpg::LaunchCapture los =
        atpg::make_launch_capture(atpg::LaunchMode::Los, "clk_launch", "", 8.0);
    expect(los.mode == atpg::LaunchMode::Los && los.launch_clock == "clk_launch" &&
               los.capture_clock == "clk_capture" && los.capture_edge == 8.0,
           "LOS gets a distinct capture clock name");
    expect(atpg::launch_mode_name(atpg::LaunchMode::Los) == "los", "launch mode names");

    const std::vector<db::NetId> observables = {y, dead};
    const atpg::TransitionResult rise = atpg::run_transition(
        database.flat(), {n1, atpg::TransitionKind::SlowToRise}, observables, loc);
    expect(rise.status == atpg::TransitionStatus::Detected, "n1 slow-to-rise is detected");
    expect(rise.launch_values.size() == database.flat().net_count() &&
               rise.capture_values.size() == database.flat().net_count(),
           "transition result has one value per net");
    if (rise.status == atpg::TransitionStatus::Detected) {
        expect(rise.launch_values[n1] == sim::Logic4::Zero &&
                   rise.capture_values[n1] == sim::Logic4::One,
               "slow-to-rise launches 0 and captures 1");
        expect(rise.launch_values[y] == sim::Logic4::Zero &&
                   rise.capture_values[y] == sim::Logic4::One,
               "transition propagates to the observable");
        expect(rise.launch_values[n1] != rise.capture_values[n1],
               "launch and capture vectors are different cycles");
    }

    const atpg::TransitionResult fall = atpg::run_transition(
        database.flat(), {n1, atpg::TransitionKind::SlowToFall}, observables, los);
    expect(fall.status == atpg::TransitionStatus::Detected, "n1 slow-to-fall is detected");
    if (fall.status == atpg::TransitionStatus::Detected) {
        expect(fall.launch_values[n1] == sim::Logic4::One &&
                   fall.capture_values[n1] == sim::Logic4::Zero,
               "slow-to-fall launches 1 and captures 0");
    }

    const atpg::TransitionResult tied = atpg::run_transition(
        database.flat(), {dead, atpg::TransitionKind::SlowToRise}, observables);
    expect(tied.status == atpg::TransitionStatus::Untestable,
           "slow-to-rise on a tied net is untestable");
    expect(tied.detail.find("untestable") != std::string::npos, "untestable detail is named");

    // A constraint that contradicts the required launch value must make the
    // transition untestable rather than silently ignore the constraint.
    const std::vector<db::CaseAssignment> forced_zero = {{a, false}};
    const atpg::TransitionResult blocked =
        atpg::run_transition(database.flat(), {n1, atpg::TransitionKind::SlowToRise}, observables,
                             loc, 1000000, 0, forced_zero);
    expect(blocked.status == atpg::TransitionStatus::Untestable,
           "a constrained launch input blocks the transition");

    if (failures == 0) {
        std::cout << "transition: all tests passed" << std::endl;
        return 0;
    }
    std::cerr << failures << " test(s) failed" << std::endl;
    return 1;
}
