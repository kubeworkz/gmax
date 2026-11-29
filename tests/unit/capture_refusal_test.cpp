// ADR-013 section 4: the refusal findings, their contract codes, their order and
// the block they render. Library only; the run wiring, exit status and the
// absence of artifacts are asserted by the process tests.

#include <cstdint>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/constraints.h"
#include "core/dft/capture.h"
#include "core/dft/capture_crossing.h"
#include "core/dft/capture_profile.h"
#include "core/dft/capture_refusal.h"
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

db::ConstraintClock make_clock(const std::string& name, const double period) {
    db::ConstraintClock clock;
    clock.name = name;
    clock.period = period;
    clock.source = name;
    return clock;
}

// clk_a and clk_b sit in one asynchronous row, one group each, so the SDC keeps
// them apart. clk_a has a waveform and clk_b has none.
db::Constraints make_constraints() {
    db::Constraints constraints;
    constraints.present = true;
    constraints.complete = true;

    db::ConstraintClock fast = make_clock("clk_a", 10.0);
    fast.has_waveform = true;
    fast.rise = 0.0;
    fast.fall = 5.0;
    constraints.clocks = {fast, make_clock("clk_b", 20.0)};

    db::ConstraintClockGroup row;
    row.kind = db::ClockGroupKind::Asynchronous;
    row.name = "async";
    row.groups = {{"clk_a"}, {"clk_b"}};
    constraints.clock_groups = {row};
    return constraints;
}

// The per-clock view conditions 2 and 5 read. These fixtures clock edge-triggered
// elements only, so `captured` equals `gates`; the `scan_*` counts say how many of
// them the netlist marks as scan cells.
std::vector<db::ClockGateCount> gates(const std::size_t a, const std::size_t b,
                                      const std::size_t scan_a = 0, const std::size_t scan_b = 0) {
    return {{"clk_a", a, a, scan_a}, {"clk_b", b, b, scan_b}};
}

dft::CaptureGroup make_group(const db::Constraints& constraints,
                             const std::vector<std::string>& clocks, const double edge) {
    dft::CaptureGroup group;
    group.timing = dft::capture_timing_set(constraints, clocks, edge);
    return group;
}

dft::CaptureCycle cycle_of(std::vector<dft::CaptureGroup> groups) {
    dft::CaptureCycle cycle;
    cycle.groups = std::move(groups);
    return cycle;
}

dft::CaptureProcedure make_procedure(const dft::CaptureKind kind,
                                     std::vector<dft::CaptureCycle> cycles) {
    dft::CaptureProcedure procedure;
    procedure.kind = kind;
    procedure.derived = false;
    procedure.cycles = std::move(cycles);
    return procedure;
}

bool has_code(const std::vector<dft::CaptureRefusal>& refusals,
              const dft::CaptureRefusalCode code) {
    for (const dft::CaptureRefusal& refusal : refusals) {
        if (refusal.code == code) {
            return true;
        }
    }
    return false;
}

std::string detail_of(const std::vector<dft::CaptureRefusal>& refusals,
                      const dft::CaptureRefusalCode code) {
    for (const dft::CaptureRefusal& refusal : refusals) {
        if (refusal.code == code) {
            return refusal.detail;
        }
    }
    return std::string();
}

std::string fact_of(const std::vector<dft::CaptureRefusal>& refusals,
                    const dft::CaptureRefusalCode code) {
    for (const dft::CaptureRefusal& refusal : refusals) {
        if (refusal.code == code) {
            return refusal.fact;
        }
    }
    return std::string();
}

bool contains(const std::string& text, const std::string_view needle) {
    return text.find(needle) != std::string::npos;
}

