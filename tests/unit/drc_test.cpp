// WP-103: the scan DRC engine. Mutation test per rule (architecture 8.3): each
// fixture violates exactly one rule, so the test fails if that rule does not
// fire or if any other rule does. Waiver loading, expiry and report rendering
// are covered in the same file. Framework-free like the other unit tests.

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/constraints.h"
#include "core/db/db.h"
#include "core/db/flat.h"
#include "core/db/ids.h"
#include "core/db/string_table.h"
#include "core/dft/drc.h"
#include "core/dft/scan_map.h"

namespace db = gmax::db;
namespace drc = gmax::drc;
namespace scan = gmax::scan;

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

db::Constraints one_clock(const std::string& name = "clk") {
    db::Constraints constraints;
    constraints.present = true;
    constraints.complete = true;
    db::ConstraintClock clock;
    clock.name = name;
    clock.period = 10.0;
    clock.source = name;
    constraints.clocks = {clock};
    return constraints;
}

db::DesignDb make_scan_db(const std::size_t cells, const std::string& clock = "clk",
                          const std::vector<db::Gate>& extra = {},
                          const std::vector<std::string>& extra_inputs = {},
                          const std::vector<std::string>& extra_outputs = {}) {
    db::Design design;
    design.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"d", "se", "si", clock};
    top.inputs.insert(top.inputs.end(), extra_inputs.begin(), extra_inputs.end());
    top.outputs = {"so"};
    top.outputs.insert(top.outputs.end(), extra_outputs.begin(), extra_outputs.end());
    for (std::size_t i = 0; i < cells; ++i) {
        const std::string name = "ff" + std::to_string(i);
        const std::vector<std::string> fanins =
            i == 0 ? std::vector<std::string>{"d", clock}
                   : std::vector<std::string>{"n" + std::to_string(i - 1), clock};
        top.gates.push_back(gate(db::GateType::ScanCell, name, fanins, "n" + std::to_string(i)));
    }
    if (cells > 0) {
        top.gates.push_back(
            gate(db::GateType::Buf, "g_so", {"n" + std::to_string(cells - 1)}, "so"));
    }
    for (const db::Gate& item : extra) {
        top.gates.push_back(item);
    }
    design.modules = {top};
    db::DesignDb database;
    database.design() = std::move(design);
    (void)database.flatten();
    return database;
}

db::GateId gate_by_out(const db::DesignDb& database, const std::string& net) {
    const db::FlatNetlist& flat = database.flat();
    for (db::GateId id = 0; id < flat.gate_count(); ++id) {
        if (flat.out_net[id] != db::kInvalidId &&
            database.strings().at(flat.name_id[flat.out_net[id]]) == net) {
            return id;
        }
    }
    return db::kInvalidId;
}

scan::ChainMap chain_map(const db::DesignDb& database,
                         const std::vector<std::vector<std::string>>& chains,
                         const std::string& scan_in = "si", const std::string& scan_out = "so",
                         const std::string& scan_enable = "se") {
    scan::ChainMap map;
    map.scan_enable = scan_enable;
    map.derived = false;
    for (std::size_t c = 0; c < chains.size(); ++c) {
        scan::ScanChain chain;
        chain.name = "chain" + std::to_string(c);
        chain.scan_in = c == 0 ? scan_in : std::string();
        chain.scan_out = c + 1 == chains.size() ? scan_out : std::string();
        for (const std::string& name : chains[c]) {
            chain.cells.push_back(gate_by_out(database, name));
        }
        map.chains.push_back(std::move(chain));
    }
    return map;
}

drc::Report run(const db::DesignDb& database, const scan::ChainMap* map,
                const db::Constraints& constraints, const std::vector<drc::Waiver>& waivers = {},
                const db::FlatNetlist* flat_override = nullptr) {
    const db::FlatNetlist& flat = flat_override == nullptr ? database.flat() : *flat_override;
    return drc::run_drc(flat, database.strings(), constraints, map, &database.design(), waivers,
                        drc::Options{});
}

