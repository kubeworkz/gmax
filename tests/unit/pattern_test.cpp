// ADR-010/ADR-013: the smallest pattern IR slice -- cycle, group, drive, mask and
// observation -- as a masked run records it. Library only: the report text is what
// a replay reads, so its shape, its mask placement and its determinism are what
// this pins. It also pins the replay statuses beside needs-state: a detected
// pattern, an unknown signal, a pattern with nothing to compare, and a known drive
// that does not distinguish the fault.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

#include "core/db/db.h"
#include "core/db/flat.h"
#include "core/db/string_table.h"
#include "core/pattern/pattern.h"
#include "core/pattern/replay.h"
#include "core/report/report.h"

namespace db = gmax::db;
namespace pattern = gmax::pattern;
namespace report = gmax::report;
namespace sim = gmax::sim;

namespace {

int failures = 0;

void expect(const bool ok, const std::string_view what) {
    if (!ok) {
        std::cerr << "FAIL " << what << std::endl;
        ++failures;
    }
}

pattern::PatternSet make_set() {
    pattern::Pattern detected;
    detected.id = 1;
    detected.fault = sim::Fault{21, sim::StuckValue::Zero};
    detected.fault_name = "n_b";
    detected.covers = {1};
    detected.cycle = 1;
    detected.group = 0;
    detected.drive = {{"clk_a", sim::Logic4::X}, {"d", sim::Logic4::One}};
    detected.ppi = {{"q_b", sim::Logic4::One}};
    detected.observations = {{"q_a0", sim::Logic4::X, 0},
                             {"q_b", sim::Logic4::One, pattern::kNoMaskCycle}};

    pattern::PatternSet set;
    set.capture_hash = "5cbba349";
    set.masked_domains = {"clk_a"};
    set.patterns = {detected};
    return set;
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

db::NetId net_named(const db::DesignDb& database, const std::string_view name) {
    const db::FlatNetlist& flat = database.flat();
    for (db::NetId net = 0; net < flat.net_count(); ++net) {
        if (database.strings().at(flat.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

// One AND behind a buffer: a known drive detects a fault on the AND output, an
// unknown name cannot be resolved, and a drive that makes the fault's value
// indistinguishable is a real mismatch rather than a missing seed.
db::DesignDb make_database() {
    db::Design source;
    source.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"a", "b"};
    top.outputs = {"y"};
    top.gates = {
        gate(db::GateType::And2, "g1", {"a", "b"}, "n1"),
        gate(db::GateType::Buf, "g_y", {"n1"}, "y"),
    };
    source.modules = {top};

    db::DesignDb database;
    database.design() = std::move(source);
    (void)database.flatten();
    return database;
}

// A scan cell whose Q feeds an AND with a primary input. The Q is a seeded PPI:
// without the seed the observation stays unknown, with it the fault detects.
db::DesignDb make_seeded_database() {
    db::Design source;
    source.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"a", "b", "clk"};
    top.outputs = {"y"};
    top.gates = {
        gate(db::GateType::ScanCell, "ff_s", {"a", "clk"}, "n_s"),
        gate(db::GateType::And2, "g_t", {"n_s", "b"}, "n_t"),
        gate(db::GateType::Buf, "g_y", {"n_t"}, "y"),
    };
    source.modules = {top};

    db::DesignDb database;
    database.design() = std::move(source);
    (void)database.flatten();
    return database;
}

pattern::Pattern base_pattern(const db::DesignDb& database) {
    pattern::Pattern item;
    item.id = 0;
    item.fault = sim::Fault{net_named(database, "n1"), sim::StuckValue::Zero};
    item.fault_name = "n1";
    item.cycle = 0;
    item.group = 0;
    item.drive = {{"a", sim::Logic4::One}, {"b", sim::Logic4::One}};
    item.observations = {{"y", sim::Logic4::One, pattern::kNoMaskCycle}};
    return item;
}

void test_replay_detected() {
    const db::DesignDb database = make_database();
    const pattern::ReplayResult result =
        pattern::replay_pattern(database.flat(), database.strings(), base_pattern(database));
    expect(result.status == pattern::ReplayStatus::Detected, "a known drive replays its fault");
}

void test_replay_ppi_seed() {
    const db::DesignDb database = make_seeded_database();
    pattern::Pattern item;
    item.id = 0;
    item.fault = sim::Fault{net_named(database, "n_t"), sim::StuckValue::Zero};
    item.fault_name = "n_t";
    item.drive = {{"a", sim::Logic4::X}, {"b", sim::Logic4::One}, {"clk", sim::Logic4::X}};
    item.observations = {{"y", sim::Logic4::One, pattern::kNoMaskCycle}};

    const pattern::ReplayResult unseeded =
        pattern::replay_pattern(database.flat(), database.strings(), item);
    expect(unseeded.status == pattern::ReplayStatus::NeedsStateSeeding,
           "an unseeded PPI leaves the observation unknown");

    item.ppi = {{"n_s", sim::Logic4::One}};
    const pattern::ReplayResult seeded =
        pattern::replay_pattern(database.flat(), database.strings(), item);
    expect(seeded.status == pattern::ReplayStatus::Detected,
           "a recorded PPI seed makes the state-seeded pattern detect");

    pattern::Pattern bad = item;
    bad.ppi[0].name = "nope";
    const pattern::ReplayResult unknown =
        pattern::replay_pattern(database.flat(), database.strings(), bad);
    expect(unknown.status == pattern::ReplayStatus::Invalid,
           "a PPI seed naming an unknown net is invalid");

    bad = item;
    bad.ppi[0].value = sim::Logic4::Z;
    const pattern::ReplayResult high_z =
        pattern::replay_pattern(database.flat(), database.strings(), bad);
    expect(high_z.status == pattern::ReplayStatus::Invalid,
           "a PPI seed with the unsupported value Z is invalid");
}

void test_replay_rejects_unknown_signal() {
    const db::DesignDb database = make_database();

    pattern::Pattern missing_input = base_pattern(database);
    missing_input.drive[0].name = "nope";
    const pattern::ReplayResult drive =
        pattern::replay_pattern(database.flat(), database.strings(), missing_input);
    expect(drive.status == pattern::ReplayStatus::Invalid, "an unknown drive name is invalid");
    expect(drive.detail.find("nope") != std::string::npos, "the invalid drive names the signal");

    pattern::Pattern missing_observation = base_pattern(database);
    missing_observation.observations[0].name = "q_missing";
    const pattern::ReplayResult observation =
        pattern::replay_pattern(database.flat(), database.strings(), missing_observation);
    expect(observation.status == pattern::ReplayStatus::Invalid,
           "an unknown observation name is invalid");
    expect(observation.detail.find("q_missing") != std::string::npos,
           "the invalid observation names the signal");
}

void test_replay_rejects_no_comparison() {
    const db::DesignDb database = make_database();
    pattern::Pattern masked = base_pattern(database);
    masked.observations[0].masked_cycle = 0;
    const pattern::ReplayResult result =
        pattern::replay_pattern(database.flat(), database.strings(), masked);
    expect(result.status == pattern::ReplayStatus::Invalid,
           "a pattern with no unmasked observation is invalid");
    expect(result.detail.find("no unmasked observation") != std::string::npos,
           "the invalid pattern says it has nothing to compare");
}

void test_replay_undetected() {
    const db::DesignDb database = make_database();
    pattern::Pattern quiet = base_pattern(database);
    quiet.drive[1].value = sim::Logic4::Zero;
    const pattern::ReplayResult result =
        pattern::replay_pattern(database.flat(), database.strings(), quiet);
    expect(result.status == pattern::ReplayStatus::Undetected,
           "a known drive that does not distinguish the fault is undetected");
    expect(result.detail.find("does not distinguish") != std::string::npos,
           "the undetected result says the drive does not distinguish the fault");
}

}  // namespace

int main() {
    test_replay_detected();
    test_replay_ppi_seed();
    test_replay_rejects_unknown_signal();
    test_replay_rejects_no_comparison();
    test_replay_undetected();

    const pattern::PatternSet set = make_set();
    const std::string json = report::patterns_json(set);

    expect(json.find(R"J("schema":"gmax-patterns-2")J") != std::string::npos,
           "the pattern report names its schema");
    expect(json.find(R"J("covers":[1])J") != std::string::npos,
           "the pattern lists the collapsed-fault ids it proves");
    expect(json.find("\"masked_domains\":[\"clk_a\"]") != std::string::npos,
           "the masked domain is recorded with the procedure hash");
    expect(json.find(R"J("id":1,"fault":{"net":21,"name":"n_b","stuck":0})J") != std::string::npos,
           "the pattern is keyed by the collapsed-fault index it proves");
    expect(json.find(R"J("cycle":1,"group":0)J") != std::string::npos,
           "the pattern names the cycle and group it compares in");
    expect(json.find(R"J({"name":"clk_a","value":"x"})J") != std::string::npos,
           "an unassigned input is a don't-care, never a substituted 0 or 1");
    expect(json.find(R"J("ppi":[{"name":"q_b","value":"1"}])J") != std::string::npos,
           "the pattern records the PPI values the search seeded");
    expect(json.find(R"J({"name":"q_a0","expected":"x","masked":{"cycle":0}})J") !=
               std::string::npos,
           "a masked observation keeps the cycle that masked it");
    expect(json.find(R"J({"name":"q_b","expected":"1","masked":null})J") != std::string::npos,
           "an unmasked observation carries its expected value and no mask");
    expect(report::patterns_json(set) == json, "the report is deterministic");

    pattern::PatternSet empty;
    expect(report::patterns_json(empty).find(R"J("patterns":[])J") != std::string::npos,
           "a run with no pattern writes an empty list, not a missing field");

    pattern::PatternSet unmasked;
    unmasked.capture_hash = "00000000";
    pattern::Pattern plain = set.patterns[0];
    plain.observations[1].masked_cycle = pattern::kNoMaskCycle;
    unmasked.patterns = {plain};
    const std::string unmasked_json = report::patterns_json(unmasked);
    expect(unmasked_json.find(R"J("masked_domains":[])J") != std::string::npos,
           "an unmasked pattern lists no masked domain");
    expect(unmasked_json.find(R"J({"name":"q_b","expected":"1","masked":null})J") !=
               std::string::npos,
           "an unmasked pattern writes a null mask on every observation");

    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "pattern: all tests passed" << std::endl;
    return 0;
}