void test_code_names() {
    using dft::CaptureRefusalCode;
    expect(dft::capture_refusal_code_name(CaptureRefusalCode::SimultaneousAcrossGroups) ==
               "simultaneous-across-groups",
           "condition 1 keeps its kebab code");
    expect(dft::capture_refusal_code_name(CaptureRefusalCode::IntermediateState) ==
               "intermediate-state",
           "condition 2 keeps its kebab code");
    expect(dft::capture_refusal_code_name(CaptureRefusalCode::GroupTimingDisagrees) ==
               "group-timing-disagrees",
           "condition 3 keeps its kebab code");
    expect(dft::capture_refusal_code_name(CaptureRefusalCode::ClockRepeated) == "clock-repeated",
           "condition 4 keeps its kebab code");
    expect(dft::capture_refusal_code_name(CaptureRefusalCode::NoCaptureClock) == "no-capture-clock",
           "condition 5 keeps its kebab code");
    expect(dft::capture_refusal_code_name(CaptureRefusalCode::CrossingWithoutLockup) ==
               "crossing-without-lockup",
           "condition 6 keeps its kebab code");
}

void test_clean_procedure() {
    const db::Constraints constraints = make_constraints();
    const dft::CaptureProcedure procedure = dft::resolve_capture_procedure(constraints);
    // The derived procedure captures clk_a before clk_b, so section 2 asks whether
    // clk_a is fully scanned; answering yes is part of what makes this procedure run.
    expect(dft::find_capture_refusals(procedure, constraints, gates(2, 1, 2, 0)).empty(),
           "a procedure the design supports is not refused");
    // A clock that clocks nothing is dropped before the pass runs, so the procedure
    // it sees has one cycle and no intermediate state to ask about.
    std::vector<std::string> dropped;
    const dft::CaptureProcedure single =
        dft::exclude_idle_clocks(procedure, constraints, gates(1, 0), dropped);
    expect(dropped == (std::vector<std::string>{"clk_b"}), "the idle clock is dropped");
    expect(dft::find_capture_refusals(single, constraints, gates(1, 0)).empty(),
           "one dropped clock is not a refusal");
}

void test_simultaneous_across_groups() {
    const db::Constraints constraints = make_constraints();
    // One group holding both clocks while the SDC keeps them apart.
    const dft::CaptureProcedure procedure =
        make_procedure(dft::CaptureKind::Simultaneous,
                       {cycle_of({make_group(constraints, {"clk_a", "clk_b"}, 0.0)})});

    const std::vector<dft::CaptureRefusal> refusals =
        dft::find_capture_refusals(procedure, constraints, gates(1, 1));
    expect(has_code(refusals, dft::CaptureRefusalCode::SimultaneousAcrossGroups),
           "clocks the SDC keeps apart are refused when pulsed together");
    const std::string detail =
        detail_of(refusals, dft::CaptureRefusalCode::SimultaneousAcrossGroups);
    expect(contains(detail, "cycle 0"), "the finding names the cycle");
    expect(contains(detail, "'clk_a' (group 'async' [clk_a])"),
           "the finding names the first clock's group");
    expect(contains(detail, "'clk_b' (group 'async' [clk_b])"),
           "the finding names the second clock's group");
    expect(contains(detail, "keeps apart"), "the finding says why");

    // The same clocks in one declared group are one domain, so no refusal.
    db::Constraints grouped = constraints;
    grouped.clock_groups[0].groups = {{"clk_a", "clk_b"}};
    // These two clocks still disagree on timing, which condition 3 reports; the
    // point here is only that grouping removes condition 1.
    expect(!has_code(dft::find_capture_refusals(procedure, grouped, gates(1, 1)),
                     dft::CaptureRefusalCode::SimultaneousAcrossGroups),
           "clocks the SDC groups together are not simultaneous-across-groups");

    // A clock with no declared group is its own group, so it is apart from every
    // other clock even when neither is grouped.
    db::Constraints ungrouped = constraints;
    ungrouped.clock_groups.clear();
    expect(has_code(dft::find_capture_refusals(procedure, ungrouped, gates(1, 1)),
                    dft::CaptureRefusalCode::SimultaneousAcrossGroups),
           "two ungrouped clocks are never one simultaneous domain");
    const std::string ungrouped_detail =
        detail_of(dft::find_capture_refusals(procedure, ungrouped, gates(1, 1)),
                  dft::CaptureRefusalCode::SimultaneousAcrossGroups);
    expect(contains(ungrouped_detail, "(no declared group)"),
           "an ungrouped clock is reported as having no group");
}

