// Independent fault simulation over recorded patterns: the report grades
// faults from the pattern vectors, not from the ATPG coverage annotations, and
// writes deterministic JSON and uncovered-fault text.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "core/db/db.h"
#include "core/db/flat.h"
#include "core/db/string_table.h"
#include "core/pattern/pattern.h"
#include "core/sim/fault.h"
#include "core/sim/fault_report.h"

namespace db = gmax::db;
namespace pattern = gmax::pattern;
namespace sim = gmax::sim;

namespace {

int failures = 0;

void expect(const bool ok, const std::string_view what) {
    if (!ok) {
        std::cerr << "FAIL " << what << std::endl;
        ++failures;
    }
}

db::Gate gate(const db::GateType type, std::string name, std::vector<std::string> fanins,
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

db::DesignDb make_database() {
    db::Design source;
    source.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"a", "b"};
    top.outputs = {"y", "z"};
    top.gates = {
        gate(db::GateType::And2, "g_and", {"a", "b"}, "n_and"),
        gate(db::GateType::Buf, "g_y", {"n_and"}, "y"),
        gate(db::GateType::Not, "g_not", {"a"}, "n_not"),
        gate(db::GateType::Buf, "g_z", {"n_not"}, "z"),
        gate(db::GateType::Buf, "g_dead", {"a"}, "n_dead"),
    };
    source.modules = {top};
    db::DesignDb database;
    database.design() = std::move(source);
    (void)database.flatten();
    return database;
}

pattern::Pattern make_pattern(const std::uint32_t id, const sim::Logic4 a, const sim::Logic4 b) {
    pattern::Pattern item;
    item.id = id;
    item.drive = {{"a", a}, {"b", b}};
    item.observations = {
        {"y", sim::Logic4::X, pattern::kNoMaskCycle},
        {"z", sim::Logic4::X, pattern::kNoMaskCycle},
    };
    return item;
}

void test_simulation() {
    const db::DesignDb database = make_database();
    const db::FlatNetlist& flat = database.flat();
    const db::NetId n_and = net_named(database, "n_and");
    const db::NetId n_not = net_named(database, "n_not");
    const db::NetId y = net_named(database, "y");
    const db::NetId z = net_named(database, "z");
    const db::NetId n_dead = net_named(database, "n_dead");
    const std::vector<db::NetId> observables = {y, z};

    // Fault 0: n_and SA0 is detected by a=1,b=1 on pattern 0.
    // Fault 1: n_not SA1 is detected by a=1 on pattern 0.
    // Fault 2: y SA1 is only detected when y would be 0 (a=0 or b=0) on pattern 2.
    // Fault 3: n_dead SA0 drives nothing observable, so it stays uncovered.
    std::vector<sim::Fault> faults = {
        {n_and, sim::StuckValue::Zero},
        {n_not, sim::StuckValue::One},
        {y, sim::StuckValue::One},
        {n_dead, sim::StuckValue::Zero},
    };
    pattern::PatternSet set;
    pattern::Pattern first = make_pattern(0, sim::Logic4::One, sim::Logic4::One);
    // Deliberately lie in the annotation: simulation must ignore `covers`.
    first.covers = {3};
    set.patterns.push_back(first);
    set.patterns.push_back(make_pattern(1, sim::Logic4::One, sim::Logic4::One));
    set.patterns.push_back(make_pattern(2, sim::Logic4::Zero, sim::Logic4::Zero));

    std::vector<std::string> reasons = {"untestable", "aborted", "masked", ""};
    const sim::FaultSimulationReport report =
        sim::simulate_patterns(flat, database.strings(), observables, set, faults, reasons);
    expect(report.pattern_count == 3, "pattern count");
    expect(report.total_faults == 4, "total fault count");
    expect(report.detected_faults == 3, "three faults detected by simulation");
    expect(report.undetected_faults == 1, "one uncovered fault");
    expect(report.faults[0].detected && report.faults[0].first_pattern == 0,
           "n_and SA0 detected on the first pattern");
    expect(report.faults[1].detected && report.faults[1].first_pattern == 0,
           "n_not SA1 detected on the first pattern");
    expect(report.faults[2].detected && report.faults[2].first_pattern == 2,
           "y SA1 detected only on the third pattern");
    expect(!report.faults[3].detected && report.faults[3].first_pattern == db::kInvalidId,
           "n_dead SA0 remains uncovered");
    expect(report.uncovered.size() == 1 && report.uncovered[0].index == 3 &&
               report.uncovered[0].name == "n_dead" && report.uncovered[0].stuck_one == false &&
               report.uncovered[0].reason == "not detected",
           "uncovered list names the undetected fault");

    const std::string json = sim::fault_simulation_json(report);
    expect(json.find("\"schema\":\"gmax-faultsim-1\"") != std::string::npos, "JSON schema");
    expect(json.find("\"detected_faults\":3") != std::string::npos, "JSON detected count");
    expect(json.find("\"uncovered\":[{\"index\":3") != std::string::npos, "JSON uncovered list");
    expect(sim::fault_simulation_json(report) == json, "JSON is deterministic");
    const std::string text = sim::uncovered_faults_text(report);
    expect(text.find(" n_dead sa0 not detected") != std::string::npos,
           "uncovered text names the fault");
}

void test_mask_and_reason() {
    const db::DesignDb database = make_database();
    const db::FlatNetlist& flat = database.flat();
    const db::NetId y = net_named(database, "y");
    const db::NetId z = net_named(database, "z");
    const db::NetId n_and = net_named(database, "n_and");
    const std::vector<db::NetId> observables = {y, z};

    std::vector<sim::Fault> faults = {
        {n_and, sim::StuckValue::Zero},
    };
    pattern::Pattern item = make_pattern(0, sim::Logic4::One, sim::Logic4::One);
    item.observations[0].masked_cycle = 0;
    pattern::PatternSet set;
    set.patterns = {item};
    std::vector<std::string> reasons = {"masked by domain"};
    const sim::FaultSimulationReport report =
        sim::simulate_patterns(flat, database.strings(), observables, set, faults, reasons);
    expect(report.detected_faults == 0, "masked observation hides the fault");
    expect(report.masked_faults == 1, "masked reason is counted");
    expect(report.uncovered.size() == 1 && report.uncovered[0].reason == "masked by domain",
           "masked reason is kept");
}

void test_transition_simulation() {
    const db::DesignDb database = make_database();
    const db::FlatNetlist& flat = database.flat();
    const db::NetId y = net_named(database, "y");
    const db::NetId z = net_named(database, "z");
    const std::vector<db::NetId> observables = {y, z};
    const std::vector<sim::TransitionFaultSpec> faults = {
        {y, false},  // slow-to-rise
        {y, true},   // slow-to-fall
    };

    pattern::PatternIr ir;
    ir.signals = {
        {"a", pattern::SignalDirection::Input, "a"},
        {"b", pattern::SignalDirection::Input, "b"},
        {"y", pattern::SignalDirection::Output, "y"},
        {"z", pattern::SignalDirection::Output, "z"},
    };
    const auto make_cycle = [](const std::string& timing, const sim::Logic4 a,
                               const sim::Logic4 b) {
        pattern::Cycle cycle;
        cycle.timing_set = timing;
        cycle.drive = {a, b, sim::Logic4::X, sim::Logic4::X};
        cycle.expected = {sim::Logic4::X, sim::Logic4::X, sim::Logic4::X, sim::Logic4::X};
        cycle.compare = {0, 0, 1, 1};
        cycle.mask = {0, 0, 0, 0};
        cycle.high_z = {0, 0, 0, 0};
        return cycle;
    };

    // A bad pattern annotated as detecting the slow-to-rise fault, but its
    // capture cycle keeps y at 0, so no 0->1 transition happens.
    pattern::IrPattern bad;
    bad.id = 0;
    bad.detects = {{"y", 0}};
    bad.coverage = 1;
    bad.cycles = {make_cycle("wft_launch", sim::Logic4::Zero, sim::Logic4::One),
                  make_cycle("wft_capture", sim::Logic4::Zero, sim::Logic4::Zero)};
    ir.patterns = {bad};

    const sim::FaultSimulationReport bad_report =
        sim::simulate_transition_patterns(flat, database.strings(), observables, ir, faults);
    expect(bad_report.fault_model == "transition", "transition model name");
    expect(bad_report.detected_faults == 0,
           "bad pattern is not counted as detected despite its annotation");
    expect(!bad_report.faults[0].detected && bad_report.faults[0].first_pattern == db::kInvalidId,
           "slow-to-rise fault stays undetected");
    expect(bad_report.uncovered.size() == 2, "both transition faults are uncovered");
    expect(bad_report.uncovered[0].kind == "slow-to-rise" &&
               bad_report.uncovered[1].kind == "slow-to-fall",
           "uncovered faults keep distinct transition kinds");
    const std::string uncovered = sim::uncovered_faults_text(bad_report);
    expect(uncovered.find(" y slow-to-rise not detected") != std::string::npos,
           "uncovered text names slow-to-rise");
    expect(uncovered.find(" y slow-to-fall not detected") != std::string::npos,
           "uncovered text names slow-to-fall");

    // A real pattern launches 0 on y, captures 1 on y, and detects only the
    // slow-to-rise fault.
    pattern::IrPattern good;
    good.id = 1;
    good.cycles = {make_cycle("wft_launch", sim::Logic4::Zero, sim::Logic4::One),
                   make_cycle("wft_capture", sim::Logic4::One, sim::Logic4::One)};
    ir.patterns.push_back(good);
    const sim::FaultSimulationReport good_report =
        sim::simulate_transition_patterns(flat, database.strings(), observables, ir, faults);
    expect(good_report.detected_faults == 1, "good transition pattern detects one fault");
    expect(good_report.faults[0].detected && good_report.faults[0].first_pattern == 1,
           "slow-to-rise fault is detected by the good pattern only");
    expect(!good_report.faults[1].detected, "slow-to-fall fault stays uncovered");
}

}  // namespace

int main() {
    test_simulation();
    test_mask_and_reason();
    test_transition_simulation();
    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "fault_report: all tests passed" << std::endl;
    return 0;
}
