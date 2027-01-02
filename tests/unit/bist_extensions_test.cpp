// WP-514/515/516: repair analysis, full-design BIST integration and mode DRC,
// defect-injected verification, ATE vectors, and clocked multi-instance scalar
// memory simulation. Framework-free like the other unit tests.

#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/bist/integration.h"
#include "core/bist/march.h"
#include "core/bist/netlist_insert.h"
#include "core/bist/repair.h"
#include "core/bist/sram.h"
#include "core/bist/verification.h"
#include "core/db/db.h"
#include "core/pattern/ir.h"
#include "core/pattern/stil.h"
#include "core/pattern/tester.h"
#include "core/pattern/wgl.h"
#include "core/sim/logic.h"
#include "core/sim/memory.h"

namespace bist = gmax::bist;
namespace db = gmax::db;
namespace sim = gmax::sim;
namespace pattern = gmax::pattern;

namespace {

int failures = 0;

void expect(const bool ok, const std::string_view what) {
    if (!ok) {
        std::cerr << "FAIL " << what << std::endl;
        ++failures;
    }
}

bool contains(const std::string& text, const std::string_view needle) {
    return text.find(needle) != std::string::npos;
}

bool contains(const std::vector<std::string>& values, const std::string_view needle) {
    for (const std::string& value : values) {
        if (value == needle) {
            return true;
        }
    }
    return false;
}

std::size_t occurrences(const std::string& text, const std::string_view needle) {
    std::size_t count = 0;
    std::size_t position = 0;
    while ((position = text.find(needle, position)) != std::string::npos) {
        ++count;
        position += needle.size();
    }
    return count;
}

void test_repair() {
    const bist::MemoryShape shape{2, 4};  // 4 rows, 4 columns
    bist::RepairConfig config;
    config.redundant_rows = 1;
    config.redundant_columns = 1;

    // One column covers both defects, which is cheaper than two rows.
    const std::vector<bist::CellDefect> column_defects{{0, 1}, {2, 1}};
    const bist::RepairPlan column = bist::analyze_repair(shape, column_defects, config);
    expect(column.ok && column.repairable, "one column repair is found");
    expect(column.repaired_rows.empty() && column.repaired_columns == std::vector<std::uint32_t>{1},
           "minimum single-column repair is chosen");
    expect(column.has_fuse && column.fuse_bit_count == 4 && column.fuse_words.size() == 1,
           "repair emits a fuse map");
    // Row slot unused = 2'b11; column slot = 2'b01 => bits 1,1,1,0 => 0x7.
    expect(column.fuse_words.size() == 1 && column.fuse_words[0] == 0x7u,
           "fuse words pack the row and column fields LSB first");
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const std::uint8_t bit : std::vector<std::uint8_t>{1, 1, 1, 0}) {
        crc = bist::crc32_bit(crc, bit);
    }
    expect(column.fuse_signature == (crc ^ 0xFFFFFFFFu), "fuse signature matches the fuse bits");
    const bist::RepairPlan again = bist::analyze_repair(shape, column_defects, config);
    expect(again.repaired_rows == column.repaired_rows &&
               again.repaired_columns == column.repaired_columns &&
               again.fuse_signature == column.fuse_signature,
           "repair analysis is deterministic");

    // Two rows and two columns of defects need more than one spare line.
    const std::vector<bist::CellDefect> four{{0, 0}, {0, 1}, {1, 0}, {1, 1}};
    const bist::RepairPlan refused = bist::analyze_repair(shape, four, config);
    expect(refused.ok && !refused.repairable && !refused.has_fuse,
           "unrepairable defects are reported without a fuse map");
    expect(refused.uncovered.size() == 4, "unrepairable defects are listed");
    config.redundant_rows = 2;
    const bist::RepairPlan rows = bist::analyze_repair(shape, four, config);
    expect(rows.ok && rows.repairable && rows.repaired_rows == std::vector<std::uint32_t>{0, 1} &&
               rows.repaired_columns.empty(),
           "two spare rows repair the block");
    config.redundant_rows = 5;
    const bist::RepairPlan too_many = bist::analyze_repair(shape, four, config);
    expect(!too_many.ok && !too_many.error.empty(), "spares above geometry are refused");

    const std::vector<bist::CellDefect> duplicate{{1, 2}, {1, 2}};
    config.redundant_rows = 0;
    config.redundant_columns = 1;
    const bist::RepairPlan once = bist::analyze_repair(shape, duplicate, config);
    expect(once.repairable && once.repaired_columns == std::vector<std::uint32_t>{2},
           "duplicate defects are counted once");