void expect_only(const drc::Report& report, const std::string& rule, const std::string_view what) {
    expect(report.findings.size() == 1, std::string(what) + ": exactly one finding");
    if (report.findings.size() != 1) {
        for (const drc::Finding& finding : report.findings) {
            std::cerr << "  got " << finding.rule << " " << finding.subject << ": "
                      << finding.message << std::endl;
        }
        return;
    }
    expect(report.findings[0].rule == rule, std::string(what) + ": the rule is " + rule);
    expect(!report.clean == (report.findings[0].severity == drc::Severity::Error),
           std::string(what) + ": the clean flag matches the severity");
}

void test_rule_table() {
    const std::vector<drc::RuleInfo>& table = drc::rule_table();
    expect(table.size() == 20, "the table has 20 rules");
    for (std::size_t i = 0; i < table.size() && i < 20; ++i) {
        const std::string expected =
            "DFT" + std::string(i + 1 < 10 ? "00" : "0") + std::to_string(i + 1);
        expect(table[i].id == expected, "rule ids run DFT001..DFT020 in order");
        expect(!table[i].check.empty(), "every rule has check text");
        expect(!table[i].auto_fix.empty(), "every rule has an auto-fix label");
    }
    expect(drc::find_rule("DFT011") != nullptr &&
               drc::find_rule("DFT011")->severity == drc::Severity::Warning,
           "DFT011 is a warning");
    expect(drc::find_rule("DFT018")->severity == drc::Severity::Warning, "DFT018 is a warning");
    expect(drc::find_rule("DFT019")->severity == drc::Severity::Warning, "DFT019 is a warning");
    expect(drc::find_rule("DFT020")->severity == drc::Severity::Warning, "DFT020 is a warning");
    expect(drc::find_rule("DFT001")->severity == drc::Severity::Error, "DFT001 is an error");
    expect(drc::find_rule("DFT999") == nullptr, "an unknown id is not a rule");
}

void test_clean_design() {
    const db::DesignDb database = make_scan_db(2);
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    const drc::Report report = run(database, &map, one_clock());
    expect(report.findings.empty(), "a clean scan design has no findings");
    expect(report.clean && report.errors == 0 && report.warnings == 0, "clean report counts");
    expect(report.waived.empty(), "nothing is waived when nothing fires");
}

void test_dft001() {
    const db::DesignDb database =
        make_scan_db(2, "clk", {gate(db::GateType::ScanCell, "ff_x", {"d", "clk"}, "n_x")});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT001", "DFT001 unassigned scan cell");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "n_x", "DFT001 names the unassigned cell");
    }
}

void test_dft002() {
    const db::DesignDb database = make_scan_db(7);
    const scan::ChainMap map = chain_map(database, {{"n0", "n1", "n2", "n3", "n4"}, {"n5", "n6"}});
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT002", "DFT002 chain length skew");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "chain 'chain0'", "DFT002 names the longest chain");
    }
}

void test_dft003() {
    db::Design design;
    design.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"d", "se", "si", "clk_a", "clk_b"};
    top.outputs = {"so"};
    top.gates = {
        gate(db::GateType::ScanCell, "ff_a", {"d", "clk_a"}, "n_a"),
        gate(db::GateType::ScanCell, "ff_a2", {"d", "clk_a"}, "n_a2"),
        gate(db::GateType::ScanCell, "ff_b", {"n_a", "clk_b"}, "n_b"),
        gate(db::GateType::ScanCell, "ff_b2", {"d", "clk_b"}, "n_b2"),
        gate(db::GateType::Buf, "g_so", {"n_b2"}, "so"),
    };
    design.modules = {top};
    db::DesignDb database;
    database.design() = std::move(design);
    (void)database.flatten();

    db::Constraints constraints = one_clock("clk_a");
    db::ConstraintClock second;
    second.name = "clk_b";
    second.period = 20.0;
    second.source = "clk_b";
    constraints.clocks.push_back(second);
    const scan::ChainMap map = chain_map(database, {{"n_a", "n_a2"}, {"n_b", "n_b2"}});
    const drc::Report report = run(database, &map, constraints);
    expect_only(report, "DFT003", "DFT003 crossing without lockup");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "clk_b", "DFT003 names the capture clock");
    }
}