void test_shared_edge() {
    const db::Constraints constraints = make_constraints();
    // Two groups at one edge time is simultaneous capture by timing.
    const dft::CaptureProcedure procedure = make_procedure(
        dft::CaptureKind::Grouped, {cycle_of({make_group(constraints, {"clk_a"}, 0.0),
                                              make_group(constraints, {"clk_b"}, 0.0)})});
    const std::vector<dft::CaptureRefusal> refusals =
        dft::find_capture_refusals(procedure, constraints, gates(1, 1));
    const std::string detail =
        detail_of(refusals, dft::CaptureRefusalCode::SimultaneousAcrossGroups);
    expect(contains(detail, "one edge time"), "two groups at one edge are refused");
    expect(contains(detail, "'clk_a'") && contains(detail, "'clk_b'"),
           "the finding names both clocks");

    // The ordinary grouped layout is one slowest period apart, so it runs.
    const dft::CaptureProcedure ok = make_procedure(
        dft::CaptureKind::Grouped, {cycle_of({make_group(constraints, {"clk_a"}, 0.0),
                                              make_group(constraints, {"clk_b"}, 20.0)})});
    expect(dft::find_capture_refusals(ok, constraints, gates(1, 1)).empty(),
           "groups at different edges are not a refusal");
}

// ADR-013 section 2: a domain captured before the last cycle holds a value later
// cycles read, so a partial scan is refused with the counts that say how partial. A
// cycle that states nothing keeps the `scanned` default, a masked domain is not asked,
// and the final cycle owns no intermediate value at all.
void test_intermediate_state() {
    using dft::CaptureRefusalCode;
    const db::Constraints constraints = make_constraints();
    const dft::CaptureProcedure sequence = make_procedure(
        dft::CaptureKind::Sequential, {cycle_of({make_group(constraints, {"clk_a"}, 0.0)}),
                                       cycle_of({make_group(constraints, {"clk_b"}, 0.0)})});

    // A latch on clk_a keeps `gates` above `captured`; the finding counts only what a
    // capture cycle can pulse, which is the eight edge elements.
    const std::vector<db::ClockGateCount> partial = {
        {"clk_a", 9, 8, 3},
        {"clk_b", 1, 1, 0},
    };
    const std::vector<dft::CaptureRefusal> refusals =
        dft::find_capture_refusals(sequence, constraints, partial);
    expect(has_code(refusals, CaptureRefusalCode::IntermediateState),
           "a partially scanned domain is refused");
    expect(detail_of(refusals, CaptureRefusalCode::IntermediateState) ==
               "domain 'clk_a' in cycle 0 is neither fully scanned nor masked",
           "the finding names the cycle and the clock");
    expect(fact_of(refusals, CaptureRefusalCode::IntermediateState) ==
               "3 of 8 flops on 'clk_a' are scan cells",
           "the fact states how far the domain is from scanned");

    const std::vector<db::ClockGateCount> scanned = {
        {"clk_a", 8, 8, 8},
        {"clk_b", 1, 1, 0},
    };
    expect(!has_code(dft::find_capture_refusals(sequence, constraints, scanned),
                     CaptureRefusalCode::IntermediateState),
           "a fully scanned domain needs no mask");

    // The final cycle owns no intermediate value, so its domain is never asked.
    const std::vector<db::ClockGateCount> late = {
        {"clk_a", 8, 8, 8},
        {"clk_b", 4, 4, 0},
    };
    expect(!has_code(dft::find_capture_refusals(sequence, constraints, late),
                     CaptureRefusalCode::IntermediateState),
           "the final cycle is not asked about");

    dft::CaptureProcedure masked = sequence;
    masked.cycles[0].intermediate = {{"clk_a", dft::CaptureIntermediateState::Masked}};
    expect(!has_code(dft::find_capture_refusals(masked, constraints, partial),
                     CaptureRefusalCode::IntermediateState),
           "a masked domain is not refused");

    expect(!has_code(dft::find_capture_refusals(sequence, constraints, {}),
                     CaptureRefusalCode::IntermediateState),
           "without a design view condition 2 says nothing");
}