    expect(!bist::analyze_repair(shape, {{4, 0}}, config).ok, "out-of-range defect is refused");
    expect(!bist::analyze_repair(shape, {}, config).ok == false,
           "empty defect list is repairable with no repairs");

    const std::string json =
        bist::repair_report_json("sram_a", shape, column_defects, column, config);
    expect(contains(json, "\"repairable\":true") && contains(json, "\"fuse\":{\"present\":true") &&
               contains(json, "\"repaired_columns\":[1]"),
           "repair report JSON carries the plan");

    const bist::DefectParseResult parsed =
        bist::parse_defects("[{\"row\":0,\"column\":1},{\"address\":2,\"bit\":3}]");
    expect(parsed.ok && parsed.defects.size() == 2 && parsed.defects[1] == bist::CellDefect{2, 3},
           "defect list accepts row/column and address/bit forms");
    const bist::DefectParseResult bad = bist::parse_defects("[{\"row\":-1,\"column\":0}]");
    expect(!bad.ok && !bad.errors.empty(), "negative defect is refused");
    expect(!bist::parse_defects("{}").ok, "non-array defect document is refused");
}

// Builds a design with `count` sram_a instances (2 x 4) plus one sram_b (1 x 2)
// when `mixed` is set. Every memory pin is connected to a shared clock and its
// own control/data nets.
db::DesignDb build_design(const std::size_t count, const bool mixed = true,
                          const bool conflict = false, const bool split_clocks = false) {
    db::Design design;
    design.top = "top";
    db::Module top;
    top.name = design.top;
    top.inputs = {"clk", "en", "we", "addr", "wdata"};
    if (split_clocks) {
        top.inputs.push_back("clk2");
    }
    if (conflict) {
        top.inputs.push_back("bist_en");
    }
    top.outputs = {"rdata"};
    design.modules.push_back(top);

    const auto add_macro = [&](const std::string& name, const std::uint32_t aw,
                               const std::uint32_t dw) {
        db::Module module;
        module.name = name;
        module.inputs = {"clk", "en", "we", "addr", "wdata"};
        module.outputs = {"rdata"};
        db::Gate gate;
        gate.type = db::GateType::Blackbox;
        gate.name = "g_sram";
        gate.fanins = {"clk", "en", "we", "addr", "wdata"};
        gate.out = "rdata";
        module.gates = {gate};
        design.modules.push_back(module);
        (void)aw;
        (void)dw;
    };
    add_macro("sram_a", 2, 4);
    if (mixed) {
        add_macro("sram_b", 1, 2);
    }

    const auto add_instance = [&](const std::string& path, const std::string& module,
                                  const bool use_clk2) {
        db::Instance instance;
        instance.path = path;
        instance.module = module;
        instance.connections = {{"clk", use_clk2 ? "clk2" : "clk"},
                                {"en", "en"},
                                {"we", "we"},
                                {"addr", "addr"},
                                {"wdata", "wdata"},
                                {"rdata", path + "_rdata"}};
        design.instances.push_back(instance);
    };
    for (std::size_t index = 0; index < count; ++index) {
        add_instance("u_mem_" + std::to_string(index), "sram_a", split_clocks && index == 0);
    }
    if (mixed) {
        add_instance("u_small", "sram_b", split_clocks);
    }

    db::DesignDb database;
    database.design() = std::move(design);
    database.flatten();
    const auto attach = [&](const std::string& name, const std::uint32_t aw,
                            const std::uint32_t dw) {
        const std::string text = "{\"name\":\"" + name +
                                 "\",\"address_bits\":" + std::to_string(aw) +
                                 ",\"data_bits\":" + std::to_string(dw) + "}";
        const bist::MacroIntakeResult parsed = bist::parse_macro(text);
        if (!parsed.ok) {
            std::cerr << "fixture macro failed: " << parsed.errors.front() << std::endl;
            ++failures;
            return;
        }
        const bist::MemoryAttachResult attached = bist::attach_memory(database, parsed.macro);
        if (!attached.ok) {
            std::cerr << "fixture attach failed: " << attached.errors.front() << std::endl;
            ++failures;
        }
    };
    attach("sram_a", 2, 4);
    if (mixed) {
        attach("sram_b", 1, 2);
    }
    return database;
}