void test_dft004() {
    const db::DesignDb database =
        make_scan_db(2, "clk", {gate(db::GateType::And2, "g_ctrl", {"d", "si"}, "n_ctrl"), [] {
                                    db::Gate flop = gate(db::GateType::Dff, "ff_x",
                                                         {"d", "clk", "n_ctrl"}, "n_x");
                                    flop.async_clear = "n_ctrl";
                                    return flop;
                                }()});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT004", "DFT004 uncontrolled async clear");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "n_ctrl", "DFT004 names the control net");
    }
}

void test_dft005() {
    db::Constraints constraints = one_clock("clk");
    db::ConstraintClock gated;
    gated.name = "gclk";
    gated.period = 10.0;
    gated.source = "n_gclk";
    constraints.clocks.push_back(gated);
    const db::DesignDb database =
        make_scan_db(2, "clk",
                     {gate(db::GateType::And2, "g_clk", {"clk", "d"}, "n_gclk"),
                      gate(db::GateType::ScanCell, "ff_g", {"d", "n_gclk"}, "n_g"),
                      gate(db::GateType::ScanCell, "ff_h", {"n_g", "n_gclk"}, "n_h")});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}, {"n_g", "n_h"}});
    const drc::Report report = run(database, &map, constraints);
    expect_only(report, "DFT005", "DFT005 gated clock");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "n_gclk", "DFT005 names the gated clock net");
    }
}

void test_dft006() {
    db::StringTable strings;
    const db::StringId n0 = strings.intern("n0");
    const db::StringId n1 = strings.intern("n1");
    db::FlatNetlist flat;
    flat.type = {db::GateType::Not, db::GateType::Not};
    flat.fanin_begin = {0, 1, 2};
    flat.fanins = {1, 0};
    flat.fanout_begin = {0, 0, 0};
    flat.out_net = {0, 1};
    flat.flags = {0, 0};
    flat.level = {0, 0};
    flat.lib_cell = {db::kInvalidId, db::kInvalidId};
    flat.clock_edge = {db::ClockEdge::Rising, db::ClockEdge::Rising};
    flat.enable = {db::kInvalidId, db::kInvalidId};
    flat.async_clear = {db::kInvalidId, db::kInvalidId};
    flat.async_preset = {db::kInvalidId, db::kInvalidId};
    flat.driver = {0, 1};
    flat.name_id = {n0, n1};
    flat.source_loc = {db::kInvalidId, db::kInvalidId};
    const db::Constraints constraints;
    const drc::Report report =
        drc::run_drc(flat, strings, constraints, nullptr, nullptr, {}, drc::Options{});
    expect_only(report, "DFT006", "DFT006 combinational loop");
    if (!report.findings.empty()) {
        expect(report.findings[0].message.find("n0, n1") != std::string::npos,
               "DFT006 lists the loop members");
    }
}

void test_dft007() {
    const db::DesignDb database =
        make_scan_db(2, "clk", {gate(db::GateType::Blackbox, "bb", {"d"}, "n_bb")});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT007", "DFT007 unbounded black box");
}

void test_dft008() {
    const db::DesignDb database =
        make_scan_db(2, "clk", {gate(db::GateType::And2, "g_bad", {"d", "n_missing"}, "n_bad")});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT008", "DFT008 undriven input");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "n_missing", "DFT008 names the undriven net");
    }
}

void test_dft009() {
    db::Design design;
    design.top = "top";
    db::Module top;
    top.name = "top";
    top.gates = {
        gate(db::GateType::Buf, "g_one", {"a"}, "n_dup"),
        gate(db::GateType::Buf, "g_two", {"b"}, "n_dup"),
    };
    design.modules = {top};
    db::FlatNetlist empty_flat;
    db::StringTable empty_strings;
    scan::ChainMap derived;
    derived.derived = true;
    const db::Constraints constraints;
    const drc::Report report =
        drc::run_drc(empty_flat, empty_strings, constraints, &derived, &design, {}, drc::Options{});
    // The flat graph has one driver slot per net, so the only rules that can fire
    // are the ones that read the hierarchical module list.
    expect_only(report, "DFT009", "DFT009 multiple drivers");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "n_dup", "DFT009 names the multiply driven net");
    }
}