void test_group_timing() {
    const db::Constraints constraints = make_constraints();
    const dft::CaptureProcedure periods =
        make_procedure(dft::CaptureKind::Simultaneous,
                       {cycle_of({make_group(constraints, {"clk_a", "clk_b"}, 0.0)})});
    const std::string period_detail =
        detail_of(dft::find_capture_refusals(periods, constraints, gates(1, 1)),
                  dft::CaptureRefusalCode::GroupTimingDisagrees);
    expect(contains(period_detail, "mixes periods 10 ns (clk_a) and 20 ns (clk_b)"),
           "the finding names both periods and both clocks");
    expect(contains(period_detail, "group [clk_a, clk_b]"),
           "an unnamed group is identified by its clock list");

    // Same period, different waveform: still a disagreement (section 3).
    db::Constraints waveforms = make_constraints();
    db::ConstraintClock slow = make_clock("clk_b", 10.0);
    waveforms.clocks = {waveforms.clocks[0], slow};
    db::ConstraintClock risen = make_clock("clk_c", 10.0);
    risen.has_waveform = true;
    risen.rise = 0.0;
    risen.fall = 10.0;
    waveforms.clocks.push_back(risen);
    const dft::CaptureProcedure mixed =
        make_procedure(dft::CaptureKind::Simultaneous,
                       {cycle_of({make_group(waveforms, {"clk_b", "clk_c"}, 0.0)})});
    const std::string waveform_detail =
        detail_of(dft::find_capture_refusals(mixed, waveforms, gates(1, 1)),
                  dft::CaptureRefusalCode::GroupTimingDisagrees);
    expect(contains(waveform_detail, "mixes waveforms"), "a waveform disagreement is named as one");
    expect(contains(waveform_detail, "clk_c rise 0 ns fall 10 ns"),
           "the finding gives the waveform it saw");
    expect(contains(waveform_detail, "clk_b has no waveform"),
           "the finding says which clock has no waveform");
}

void test_clock_repeated() {
    const db::Constraints constraints = make_constraints();
    const dft::CaptureProcedure across = make_procedure(
        dft::CaptureKind::Sequential, {cycle_of({make_group(constraints, {"clk_a"}, 0.0)}),
                                       cycle_of({make_group(constraints, {"clk_b"}, 0.0)}),
                                       cycle_of({make_group(constraints, {"clk_a"}, 0.0)})});
    const std::string detail =
        detail_of(dft::find_capture_refusals(across, constraints, gates(1, 1)),
                  dft::CaptureRefusalCode::ClockRepeated);
    expect(detail == "'clk_a' appears in cycle 0 and cycle 2",
           "a clock in two cycles names both cycles");

    const dft::CaptureProcedure twice = make_procedure(
        dft::CaptureKind::Sequential, {cycle_of({make_group(constraints, {"clk_a", "clk_a"}, 0.0)}),
                                       cycle_of({make_group(constraints, {"clk_b"}, 0.0)})});
    const std::string twice_detail =
        detail_of(dft::find_capture_refusals(twice, constraints, gates(1, 1)),
                  dft::CaptureRefusalCode::ClockRepeated);
    expect(twice_detail == "'clk_a' appears twice in cycle 0",
           "a clock twice in one cycle says so");

    // One finding per repeated clock, not one per extra occurrence.
    const dft::CaptureProcedure thrice = make_procedure(
        dft::CaptureKind::Sequential, {cycle_of({make_group(constraints, {"clk_a"}, 0.0)}),
                                       cycle_of({make_group(constraints, {"clk_a"}, 0.0)}),
                                       cycle_of({make_group(constraints, {"clk_a"}, 0.0)})});
    const std::vector<dft::CaptureRefusal> thrice_refusals =
        dft::find_capture_refusals(thrice, constraints, gates(1, 1));
    std::size_t count = 0;
    for (const dft::CaptureRefusal& refusal : thrice_refusals) {
        count += refusal.code == dft::CaptureRefusalCode::ClockRepeated ? 1 : 0;
    }
    expect(count == 1, "one finding per repeated clock");
}

