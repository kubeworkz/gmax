// WP-105 slice 2: the greedy merge pass with re-grade. Library only: pins the
// X-neutral compatibility matrix, a merge whose re-grade loses a covered fault
// being refused with both originals surviving, a merged pattern detecting exactly
// its covered faults, and the same input yielding the same decisions twice.

#include <chrono>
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

namespace atpg = gmax::atpg;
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
    out.frame.drive = item.drive;
    out.frame.ppi = item.ppi;
    return out;
}

pattern::MergeCandidate from_pattern(const pattern::Pattern& source) {
    pattern::MergeCandidate out;
    out.pattern = source;
    out.frame.drive = source.drive;
    out.frame.ppi = source.ppi;
    return out;
}

std::vector<pattern::MergeCandidate> from_patterns(const std::vector<pattern::Pattern>& patterns) {
    std::vector<pattern::MergeCandidate> out;
    out.reserve(patterns.size());
    for (const pattern::Pattern& source : patterns) {
        out.push_back(from_pattern(source));
    }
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
    seed_a.frame.ppi = {{"q", sim::Logic4::Zero}};
    pattern::MergeCandidate seed_b = one(sim::Logic4::X);
    seed_b.frame.ppi = {{"q", sim::Logic4::One}};
    expect(!pattern::compatible(seed_a, seed_b), "conflicting PPI values are incompatible");
    seed_b.frame.ppi[0].value = sim::Logic4::X;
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
    const std::vector<pattern::MergeCandidate> candidates = from_patterns(originals);
    const pattern::CompactResult result =
        pattern::compact_patterns(database.flat(), database.strings(), frame, candidates, faults);
    expect(result.merged == 0 && result.refused == 1,
           "a merge whose re-grade loses a covered fault is refused");
    expect(result.patterns == originals, "both originals survive a refused merge");
}

// A third database for slice 3: x = a, y1 = x; n2 = a AND b, y2 = n2;
// n3 = NOT(a) AND b, y3 = n3. A fault on x (id 0) needs a=1 and leaves b free;
// faults on n2 and y2 (ids 1 and 3) need a=1, b=1; a fault on n3 (id 2) needs
// a=0, so a pattern that fixes a=1 cannot absorb it.
db::DesignDb make_absorb_database() {
    db::Design source;
    source.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"a", "b"};
    top.outputs = {"y1", "y2", "y3"};
    top.gates = {
        gate(db::GateType::Buf, "g_x", {"a"}, "x"),
        gate(db::GateType::Buf, "g_y1", {"x"}, "y1"),
        gate(db::GateType::And2, "g_n2", {"a", "b"}, "n2"),
        gate(db::GateType::Buf, "g_y2", {"n2"}, "y2"),
        gate(db::GateType::Not, "g_ai", {"a"}, "ai"),
        gate(db::GateType::And2, "g_n3", {"ai", "b"}, "n3"),
        gate(db::GateType::Buf, "g_y3", {"n3"}, "y3"),
    };
    source.modules = {top};

    db::DesignDb database;
    database.design() = std::move(source);
    (void)database.flatten();
    return database;
}

std::vector<pattern::GradedFault> absorb_faults(const db::DesignDb& database) {
    return {
        {0, sim::Fault{net_named(database, "x"), sim::StuckValue::Zero}},
        {1, sim::Fault{net_named(database, "n2"), sim::StuckValue::Zero}},
        {2, sim::Fault{net_named(database, "n3"), sim::StuckValue::Zero}},
        {3, sim::Fault{net_named(database, "y2"), sim::StuckValue::Zero}},
    };
}

pattern::GradedFrame absorb_frame(const db::DesignDb& database) {
    pattern::GradedFrame frame;
    frame.observation_nets = {net_named(database, "y1"), net_named(database, "y2"),
                              net_named(database, "y3")};
    return frame;
}

pattern::MergeCandidate absorb_candidate(const db::DesignDb& database, const std::uint32_t id,
                                         const std::string_view fault_net, const sim::Logic4 a,
                                         const sim::Logic4 b,
                                         const std::vector<std::uint32_t>& covers) {
    pattern::MergeCandidate out;
    pattern::Pattern& item = out.pattern;
    item.id = id;
    item.fault = sim::Fault{net_named(database, fault_net), sim::StuckValue::Zero};
    item.fault_name = std::string(fault_net);
    item.covers = covers;
    item.drive = {{"a", a}, {"b", b}};
    item.observations = {{"y1", sim::Logic4::X, pattern::kNoMaskCycle},
                         {"y2", sim::Logic4::X, pattern::kNoMaskCycle},
                         {"y3", sim::Logic4::X, pattern::kNoMaskCycle}};
    out.frame.drive = item.drive;
    out.frame.ppi = item.ppi;
    return out;
}