void test_dft010() {
    const db::DesignDb database =
        make_scan_db(2, "clk",
                     {gate(db::GateType::And2, "g_x", {"d", "si"}, "n_x"),
                      gate(db::GateType::ScanCell, "ff_t", {"n_x", "clk"}, "n_t")});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1", "n_t"}});
    db::FlatNetlist flat = database.flat();
    flat.flags[gate_by_out(database, "n_x")] |= db::kFlagXSource;
    const drc::Report report = run(database, &map, one_clock(), {}, &flat);
    expect_only(report, "DFT010", "DFT010 X source reaches scan cell D");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "n_x", "DFT010 names the X source");
    }
}

void test_dft011() {
    const db::DesignDb database =
        make_scan_db(2, "clk", {gate(db::GateType::And2, "g_se", {"se", "d"}, "n_se")});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT011", "DFT011 scan enable reaches non-scan logic");
    expect(report.warnings == 1 && report.errors == 0 && report.clean,
           "DFT011 is a warning and does not make the report unclean");
}

void test_dft012() {
    const db::DesignDb database = make_scan_db(2);
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}}, "si", "so", "");
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT012", "DFT012 no scan-enable control");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "scan_enable", "DFT012 subject");
    }

    // A scan enable driven by internal logic conflicts with a test port.
    const scan::ChainMap internal = chain_map(database, {{"n0", "n1"}}, "si", "so", "n0");
    const drc::Report second = run(database, &internal, one_clock());
    bool found = false;
    for (const drc::Finding& finding : second.findings) {
        if (finding.rule == "DFT012") {
            found = true;
        }
    }
    expect(found, "DFT012 fires when the scan enable is not a primary input");
}

void test_dft013() {
    const db::DesignDb database = make_scan_db(2);
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}}, "si_missing", "so");
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT013", "DFT013 floating chain input");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "si_missing", "DFT013 names the floating pin");
    }
}

void test_dft014() {
    const db::DesignDb database = make_scan_db(2);
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    const drc::Report report = run(database, &map, one_clock("clk_other"));
    expect_only(report, "DFT014", "DFT014 undeclared scan clock");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "clk", "DFT014 names the clock net");
    }
}

void test_dft015() {
    const db::DesignDb database = make_scan_db(2, "clk", {}, {"sio"}, {"sio"});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}}, "si", "sio");
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT015", "DFT015 bidirectional scan pin");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "sio", "DFT015 names the pin");
    }
}

void test_dft016() {
    db::Design design;
    design.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"d", "se", "si", "clk_a", "clk_b"};
    top.outputs = {"so"};
    top.gates = {
        gate(db::GateType::ScanCell, "ff_a", {"d", "clk_a"}, "n_a"),
        gate(db::GateType::ScanCell, "ff_b", {"d", "clk_b"}, "n_b"),
        gate(db::GateType::Buf, "g_so", {"n_b"}, "so"),
    };
    design.modules = {top};
    db::DesignDb database;
    database.design() = std::move(design);
    (void)database.flatten();

    db::Constraints constraints = one_clock("clk_a");
    db::ConstraintClock second;
    second.name = "clk_b";
    second.period = 20.0;
    second.source = "clk_b";
    constraints.clocks.push_back(second);
    const scan::ChainMap map = chain_map(database, {{"n_a", "n_b"}});
    const drc::Report report = run(database, &map, constraints);
    expect_only(report, "DFT016", "DFT016 mixed clock chains");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "chain 'chain0'", "DFT016 names the chain");
    }
}

void test_dft017() {
    const db::DesignDb database =
        make_scan_db(1, "clk", {gate(db::GateType::Dlat, "lat_x", {"n0", "clk"}, "n_lat")});
    const scan::ChainMap map = chain_map(database, {{"n0", "n_lat"}});
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT017", "DFT017 latch in scan path");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "n_lat", "DFT017 names the latch");
    }
}

void test_dft018() {
    const db::DesignDb database = make_scan_db(2, "clk",
                                               {gate(db::GateType::Blackbox, "bb", {"d"}, "n_bb"),
                                                gate(db::GateType::Buf, "g_bb", {"n_bb"}, "y_bb")},
                                               {}, {"y_bb"});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    db::FlatNetlist flat = database.flat();
    flat.flags[gate_by_out(database, "n_bb")] |= db::kFlagXSource;
    const drc::Report report = run(database, &map, one_clock(), {}, &flat);
    expect_only(report, "DFT018", "DFT018 X-bounded macro reaches an observation");
    expect(report.warnings == 1 && report.clean, "DFT018 is a warning");
}

