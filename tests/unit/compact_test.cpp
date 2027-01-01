// WP-105 slice 2: the greedy merge pass with re-grade. Library only: pins the
// X-neutral compatibility matrix, a merge whose re-grade loses a covered fault
// being refused with both originals surviving, a merged pattern detecting exactly
// its covered faults, and the same input yielding the same decisions twice.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "core/db/db.h"
#include "core/db/flat.h"
#include "core/db/string_table.h"
#include "core/pattern/compact.h"
#include "core/pattern/pattern.h"
#include "core/sim/fault.h"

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

// Two independent cones with a conflict between them: y1 = a AND b, y2 = NOT(a)
// AND c. A fault in the first cone needs a=1, one in the second needs a=0.
db::DesignDb make_database() {
    db::Design source;
    source.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"a", "b", "c"};
    top.outputs = {"y1", "y2"};
    top.gates = {
        gate(db::GateType::And2, "g_n1", {"a", "b"}, "n1"),
        gate(db::GateType::Buf, "g_y1", {"n1"}, "y1"),
        gate(db::GateType::Not, "g_ai", {"a"}, "ai"),
        gate(db::GateType::And2, "g_n2", {"ai", "c"}, "n2"),
        gate(db::GateType::Buf, "g_y2", {"n2"}, "y2"),
    };
    source.modules = {top};

    db::DesignDb database;
    database.design() = std::move(source);
    (void)database.flatten();
    return database;
}

pattern::MergeCandidate candidate(const db::DesignDb& database, const std::uint32_t id,
                                  const std::string_view fault_name,
                                  const std::string_view fault_net, const sim::Logic4 a,
                                  const sim::Logic4 b, const sim::Logic4 c,
                                  const std::vector<std::uint32_t>& covers,
                                  const std::uint32_t cycle = 0, const std::uint32_t group = 0) {
    pattern::MergeCandidate out;
    pattern::Pattern& item = out.pattern;
    item.id = id;
    item.fault = sim::Fault{net_named(database, fault_net), sim::StuckValue::Zero};
    item.fault_name = std::string(fault_name);
    item.covers = covers;
    item.cycle = cycle;
    item.group = group;
    item.drive = {{"a", a}, {"b", b}, {"c", c}};
    item.observations = {{"y1", sim::Logic4::X, pattern::kNoMaskCycle},
                         {"y2", sim::Logic4::X, pattern::kNoMaskCycle}};
    return out;
}

std::vector<pattern::GradedFault> all_faults(const db::DesignDb& database) {
    return {
        {0, sim::Fault{net_named(database, "n1"), sim::StuckValue::Zero}},
        {1, sim::Fault{net_named(database, "y1"), sim::StuckValue::Zero}},
        {2, sim::Fault{net_named(database, "n2"), sim::StuckValue::Zero}},
        {3, sim::Fault{net_named(database, "y2"), sim::StuckValue::Zero}},
    };
}

void test_compatibility() {
    const db::DesignDb database = make_database();
    const auto one = [&](const sim::Logic4 a, const std::uint32_t cycle = 0,
                         const std::uint32_t group = 0) {
        return candidate(database, 0, "n1", "n1", a, sim::Logic4::X, sim::Logic4::X, {0}, cycle,
                         group);
    };
    expect(pattern::compatible(one(sim::Logic4::One), one(sim::Logic4::One)),
           "equal values are compatible");
    expect(!pattern::compatible(one(sim::Logic4::One), one(sim::Logic4::Zero)),
           "conflicting values are incompatible");
    expect(pattern::compatible(one(sim::Logic4::X), one(sim::Logic4::Zero)), "X agrees with 0");
    expect(pattern::compatible(one(sim::Logic4::X), one(sim::Logic4::One)), "X agrees with 1");
    expect(!pattern::compatible(one(sim::Logic4::One, 0), one(sim::Logic4::One, 1)),
           "a different cycle is incompatible");
    expect(!pattern::compatible(one(sim::Logic4::One, 0, 0), one(sim::Logic4::One, 0, 1)),
           "a different group is incompatible");

    pattern::MergeCandidate seed_a = one(sim::Logic4::X);
    seed_a.pattern.ppi = {{"q", sim::Logic4::Zero}};
    pattern::MergeCandidate seed_b = one(sim::Logic4::X);
    seed_b.pattern.ppi = {{"q", sim::Logic4::One}};
    expect(!pattern::compatible(seed_a, seed_b), "conflicting PPI values are incompatible");
    seed_b.pattern.ppi[0].value = sim::Logic4::X;
    expect(pattern::compatible(seed_a, seed_b), "X on a PPI agrees with a value");
}