void test_no_capture_clock() {
    const db::Constraints constraints = make_constraints();
    const dft::CaptureProcedure derived = dft::resolve_capture_procedure(constraints);
    std::vector<std::string> dropped;

    // The exclusion runs before the refusal, so the procedure the pass sees is the
    // one the run would apply.
    const dft::CaptureProcedure emptied =
        dft::exclude_idle_clocks(derived, constraints, gates(0, 0), dropped);
    const std::vector<dft::CaptureRefusal> refusals =
        dft::find_capture_refusals(emptied, constraints, gates(0, 0));
    expect(refusals.size() == 2, "every dropped clock gets its own finding");
    expect(refusals.size() == 2 && refusals[0].code == dft::CaptureRefusalCode::NoCaptureClock,
           "the findings carry condition 5");
    expect(refusals.size() == 2 &&
               refusals[0].detail == "'clk_a' clocks no state-holding gate and was dropped",
           "the first finding is the first clock in name order");
    expect(refusals.size() == 2 &&
               refusals[1].detail == "'clk_b' clocks no state-holding gate and was dropped",
           "the second finding is the second clock in name order");

    const dft::CaptureProcedure partial =
        dft::exclude_idle_clocks(derived, constraints, gates(0, 3), dropped);
    expect(!partial.cycles.empty(), "the clock that does clock state survives the drop");
    expect(dft::find_capture_refusals(partial, constraints, gates(0, 3)).empty(),
           "one clock that does clock state is enough to run");

    expect(dft::find_capture_refusals(derived, constraints, {}).empty(),
           "without a design view condition 5 says nothing");
}

// A profile file can declare one group holding clocks the SDC keeps apart -- see the
// mixed-group note in capture_profile.h -- so the verdict belongs to condition 1 and
// must not depend on whether section 3 happens to drop a neighbouring clock. Condition
// 1 asks every group of every shape, because a group is one capture edge whether its
// cycle has a second group or not; the drop below only changes the shape, and the
// finding is identical before and after it.
void test_group_spanning_declared_groups() {
    // One period and no waveform, so condition 3 has nothing to disagree about and
    // the only thing separating clk_a from clk_b is the declared group.
    db::ConstraintClockGroup fast;
    fast.kind = db::ClockGroupKind::Asynchronous;
    fast.name = "fast";
    fast.groups = {{"clk_a"}};
    db::ConstraintClockGroup slow;
    slow.kind = db::ClockGroupKind::Asynchronous;
    slow.name = "slow";
    slow.groups = {{"clk_b"}};
    db::ConstraintClockGroup third;
    third.kind = db::ClockGroupKind::Asynchronous;
    third.name = "third";
    third.groups = {{"clk_c"}};

    db::Constraints split;
    split.present = true;
    split.complete = true;
    split.clocks = {make_clock("clk_a", 10.0), make_clock("clk_b", 10.0),
                    make_clock("clk_c", 20.0)};
    split.clock_groups = {fast, slow, third};

    const dft::CaptureProfileResult profile =
        dft::read_capture_profile(R"({"capture": {"kind": "grouped", "cycles": [{"groups": [)"
                                  R"({"name": "mixed", "clocks": ["clk_a", "clk_b"], "edge": 0},)"
                                  R"({"clocks": ["clk_c"], "edge": 20}]}]}})",
                                  split, "capture.json");
    expect(profile.ok && profile.declared,
           "a profile can declare a group spanning declared groups");
    expect(profile.procedure.kind == dft::CaptureKind::Grouped, "the declared shape is grouped");

    const std::string detail =
        "cycle 0 pulses 'clk_a' (group 'fast' [clk_a]) and 'clk_b' (group 'slow' "
        "[clk_b]), which set_clock_groups keeps apart";
    const std::vector<dft::CaptureRefusal> declared = dft::find_capture_refusals(
        profile.procedure, split, {{"clk_a", 1}, {"clk_b", 1}, {"clk_c", 1}});
    expect(declared.size() == 1, "the grouped procedure refuses before any drop");
    expect(declared.size() == 1 &&
               declared[0].code == dft::CaptureRefusalCode::SimultaneousAcrossGroups,
           "condition 1 is what refuses the group");
    expect(declared.size() == 1 && declared[0].detail == detail,
           "the finding names the two declared groups of the mixed group");

    std::vector<std::string> dropped;
    const dft::CaptureProcedure simultaneous = dft::exclude_idle_clocks(
        profile.procedure, split, {{"clk_a", 1}, {"clk_b", 1}, {"clk_c", 0}}, dropped);
    expect(dropped == (std::vector<std::string>{"clk_c"}), "only the idle clock is dropped");
    expect(simultaneous.kind == dft::CaptureKind::Simultaneous,
           "the drop still re-derives the shape");
    expect(dft::find_capture_refusals(simultaneous, split,
                                      {{"clk_a", 1}, {"clk_b", 1}, {"clk_c", 0}}) == declared,
           "the drop does not change the verdict or duplicate the finding");
}