void test_dft019() {
    db::Constraints constraints = one_clock("clk");
    db::ConstraintClock second;
    second.name = "clk2";
    second.period = 10.0;
    second.source = "clk2";
    constraints.clocks.push_back(second);
    db::ConstraintFalsePath path;
    path.from = {"clk"};
    path.to = {"clk2"};
    path.from_clocks = {"clk"};
    path.to_clocks = {"clk2"};
    path.line = 7;
    constraints.false_paths = {path};
    const db::DesignDb database = make_scan_db(2);
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    const drc::Report report = run(database, &map, constraints);
    expect_only(report, "DFT019", "DFT019 false path hides a capture clock");
    if (!report.findings.empty()) {
        expect(report.findings[0].subject == "clk -> clk2", "DFT019 names the clock pair");
        expect(report.findings[0].source == "line 7", "DFT019 records the SDC line");
    }
    expect(report.warnings == 1 && report.clean, "DFT019 is a warning");
}

void test_dft020() {
    const db::DesignDb database = make_scan_db(1);
    const scan::ChainMap map = chain_map(database, {{"n0"}});
    const drc::Report report = run(database, &map, one_clock());
    expect_only(report, "DFT020", "DFT020 chain below the observable threshold");
    expect(report.warnings == 1 && report.clean, "DFT020 is a warning");
}

void test_waivers() {
    const std::string today = "2026-12-30";
    const drc::WaiverLoadResult good = drc::load_waivers(
        R"({"waivers": [{"rule": "DFT001", "subject": "n_x", "owner": "dft lead",
             "reason": "unscanned test point", "expiry": "2027-03-31"}]})",
        today);
    expect(good.ok && good.waivers.size() == 1 && good.errors.empty(), "a complete waiver loads");
    if (!good.waivers.empty()) {
        expect(good.waivers[0].rule == "DFT001" && good.waivers[0].subject == "n_x" &&
                   good.waivers[0].owner == "dft lead" && good.waivers[0].expiry == "2027-03-31",
               "waiver fields are kept as written");
    }

    const drc::WaiverLoadResult wildcard = drc::load_waivers(
        R"({"waivers": [{"rule": "DFT007", "owner": "dft lead", "reason": "macro",
             "expiry": "2027-03-31"}]})",
        today);
    expect(wildcard.ok && wildcard.waivers[0].subject.empty(), "subject is optional");

    const drc::WaiverLoadResult expiry_today = drc::load_waivers(
        R"({"waivers": [{"rule": "DFT001", "owner": "o", "reason": "r",
             "expiry": "2026-12-30"}]})",
        today);
    expect(expiry_today.ok, "a waiver expiring today is still valid");

    const drc::WaiverLoadResult expired = drc::load_waivers(
        R"({"waivers": [{"rule": "DFT001", "owner": "o", "reason": "r",
             "expiry": "2026-12-29"}]})",
        today);
    expect(!expired.ok && expired.waivers.empty(), "an expired waiver fails the load");
    expect(!expired.errors.empty() && expired.errors[0].find("expired") != std::string::npos,
           "the expired error says so");

    const drc::WaiverLoadResult no_owner = drc::load_waivers(
        R"({"waivers": [{"rule": "DFT001", "owner": "", "reason": "r", "expiry": "2027-01-01"}]})",
        today);
    expect(!no_owner.ok, "an empty owner is refused");

    const drc::WaiverLoadResult no_reason = drc::load_waivers(
        R"({"waivers": [{"rule": "DFT001", "owner": "o", "reason": "r"}]})", today);
    expect(!no_reason.ok, "a missing expiry is refused");

    const drc::WaiverLoadResult bad_rule = drc::load_waivers(
        R"({"waivers": [{"rule": "DFT999", "owner": "o", "reason": "r", "expiry": "2027-01-01"}]})",
        today);
    expect(!bad_rule.ok, "an unknown rule id is refused");

    const drc::WaiverLoadResult bad_date = drc::load_waivers(
        R"({"waivers": [{"rule": "DFT001", "owner": "o", "reason": "r", "expiry": "2027-02-30"}]})",
        today);
    expect(!bad_date.ok, "an impossible date is refused");

    const drc::WaiverLoadResult empty_reason = drc::load_waivers(
        R"({"waivers": [{"rule": "DFT001", "owner": "o", "reason": "", "expiry": "2027-01-01"}]})",
        today);
    expect(!empty_reason.ok, "an empty reason is refused");

    const drc::WaiverLoadResult malformed = drc::load_waivers("{not json", today);
    expect(!malformed.ok && !malformed.errors.empty(), "malformed JSON is refused");

    const drc::WaiverLoadResult no_array = drc::load_waivers(R"({"other": []})", today);
    expect(!no_array.ok, "a document without a waivers array is refused");

    // A waiver applies by rule and subject, and its owner and expiry reach the report.
    const db::DesignDb database =
        make_scan_db(2, "clk", {gate(db::GateType::ScanCell, "ff_x", {"d", "clk"}, "n_x")});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    const drc::Report waived = run(database, &map, one_clock(), good.waivers);
    expect(waived.findings.empty() && waived.waived.size() == 1, "the waiver matches the finding");
    expect(waived.clean, "a fully waived report is clean");
    if (waived.waived.size() == 1) {
        expect(waived.waived[0].waived && waived.waived[0].waiver_owner == "dft lead" &&
                   waived.waived[0].waiver_expiry == "2027-03-31",
               "the waived finding carries its waiver");
    }

    // A waiver for another subject leaves the finding in place.
    drc::Waiver other;
    other.rule = "DFT001";
    other.subject = "n_other";
    other.owner = "o";
    other.reason = "r";
    other.expiry = "2027-01-01";
    const drc::Report unmatched = run(database, &map, one_clock(), {other});
    expect(unmatched.waived.empty() && unmatched.findings.size() == 1,
           "a waiver for another subject does not match");

    // Without a subject the waiver covers every finding of the rule.
    drc::Waiver wild;
    wild.rule = "DFT001";
    wild.owner = "o";
    wild.reason = "r";
    wild.expiry = "2027-01-01";
    const drc::Report wild_report = run(database, &map, one_clock(), {wild});
    expect(wild_report.findings.empty() && wild_report.waived.size() == 1,
           "a wildcard waiver covers the rule");
}