void test_merge_and_regrade() {
    const db::DesignDb database = make_database();
    const std::vector<pattern::GradedFault> faults = all_faults(database);
    const auto first =
        candidate(database, 0, "n1", "n1", sim::Logic4::One, sim::Logic4::One, sim::Logic4::X, {0});
    const auto second =
        candidate(database, 1, "y1", "y1", sim::Logic4::One, sim::Logic4::One, sim::Logic4::X, {1});

    const pattern::MergeCandidate merged =
        pattern::merge(database.flat(), database.strings(), first, second);
    expect(merged.pattern.id == 0, "the representative is the lower fault id");
    expect(merged.pattern.covers == std::vector<std::uint32_t>({0, 1}),
           "the merged covers is the sorted union");
    expect(merged.pattern.observations.size() == 2 &&
               merged.pattern.observations[0].expected == sim::Logic4::One &&
               merged.pattern.observations[1].expected == sim::Logic4::Zero,
           "the merged observations are recomputed from the merged frame");

    pattern::GradedFrame frame;
    frame.observation_nets = {net_named(database, "y1"), net_named(database, "y2")};
    const std::vector<std::uint32_t> detected =
        pattern::evaluate_pattern(database.flat(), database.strings(), frame, merged, faults);
    expect(detected == std::vector<std::uint32_t>({0, 1}),
           "a merged pattern detects every covered fault and no fault outside it");
}

void test_refused_merge_keeps_originals() {
    const db::DesignDb database = make_database();
    const std::vector<pattern::GradedFault> faults = all_faults(database);
    pattern::GradedFrame frame;
    frame.observation_nets = {net_named(database, "y1"), net_named(database, "y2")};

    // The second candidate claims fault 2 but leaves every input X, so its own
    // vector never distinguishes that fault; merging it with the first keeps the
    // first vector and the re-grade refuses the union.
    const auto good =
        candidate(database, 0, "n1", "n1", sim::Logic4::One, sim::Logic4::One, sim::Logic4::X, {0});
    const auto stale =
        candidate(database, 2, "n2", "n2", sim::Logic4::X, sim::Logic4::X, sim::Logic4::X, {2});
    expect(pattern::compatible(good, stale), "the refusal fixture pair is compatible");
    const std::vector<pattern::Pattern> originals = {good.pattern, stale.pattern};
    const pattern::CompactResult result =
        pattern::compact_patterns(database.flat(), database.strings(), frame, originals, faults);
    expect(result.merged == 0 && result.refused == 1,
           "a merge whose re-grade loses a covered fault is refused");
    expect(result.patterns == originals, "both originals survive a refused merge");
}

void test_determinism() {
    const db::DesignDb database = make_database();
    const std::vector<pattern::GradedFault> faults = all_faults(database);
    pattern::GradedFrame frame;
    frame.observation_nets = {net_named(database, "y1"), net_named(database, "y2")};
    const std::vector<pattern::Pattern> input = {
        candidate(database, 0, "n1", "n1", sim::Logic4::One, sim::Logic4::One, sim::Logic4::X, {0})
            .pattern,
        candidate(database, 1, "y1", "y1", sim::Logic4::One, sim::Logic4::One, sim::Logic4::X, {1})
            .pattern,
        candidate(database, 2, "n2", "n2", sim::Logic4::Zero, sim::Logic4::X, sim::Logic4::One, {2})
            .pattern,
        candidate(database, 3, "y2", "y2", sim::Logic4::Zero, sim::Logic4::X, sim::Logic4::One, {3})
            .pattern,
    };
    const pattern::CompactResult first =
        pattern::compact_patterns(database.flat(), database.strings(), frame, input, faults);
    const pattern::CompactResult second =
        pattern::compact_patterns(database.flat(), database.strings(), frame, input, faults);
    expect(first.merged == 2 && first.refused == 0, "two compatible pairs merge");
    expect(first.patterns.size() == 2, "four patterns become two");
    expect(first.patterns.size() == 2 &&
               first.patterns[0].covers == std::vector<std::uint32_t>({0, 1}) &&
               first.patterns[1].covers == std::vector<std::uint32_t>({2, 3}),
           "each surviving pattern covers its pair");
    expect(first.patterns == second.patterns && first.merged == second.merged &&
               first.refused == second.refused,
           "the same input yields the same merge decisions twice");
}

}  // namespace

int main() {
    test_compatibility();
    test_merge_and_regrade();
    test_refused_merge_keeps_originals();
    test_determinism();

    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "compact: all tests passed" << std::endl;
    return 0;
}