void test_integration() {
    const db::DesignDb database = build_design(40, true);
    const bist::DesignBistPlan plan = bist::plan_design_bist(database, bist::march_c_minus());
    expect(plan.ok && plan.instances.size() == 41, "plan finds all 41 SRAM instances");
    expect(plan.select_bits == 6 && plan.max_address_bits == 2 && plan.max_data_bits == 4,
           "plan sizes the shared select and maximum shape");

    const bist::DesignBistRtl rtl = bist::generate_design_bist(database);
    expect(rtl.ok, "full-design BIST RTL generates");
    expect(rtl.drc.clean() && rtl.drc.issues.empty(), "clean design has clean mode DRC");
    expect(occurrences(rtl.text, "module sram_bist_controller #(") == 1,
           "exactly one controller module is generated");
    expect(occurrences(rtl.text, "module sram_bist_subsystem #(") == 1,
           "one subsystem module is generated");
    expect(contains(rtl.text, "parameter integer INSTANCE_COUNT = 41"),
           "subsystem covers 41 instances");
    expect(contains(rtl.text, "u_bist_controller") && contains(rtl.text, "bist_sel"),
           "controller is shared through the select mux");
    expect(contains(rtl.text, "inst_40_mem_addr") && contains(rtl.text, "inst_40_func_rdata"),
           "last instance has collar and functional ports");
    expect(contains(rtl.text, "bist_fail_retained") && contains(rtl.text, "bist_pass_retained") &&
               contains(rtl.text, "bist_signatures_retained"),
           "per-instance retained results are generated");
    expect(contains(rtl.text, "cfg_addr_mask") && contains(rtl.text, "cfg_data_mask"),
           "shared controller takes runtime shape masks");
    expect(contains(rtl.text, "cfg_addr_mask = {{1{1'b0}}, {1{1'b1}}};"),
           "smaller macro gets a matching address mask");
    expect(contains(rtl.text, "cfg_data_mask = {{2{1'b0}}, {2{1'b1}}};"),
           "smaller macro gets a matching data mask");

    const std::string report = bist::design_bist_report_json(rtl, database);
    expect(contains(report, "\"instances\":41") && contains(report, "\"clean\":true"),
           "integration report records instances and DRC");

    // Mode DRC conflicts and clock-domain errors refuse integration.
    const db::DesignDb conflict = build_design(2, false, true, false);
    const bist::DesignBistRtl refused_conflict = bist::generate_design_bist(conflict);
    expect(!refused_conflict.ok && !refused_conflict.drc.clean(),
           "reserved test-mode pin conflict refuses integration");
    bool saw_conflict = false;
    for (const bist::BistDrcIssue& issue : refused_conflict.drc.issues) {
        saw_conflict = saw_conflict || issue.code == "BIST004";
    }
    expect(saw_conflict, "mode DRC reports BIST004");
    const db::DesignDb split = build_design(2, false, false, true);
    const bist::DesignBistRtl refused_split = bist::generate_design_bist(split);
    bool saw_clock = false;
    for (const bist::BistDrcIssue& issue : refused_split.drc.issues) {
        saw_clock = saw_clock || issue.code == "BIST003";
    }
    expect(!refused_split.ok && saw_clock, "multiple memory clocks are refused with BIST003");

    // MATS+ gives a coupling warning, not an error.
    bist::DesignBistOptions mats_options;
    mats_options.sequence = bist::mats_plus();
    const bist::DesignBistRtl mats = bist::generate_design_bist(database, mats_options);
    expect(mats.ok && mats.drc.warnings > 0, "MATS+ warns about coupling coverage");
}