void test_order() {
    const db::Constraints constraints = make_constraints();
    // One cycle whose group mixes periods, and a later cycle repeating a clock:
    // condition 3 has to come before condition 4 regardless of which the
    // evaluator happens to find first. That group also holds the two clocks the
    // SDC keeps apart, so condition 1 fires ahead of both: the test pins the
    // order, so it counts three findings and names each position.
    const dft::CaptureProcedure procedure = make_procedure(
        dft::CaptureKind::Sequential, {cycle_of({make_group(constraints, {"clk_a", "clk_b"}, 0.0)}),
                                       cycle_of({make_group(constraints, {"clk_a"}, 0.0)})});
    // clk_a is fully scanned, so condition 2 is not one of the three.
    const std::vector<dft::CaptureRefusal> refusals =
        dft::find_capture_refusals(procedure, constraints, gates(1, 1, 1, 1));
    expect(refusals.size() == 3, "every condition fires");
    expect(refusals.size() == 3 &&
               refusals[0].code == dft::CaptureRefusalCode::SimultaneousAcrossGroups,
           "condition 1 comes first");
    expect(refusals.size() == 3 &&
               refusals[1].code == dft::CaptureRefusalCode::GroupTimingDisagrees,
           "findings are ordered by condition");
    expect(refusals.size() == 3 && refusals[2].code == dft::CaptureRefusalCode::ClockRepeated,
           "the later condition follows");

    const std::vector<dft::CaptureRefusal> again =
        dft::find_capture_refusals(procedure, constraints, gates(1, 1, 1, 1));
    expect(again == refusals, "evaluation is deterministic");
}

void test_render() {
    std::ostringstream empty;
    dft::write_capture_refusals(empty, {});
    expect(empty.str().empty(), "nothing to refuse writes nothing");

    const db::Constraints constraints = make_constraints();
    const dft::CaptureProcedure procedure = make_procedure(
        dft::CaptureKind::Sequential, {cycle_of({make_group(constraints, {"clk_a"}, 0.0)}),
                                       cycle_of({make_group(constraints, {"clk_a"}, 0.0)})});
    std::ostringstream out;
    dft::write_capture_refusals(out,
                                dft::find_capture_refusals(procedure, constraints, gates(1, 1)));
    const std::string block = out.str();
    expect(block.rfind("gmax: cannot apply the capture procedure; refusing to grade\n", 0) == 0,
           "the block opens with the header");
    expect(contains(block, "gmax:   clock-repeated: 'clk_a' appears in cycle 0 and cycle 1"),
           "a finding is a two-space indented code and detail");
    expect(block.find("refusing to grade") == block.rfind("refusing to grade"),
           "the header appears once");
}

}  // namespace