void test_report_rendering() {
    const db::DesignDb database =
        make_scan_db(2, "clk", {gate(db::GateType::ScanCell, "ff_x", {"d", "clk"}, "n_x")});
    const scan::ChainMap map = chain_map(database, {{"n0", "n1"}});
    const drc::Report report = run(database, &map, one_clock());
    const std::string json = drc::report_json(report);
    expect(json.find("\"schema\":\"gmax.drc/1\"") != std::string::npos,
           "the JSON report carries its schema");
    expect(json.find("\"clean\":false") != std::string::npos, "the JSON reports unclean");
    expect(json.find("\"rule\":\"DFT001\"") != std::string::npos, "the JSON lists the finding");
    expect(json.find("\"auto_fix\":\"Assign or waive\"") != std::string::npos,
           "the JSON carries the auto-fix label");
    const std::string table = drc::report_table(report);
    expect(table.find("DFT001") != std::string::npos, "the table shows the rule");
    expect(table.find("errors: 1, warnings: 0, waived: 0, clean: no") != std::string::npos,
           "the table ends with the summary");
    expect(drc::report_json(report) == json, "the report bytes are deterministic");
}

}  // namespace

int main() {
    test_rule_table();
    test_clean_design();
    test_dft001();
    test_dft002();
    test_dft003();
    test_dft004();
    test_dft005();
    test_dft006();
    test_dft007();
    test_dft008();
    test_dft009();
    test_dft010();
    test_dft011();
    test_dft012();
    test_dft013();
    test_dft014();
    test_dft015();
    test_dft016();
    test_dft017();
    test_dft018();
    test_dft019();
    test_dft020();
    test_waivers();
    test_report_rendering();
    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "drc: all cases passed" << std::endl;
    return 0;
}