void test_design_run_and_verification() {
    const db::DesignDb database = build_design(40, true);
    const bist::MarchSequence sequence = bist::march_c_minus();
    const bist::DesignBistPlan plan = bist::plan_design_bist(database, sequence);
    expect(plan.ok, "verification plan is valid");

    const bist::DesignBistRun clean = bist::run_design_bist(plan, sequence);
    expect(clean.ok && clean.instances.size() == 41 && clean.executed == 41,
           "shared controller schedule runs every instance");
    bool all_pass = true;
    for (const bist::InstanceBistResult& item : clean.instances) {
        const std::uint64_t expected_operations = item.path == "u_small" ? 20u : 40u;
        all_pass = all_pass && item.passed && item.operations == expected_operations;
    }
    expect(all_pass, "clean run passes all 41 instances");
    expect(clean.total_operations == 40 * 40 + 20, "total operations sum over all instances");

    const std::vector<std::pair<std::string, std::vector<bist::MemoryFault>>> injection = {
        {"u_mem_7", {bist::stuck_at_fault(1, 1, 1)}}};
    const bist::DesignBistRun faulty = bist::run_design_bist(plan, sequence, injection);
    bool saw_failed = false;
    bool others_pass = true;
    for (const bist::InstanceBistResult& item : faulty.instances) {
        if (item.path == "u_mem_7") {
            saw_failed = !item.passed && item.mismatches > 0;
        } else {
            others_pass = others_pass && item.passed;
        }
    }
    expect(saw_failed && others_pass, "only the faulted instance fails in the shared run");

    bist::BistVerificationOptions options;
    options.sequence = sequence;
    const bist::BistVerificationReport report = bist::verify_bist_design(plan, options);
    expect(report.ok && report.instances.size() == 41, "verification covers all instances");
    expect(report.memory_cells == 40 * 16 + 2 * 2, "memory cell count uses every instance");
    expect(report.injected > 0 && report.detected == report.injected,
           "every injected memory fault is detected");
    expect(report.memory_coverage == 1.0 && report.coverage_met && report.warning_closure,
           "memory coverage meets the target with closed warnings");
    expect(report.vectors.patterns.size() == 41 && report.vectors_valid && report.vector_hash != 0,
           "ATE vectors cover every instance and are valid");
    expect(contains(pattern::write_wgl(report.vectors), "module patterns;"),
           "BIST vectors write as WGL");
    expect(contains(pattern::write_tester_cycles(report.vectors), "cycles:"),
           "BIST vectors write as tester cycles");
    std::string reason;
    expect(pattern::valid_ir(report.vectors, reason), "BIST vector IR is canonical");
    const bist::BistVerificationReport again = bist::verify_bist_design(plan, options);
    expect(again.vector_hash == report.vector_hash, "ATE vectors are deterministic");
    const std::string json = bist::bist_verification_report_json(report);
    expect(contains(json, "\"memory_coverage\":{\"pool\":\"memory\"") &&
               contains(json, "\"logic_coverage\":null") && contains(json, "\"coverage\":1"),
           "verification report keeps memory coverage separate from logic coverage");
    expect(contains(json, "\"warning_closure\":true"),
           "verification report records warning closure");
    const pattern::StilReadResult readback =
        pattern::read_stil(pattern::write_stil(report.vectors));
    expect(readback.ok && readback.ir == report.vectors, "BIST vectors round-trip through STIL");
}