// ADR-013 section 5's DFT019: a false path whose two clock endpoints the procedure
// captures apart hides the capture edge between them, and is a warning rather than a
// refusal. Only clock endpoints count, and one group of one cycle is one edge.
void test_false_path_warnings() {
    dft::CaptureGroup first_group;
    first_group.timing.clocks = {"clk_a"};
    dft::CaptureGroup second_group;
    second_group.timing.clocks = {"clk_b"};

    dft::CaptureCycle first;
    first.groups = {first_group};
    dft::CaptureCycle second;
    second.groups = {second_group};
    dft::CaptureProcedure sequential;
    sequential.cycles = {first, second};

    db::Constraints constraints = make_constraints();
    db::ConstraintFalsePath path;
    path.from = {"clk_a"};
    path.to = {"clk_b"};
    path.from_clocks = {"clk_a"};
    path.to_clocks = {"clk_b"};
    path.line = 7;
    constraints.false_paths = {path};

    const std::vector<dft::FalsePathWarning> warnings =
        dft::find_false_path_warnings(sequential, constraints);
    expect(warnings.size() == 1, "a clock-to-clock false path across two cycles warns");
    if (warnings.size() == 1) {
        expect(warnings[0].from_clock == "clk_a" && warnings[0].to_clock == "clk_b",
               "the warning names both clocks");
        expect(warnings[0].line == 7, "the warning names the path's line");
    }

    dft::CaptureGroup shared;
    shared.timing.clocks = {"clk_a", "clk_b"};
    dft::CaptureCycle together;
    together.groups = {shared};
    dft::CaptureProcedure simultaneous;
    simultaneous.cycles = {together};
    expect(dft::find_false_path_warnings(simultaneous, constraints).empty(),
           "clocks captured in one group are one edge");

    dft::CaptureCycle split;
    split.groups = {first_group, second_group};
    dft::CaptureProcedure shared_cycle;
    shared_cycle.cycles = {split};
    expect(dft::find_false_path_warnings(shared_cycle, constraints).size() == 1,
           "two groups of one cycle are two edges");

    db::Constraints objects = constraints;
    objects.false_paths[0].from_clocks.clear();
    expect(dft::find_false_path_warnings(sequential, objects).empty(),
           "an object endpoint is not a clock endpoint");

    db::Constraints unpulsed = constraints;
    unpulsed.false_paths[0].to_clocks = {"clk_z"};
    unpulsed.false_paths[0].to = {"clk_z"};
    expect(dft::find_false_path_warnings(sequential, unpulsed).empty(),
           "a clock the procedure never pulses is not evaluated");
}