void test_absorb() {
    const db::DesignDb database = make_absorb_database();
    const std::vector<pattern::GradedFault> faults = absorb_faults(database);
    const pattern::GradedFrame frame = absorb_frame(database);
    const pattern::MergeCandidate p0 =
        absorb_candidate(database, 0, "x", sim::Logic4::One, sim::Logic4::X, {0});

    // Objective 1 (n2 stuck-at-0) needs b=1, which p0 leaves free; the search
    // fills it and both faults stay detected.
    const pattern::AbsorbOutcome absorbed =
        pattern::absorb(database.flat(), database.strings(), frame, p0, faults[1], faults);
    expect(absorbed.absorbed, "an objective is absorbed under the candidate's fixed values");
    expect(absorbed.candidate.pattern.covers == std::vector<std::uint32_t>({0, 1}),
           "the absorbed fault joins covers in ascending order");
    expect(absorbed.candidate.pattern.drive.size() == 2 &&
               absorbed.candidate.pattern.drive[1].value == sim::Logic4::One,
           "the newly specified value is folded into the candidate");
    const std::vector<pattern::GradedFault> covered = {faults[0], faults[1]};
    const std::vector<std::uint32_t> detected = pattern::evaluate_pattern(
        database.flat(), database.strings(), frame, absorbed.candidate, covered);
    expect(detected == std::vector<std::uint32_t>({0, 1}),
           "both the original and the absorbed fault remain detected");

    // Objective 2 (n3 stuck-at-0) needs a=0, but p0 fixes a=1.
    const pattern::AbsorbOutcome refused =
        pattern::absorb(database.flat(), database.strings(), frame, p0, faults[2], faults);
    expect(!refused.absorbed, "a fault whose search needs a fixed position is not absorbed");
    expect(refused.candidate.pattern == p0.pattern,
           "a refused objective leaves the candidate unchanged");
}

void test_absorb_caps_and_determinism() {
    const db::DesignDb database = make_absorb_database();
    const std::vector<pattern::GradedFault> faults = absorb_faults(database);
    const pattern::GradedFrame frame = absorb_frame(database);
    const pattern::MergeCandidate p0 =
        absorb_candidate(database, 0, "x", sim::Logic4::One, sim::Logic4::X, {0});

    // Per-pattern objective cap: one try on p0 absorbs only the first uncovered
    // objective (n2, id 1) and stops before y2 (id 3).
    const std::vector<pattern::Pattern> single = {p0.pattern};
    const std::vector<pattern::MergeCandidate> single_candidates = {p0};
    const pattern::AbsorbResult capped =
        pattern::absorb_patterns(database.flat(), database.strings(), frame, single_candidates,
                                 faults, atpg::PodemBudget{}, 1);
    expect(capped.absorbed == 1, "the per-pattern objective cap stops the pass");
    expect(capped.patterns.size() == 1 &&
               capped.patterns[0].covers == std::vector<std::uint32_t>({0, 1}),
           "the capped pass absorbs only the first objective");

    // Wall-clock cap: a zero cap stops before the first attempt.
    const pattern::AbsorbResult timed =
        pattern::absorb_patterns(database.flat(), database.strings(), frame, single_candidates,
                                 faults, atpg::PodemBudget{}, 32, std::chrono::milliseconds{0});
    expect(timed.absorbed == 0, "the wall-clock cap stops the pass");
    expect(timed.patterns == single, "a stopped pass leaves the patterns unchanged");

    // p0 absorbs n2 (id 1) and y2 (id 3); n3 (id 2) needs a=0 and keeps its own
    // pattern; the redundant patterns for 1 and 3 are dropped.
    const std::vector<pattern::Pattern> input = {
        p0.pattern,
        absorb_candidate(database, 1, "n2", sim::Logic4::One, sim::Logic4::One, {1}).pattern,
        absorb_candidate(database, 2, "n3", sim::Logic4::Zero, sim::Logic4::One, {2}).pattern,
        absorb_candidate(database, 3, "y2", sim::Logic4::One, sim::Logic4::One, {3}).pattern,
    };
    const std::vector<pattern::MergeCandidate> input_candidates = from_patterns(input);
    const pattern::AbsorbResult first = pattern::absorb_patterns(
        database.flat(), database.strings(), frame, input_candidates, faults);
    const pattern::AbsorbResult second = pattern::absorb_patterns(
        database.flat(), database.strings(), frame, input_candidates, faults);
    expect(first.absorbed == 2, "two objectives are absorbed into the first pattern");
    expect(first.patterns.size() == 2, "redundant patterns are dropped");
    expect(first.patterns.size() == 2 &&
               first.patterns[0].covers == std::vector<std::uint32_t>({0, 1, 3}) &&
               first.patterns[1].covers == std::vector<std::uint32_t>({2}),
           "the surviving patterns keep the union of covers");
    expect(first.patterns == second.patterns && first.absorbed == second.absorbed,
           "the same input yields the same absorb decisions twice");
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
    const std::vector<pattern::MergeCandidate> candidates = from_patterns(input);
    const pattern::CompactResult first =
        pattern::compact_patterns(database.flat(), database.strings(), frame, candidates, faults);
    const pattern::CompactResult second =
        pattern::compact_patterns(database.flat(), database.strings(), frame, candidates, faults);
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
    test_absorb();
    test_absorb_caps_and_determinism();
    test_determinism();

    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "compact: all tests passed" << std::endl;
    return 0;
}