db::NetId net_named(const db::DesignDb& database, const std::string& name) {
    for (db::NetId net = 0; net < database.flat().net_count(); ++net) {
        if (database.strings().at(database.flat().name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

void test_netlist_insertion() {
    const db::DesignDb source = build_design(40, true);
    const std::size_t gates_before = source.flat().gate_count();
    const bist::BistNetlistInsertResult inserted = bist::insert_bist_netlist(source);
    expect(inserted.ok, "BIST netlist insertion succeeds");
    if (!inserted.ok) {
        for (const std::string& error : inserted.errors) {
            std::cerr << "  " << error << std::endl;
        }
        return;
    }
    expect(inserted.controller_instances == 1 && inserted.collar_instances == 41,
           "netlist insertion adds one controller and 41 collars");
    expect(inserted.inserted_gates > 0 && inserted.database.flat().gate_count() > gates_before,
           "netlist insertion increases the flat gate count");

    const db::Design& design = inserted.database.design();
    expect(db::find_module(design, "sram_bist_controller") != nullptr,
           "netlist contains the shared controller module");
    const db::Module* top = db::find_module(design, design.top);
    expect(top != nullptr && contains(top->inputs, "bist_en") &&
               contains(top->inputs, "bist_start") && contains(top->outputs, "bist_busy") &&
               contains(top->outputs, "bist_fail") && contains(top->outputs, "bist_signature") &&
               contains(top->outputs, "bist_done_retained") &&
               contains(top->outputs, "bist_signatures_retained"),
           "top module carries the BIST mode pins and retained result outputs");
    std::size_t controller_instances = 0;
    std::size_t collar_instances = 0;
    for (const db::Instance& instance : design.instances) {
        if (instance.module == "sram_bist_controller") {
            ++controller_instances;
        }
        if (instance.module == "sram_a" || instance.module == "sram_b") {
            if (instance.connections.find("bist_ctrl_en") != instance.connections.end() &&
                instance.connections.find("bist_en") != instance.connections.end() &&
                instance.connections.find("bist_mem_rdata") != instance.connections.end()) {
                ++collar_instances;
            }
        }
    }
    expect(controller_instances == 1, "netlist has one shared controller instance");
    expect(collar_instances == 41, "every SRAM instance is connected through a collar");

    const db::Module* macro_a = db::find_module(design, "sram_a");
    std::size_t macro_muxes = 0;
    bool has_memory_gate = false;
    if (macro_a != nullptr) {
        for (const db::Gate& gate : macro_a->gates) {
            if (gate.type == db::GateType::Mux2) {
                ++macro_muxes;
            }
            if (gate.type == db::GateType::Memory) {
                has_memory_gate = true;
            }
        }
    }
    expect(has_memory_gate && macro_muxes >= 5,
           "macro module has collar muxes around the MEMORY gate");
    std::size_t retained_dffs = 0;
    if (top != nullptr) {
        for (const db::Gate& gate : top->gates) {
            if (gate.type == db::GateType::Dff &&
                gate.name.find("bist_done_retained_ff_") != std::string::npos) {
                ++retained_dffs;
            }
        }
    }
    expect(retained_dffs == 41, "top module has one retained result flop per instance");
    const db::Module* controller_module = db::find_module(design, "sram_bist_controller");
    std::size_t controller_dffs = 0;
    std::size_t controller_comb = 0;
    bool has_controller_blackbox = false;
    if (controller_module != nullptr) {
        for (const db::Gate& gate : controller_module->gates) {
            if (gate.type == db::GateType::Blackbox) {
                has_controller_blackbox = true;
            }
            if (gate.type == db::GateType::Dff) {
                ++controller_dffs;
            } else if (gate.type != db::GateType::Tie0 && gate.type != db::GateType::Tie1) {
                ++controller_comb;
            }
        }
    }
    expect(controller_module != nullptr && !controller_module->gates.empty() &&
               !has_controller_blackbox && controller_dffs >= 6 && controller_comb >= 20,
           "inserted controller is a primitive-gate netlist without BLACKBOX cells");
    expect(controller_module != nullptr && controller_module->port_widths.count("mem_addr") != 0 &&
               controller_module->port_widths.at("mem_addr") == 2 &&
               controller_module->port_widths.count("mem_wdata") != 0 &&
               controller_module->port_widths.at("mem_wdata") == 4 &&
               controller_module->port_widths.count("mem_rdata") != 0 &&
               controller_module->port_widths.at("mem_rdata") == 4 &&
               controller_module->port_widths.count("signature") != 0 &&
               controller_module->port_widths.at("signature") == 4,
           "controller ports carry bus-width metadata");
    expect(macro_a != nullptr && macro_a->port_widths.count("bist_ctrl_addr") != 0 &&
               macro_a->port_widths.at("bist_ctrl_addr") == 2 &&
               macro_a->port_widths.count("bist_ctrl_wdata") != 0 &&
               macro_a->port_widths.at("bist_ctrl_wdata") == 4,
           "macro collar BIST ports carry bus-width metadata");
    const std::string inserted_report =
        bist::design_bist_report_json(inserted.rtl, inserted.database);
    expect(contains(inserted_report, "\"controller_implementation\":\"primitive_gates\"") &&
               contains(inserted_report, "\"controller_gate_netlist\":true") &&
               contains(inserted_report, "\"port_width_metadata\":true") &&
               !contains(inserted_report, "blackbox_placeholder"),
           "inserted netlist report records the primitive-gate controller and port widths");

    // The original SRAM instance paths and metadata remain visible to planning
    // and verification after insertion.
    const bist::DesignBistPlan plan =
        bist::plan_design_bist(inserted.database, bist::march_c_minus());
    expect(plan.ok && plan.instances.size() == 41,
           "inserted design still plans all 41 SRAM instances");
    bool paths_match = plan.instances.size() == 41;
    for (std::size_t index = 0; index < plan.instances.size(); ++index) {
        paths_match =
            paths_match &&
            plan.instances[index].path ==
                bist::plan_design_bist(source, bist::march_c_minus()).instances[index].path;
    }
    expect(paths_match, "insertion preserves every SRAM instance path");
    bist::BistVerificationOptions options;
    const bist::BistVerificationReport verify = bist::verify_bist_design(plan, options);
    expect(verify.ok && verify.coverage_met && verify.detected == verify.injected,
           "verification still passes on the inserted design");

    const bist::BistNetlistInsertResult again = bist::insert_bist_netlist(inserted.database);
    expect(!again.ok && !again.errors.empty(), "a second insertion is refused");

    // Simulate the updated netlist through the functional bypass: with bist_en
    // low the collar selects the functional pins and the functional read data.
    sim::MemorySimulator simulator;
    const db::Status created = sim::MemorySimulator::create(inserted.database, simulator);
    expect(created.ok(), "memory simulator creates from the inserted netlist");
    if (!created.ok()) {
        std::cerr << "  " << created.message() << std::endl;
        return;
    }
    expect(simulator.model_count() == 41, "inserted netlist keeps 41 memory models");
    const db::NetId clk = net_named(inserted.database, "clk");
    const db::NetId en = net_named(inserted.database, "en");
    const db::NetId we = net_named(inserted.database, "we");
    const db::NetId addr = net_named(inserted.database, "addr");
    const db::NetId wdata = net_named(inserted.database, "wdata");
    const db::NetId bist_en = net_named(inserted.database, "bist_en");
    const db::NetId rdata0 = net_named(inserted.database, "u_mem_0_rdata");
    expect(clk != db::kInvalidId && en != db::kInvalidId && we != db::kInvalidId &&
               addr != db::kInvalidId && wdata != db::kInvalidId && bist_en != db::kInvalidId &&
               rdata0 != db::kInvalidId,
           "inserted netlist exposes the functional and BIST nets");
    if (clk == db::kInvalidId || en == db::kInvalidId || we == db::kInvalidId ||
        addr == db::kInvalidId || wdata == db::kInvalidId || bist_en == db::kInvalidId ||
        rdata0 == db::kInvalidId) {
        return;
    }
    std::vector<sim::Logic4> values(inserted.database.flat().net_count(), sim::Logic4::Zero);
    values[bist_en] = sim::Logic4::Zero;
    values[en] = sim::Logic4::One;
    values[we] = sim::Logic4::One;
    values[addr] = sim::Logic4::One;
    values[wdata] = sim::Logic4::One;
    expect(simulator.evaluate_clocked(values).ok(), "inserted netlist clock-low step evaluates");
    values[clk] = sim::Logic4::One;
    expect(simulator.evaluate_clocked(values).ok(), "inserted netlist clock-high step evaluates");
    std::vector<std::uint8_t> bits;
    simulator.model_for_instance("u_mem_0")->read(1, bits);
    expect(!bits.empty() && bits[0] == 1, "functional write reaches the collared SRAM instance");
    values[clk] = sim::Logic4::Zero;
    values[we] = sim::Logic4::Zero;
    expect(simulator.evaluate_clocked(values).ok(), "inserted netlist read setup evaluates");
    values[clk] = sim::Logic4::One;
    expect(simulator.evaluate_clocked(values).ok(), "inserted netlist read capture evaluates");
    expect(values[rdata0] == sim::Logic4::One,
           "functional read data bypasses the collar to the instance output");
}

void test_clocked_memory_simulation() {
    db::Design design;
    design.top = "top";
    db::Module top;
    top.name = design.top;
    top.inputs = {"clk", "en_0", "we_0", "addr_0", "wdata_0", "en_1", "we_1", "addr_1", "wdata_1"};
    top.outputs = {"rdata_0", "rdata_1"};
    design.modules.push_back(top);

    db::Module macro;
    macro.name = "sram_a";
    macro.inputs = {"clk", "en", "we", "addr", "wdata"};
    macro.outputs = {"rdata"};
    db::Gate gate;
    gate.type = db::GateType::Blackbox;
    gate.name = "g_sram";
    gate.fanins = {"clk", "en", "we", "addr", "wdata"};
    gate.out = "rdata";
    macro.gates = {gate};
    design.modules.push_back(macro);
    for (int index = 0; index < 2; ++index) {
        db::Instance instance;
        instance.path = "u_mem_" + std::to_string(index);
        instance.module = "sram_a";
        const std::string suffix = "_" + std::to_string(index);
        instance.connections = {{"clk", "clk"},
                                {"en", "en" + suffix},
                                {"we", "we" + suffix},
                                {"addr", "addr" + suffix},
                                {"wdata", "wdata" + suffix},
                                {"rdata", "rdata" + suffix}};
        design.instances.push_back(instance);
    }
    db::DesignDb database;
    database.design() = std::move(design);
    expect(database.flatten().ok(), "clocked fixture flattens");
    const bist::MacroIntakeResult parsed =
        bist::parse_macro("{\"name\":\"sram_a\",\"address_bits\":2,\"data_bits\":4}");
    expect(parsed.ok && bist::attach_memory(database, parsed.macro).ok,
           "clocked fixture macro attaches");

    sim::MemorySimulator simulator;
    const db::Status created = sim::MemorySimulator::create(database, simulator);
    expect(created.ok(), "multi-instance memory simulator creates");
    if (!created.ok()) {
        std::cerr << "  " << created.message() << std::endl;
        return;
    }
    expect(simulator.model_count() == 2 && simulator.memory_gate_count() == 2,
           "two instances of one macro get two independent models");
    expect(simulator.model_for_instance("u_mem_0") != nullptr &&
               simulator.model_for_instance("u_mem_1") != nullptr &&
               simulator.model_for_instance("u_mem_0") != simulator.model_for_instance("u_mem_1"),
           "models are selected per instance path");

    const db::NetId clk = net_named(database, "clk");
    const db::NetId en0 = net_named(database, "en_0");
    const db::NetId we0 = net_named(database, "we_0");
    const db::NetId addr0 = net_named(database, "addr_0");
    const db::NetId wdata0 = net_named(database, "wdata_0");
    const db::NetId rdata0 = net_named(database, "rdata_0");
    const db::NetId en1 = net_named(database, "en_1");
    const db::NetId we1 = net_named(database, "we_1");
    const db::NetId addr1 = net_named(database, "addr_1");
    const db::NetId rdata1 = net_named(database, "rdata_1");
    std::vector<sim::Logic4> values(database.flat().net_count(), sim::Logic4::Zero);
    values[clk] = sim::Logic4::Zero;
    values[en0] = sim::Logic4::One;
    values[we0] = sim::Logic4::One;
    values[addr0] = sim::Logic4::One;  // scalar port bit 0 selects word 1
    values[wdata0] = sim::Logic4::One;
    values[en1] = sim::Logic4::One;
    values[we1] = sim::Logic4::One;
    values[addr1] = sim::Logic4::One;
    expect(simulator.evaluate_clocked(values).ok(), "clock low step evaluates");
    std::vector<std::uint8_t> bits;
    simulator.model_for_instance("u_mem_0")->read(1, bits);
    expect(bits[0] == 0, "no write happens while the clock is low");

    values[clk] = sim::Logic4::One;
    expect(simulator.evaluate_clocked(values).ok(), "rising edge step evaluates");
    simulator.model_for_instance("u_mem_0")->read(1, bits);
    expect(bits[0] == 1, "rising edge writes the selected macro instance");
    simulator.model_for_instance("u_mem_1")->read(1, bits);
    expect(bits[0] == 0, "the other instance is independent");

    // Read via synchronous capture: request at one rising edge, data on output.
    values[clk] = sim::Logic4::Zero;
    values[we0] = sim::Logic4::Zero;
    values[addr0] = sim::Logic4::One;
    expect(simulator.evaluate_clocked(values).ok(), "read setup step evaluates");
    values[clk] = sim::Logic4::One;
    expect(simulator.evaluate_clocked(values).ok(), "read capture edge evaluates");
    expect(values[rdata0] == sim::Logic4::One, "clocked read drives the captured data");
    values[clk] = sim::Logic4::Zero;
    values[we0] = sim::Logic4::One;
    values[wdata0] = sim::Logic4::Zero;
    expect(simulator.evaluate_clocked(values).ok(), "write-off setup step evaluates");
    simulator.model_for_instance("u_mem_0")->read(1, bits);
    expect(bits[0] == 1, "write waits for the next rising edge");
    expect(values[rdata0] == sim::Logic4::One, "read data is held between clock edges");
    (void)rdata1;
    (void)we1;
    (void)addr1;
    (void)en1;
}

}  // namespace

int main() {
    test_repair();
    test_integration();
    test_design_run_and_verification();
    test_netlist_insertion();
    test_clocked_memory_simulation();
    if (failures == 0) {
        std::cout << "bist_extensions: all tests passed\n";
        return 0;
    }
    std::cerr << failures << " test(s) failed\n";
    return 1;
}