// WP-104 section 4: with a map, condition 2 counts the cells the map holds rather
// than the cells the netlist labels scan. The view stores clock nets, so the pass
// resolves a procedure's clock names through the same FrameClock list the frame
// builder takes; a domain the map does not cover counts as nothing mapped.
void test_intermediate_state_map() {
    using dft::CaptureRefusalCode;
    const db::Constraints constraints = make_constraints();
    const dft::CaptureProcedure sequence = make_procedure(
        dft::CaptureKind::Sequential, {cycle_of({make_group(constraints, {"clk_a"}, 0.0)}),
                                       cycle_of({make_group(constraints, {"clk_b"}, 0.0)})});
    const std::vector<db::ClockGateCount> counts = {
        {"clk_a", 8, 8, 8},
        {"clk_b", 1, 1, 0},
    };
    const std::vector<scan::FrameClock> clocks = {{"clk_a", 100}, {"clk_b", 200}};

    const auto view_of = [](const std::size_t on_clk_a, const std::size_t on_clk_b) {
        scan::ScanView view;
        view.derived = false;
        db::GateId cell = 0;
        for (std::size_t i = 0; i < on_clk_a + on_clk_b; ++i) {
            scan::ScanCellView entry;
            entry.cell = cell;
            entry.q_net = 500 + cell;
            entry.d_net = 300;
            entry.clock_net = i < on_clk_a ? 100 : 200;
            view.cells.push_back(entry);
            ++cell;
        }
        return view;
    };
    const auto refusals_for = [&](const dft::CaptureProcedure& procedure,
                                  const std::vector<db::ClockGateCount>& design_counts,
                                  const scan::ScanView& view,
                                  const std::vector<scan::FrameClock>& resolved) {
        return dft::find_capture_refusals(procedure, constraints, design_counts, view, resolved);
    };

    // Every element the domain captures is in the map: usable without a mask.
    expect(!has_code(refusals_for(sequence, counts, view_of(8, 0), clocks),
                     CaptureRefusalCode::IntermediateState),
           "a fully mapped domain is not refused");

    // Two cells left out of every chain: the set test refuses where the count
    // predicate (eight scan cells) accepts, and the fact counts only the mapped ones.
    const std::vector<dft::CaptureRefusal> unstitched =
        refusals_for(sequence, counts, view_of(6, 0), clocks);
    expect(has_code(unstitched, CaptureRefusalCode::IntermediateState),
           "a partially mapped domain is refused");
    expect(fact_of(unstitched, CaptureRefusalCode::IntermediateState) ==
               "6 of 8 flops on 'clk_a' are scan cells",
           "the fact counts the mapped cells, not the scan-labelled ones");
    expect(detail_of(unstitched, CaptureRefusalCode::IntermediateState) ==
               "domain 'clk_a' in cycle 0 is neither fully scanned nor masked",
           "the detail names the cycle and the clock");

    // The declaration still wins: a masked domain is never asked.
    dft::CaptureProcedure masked = sequence;
    masked.cycles[0].intermediate = {{"clk_a", dft::CaptureIntermediateState::Masked}};
    expect(!has_code(refusals_for(masked, counts, view_of(6, 0), clocks),
                     CaptureRefusalCode::IntermediateState),
           "a masked domain is not refused by a partial map");

    // The final cycle owns no intermediate value, so an unstitched final domain is
    // not refused however little of it is mapped.
    const dft::CaptureProcedure late = make_procedure(
        dft::CaptureKind::Sequential, {cycle_of({make_group(constraints, {"clk_b"}, 0.0)}),
                                       cycle_of({make_group(constraints, {"clk_a"}, 0.0)})});
    expect(!has_code(refusals_for(late, counts, view_of(6, 1), clocks),
                     CaptureRefusalCode::IntermediateState),
           "an unstitched final domain is not asked about");

    // A latch-only domain captures no edge element: the denominator is `captured`,
    // so the pass stays silent whatever the map says, as the count predicate does.
    const std::vector<db::ClockGateCount> latches = {
        {"clk_a", 4, 0, 0},
        {"clk_b", 1, 1, 0},
    };
    expect(!has_code(refusals_for(sequence, latches, view_of(0, 0), clocks),
                     CaptureRefusalCode::IntermediateState),
           "a domain with no captured element is not asked about");

    // A domain no chain mentions counts as nothing mapped, and so does a clock the
    // caller could not resolve: neither is silently treated as scanned.
    expect(fact_of(refusals_for(sequence, counts, view_of(0, 0), clocks),
                   CaptureRefusalCode::IntermediateState) ==
               "0 of 8 flops on 'clk_a' are scan cells",
           "a domain the map does not mention counts nothing");
    const std::vector<scan::FrameClock> unresolved = {{"clk_b", 200}};
    expect(has_code(refusals_for(sequence, counts, view_of(8, 0), unresolved),
                    CaptureRefusalCode::IntermediateState),
           "an unresolved clock counts nothing rather than everything");
}

int main() {
    test_code_names();
    test_clean_procedure();
    test_simultaneous_across_groups();
    test_shared_edge();
    test_intermediate_state();
    test_intermediate_state_map();
    test_group_timing();
    test_clock_repeated();
    test_no_capture_clock();
    test_group_spanning_declared_groups();
    test_order();
    test_render();
    test_false_path_warnings();

    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    return 0;
}
