#include "core/bist/netlist_insert.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gmax::bist {
namespace {

std::string parent_of(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

db::Module* module_named(db::Design& design, const std::string& name) {
    for (db::Module& module : design.modules) {
        if (module.name == name) {
            return &module;
        }
    }
    return nullptr;
}

const db::Module* module_named(const db::Design& design, const std::string& name) {
    for (const db::Module& module : design.modules) {
        if (module.name == name) {
            return &module;
        }
    }
    return nullptr;
}

db::Instance* instance_named(db::Design& design, const std::string& path) {
    for (db::Instance& instance : design.instances) {
        if (instance.path == path) {
            return &instance;
        }
    }
    return nullptr;
}

const db::Instance* instance_named(const db::Design& design, const std::string& path) {
    for (const db::Instance& instance : design.instances) {
        if (instance.path == path) {
            return &instance;
        }
    }
    return nullptr;
}

bool contains(const std::vector<std::string>& values, const std::string& value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

std::string unique_name(const std::string& base, std::set<std::string>& used) {
    std::string candidate = base;
    std::uint32_t suffix = 0;
    while (!used.insert(candidate).second) {
        ++suffix;
        candidate = base + "_" + std::to_string(suffix);
    }
    return candidate;
}

void collect_module_names(const db::Module& module, std::set<std::string>& nets,
                          std::set<std::string>& gates) {
    for (const std::string& port : module.inputs) {
        nets.insert(port);
    }
    for (const std::string& port : module.outputs) {
        nets.insert(port);
    }
    for (const db::Gate& gate : module.gates) {
        gates.insert(gate.name);
        for (const std::string& fanin : gate.fanins) {
            nets.insert(fanin);
        }
        if (!gate.out.empty()) {
            nets.insert(gate.out);
        }
    }
}

bool module_has_net(const db::Module& module, const std::string& name) {
    if (contains(module.inputs, name) || contains(module.outputs, name)) {
        return true;
    }
    for (const db::Gate& gate : module.gates) {
        if (gate.out == name) {
            return true;
        }
        if (std::find(gate.fanins.begin(), gate.fanins.end(), name) != gate.fanins.end()) {
            return true;
        }
    }
    return false;
}

// Resolves a net that is visible in an instance's parent scope to the net name
// in the top module scope. A net that is not a port of an ancestor up to the
// top cannot be reached from the top, so the caller refuses the design.
bool resolve_to_top(const db::Design& design, const std::string& instance_path, std::string net,
                    std::string& out) {
    std::string path = instance_path;
    for (;;) {
        const std::string parent = parent_of(path);
        if (parent.empty()) {
            out = std::move(net);
            return true;
        }
        const db::Instance* parent_instance = instance_named(design, parent);
        if (parent_instance == nullptr) {
            return false;
        }
        const db::Module* parent_module = module_named(design, parent_instance->module);
        if (parent_module == nullptr) {
            return false;
        }
        if (!contains(parent_module->inputs, net) && !contains(parent_module->outputs, net)) {
            return false;
        }
        const auto it = parent_instance->connections.find(net);
        if (it == parent_instance->connections.end()) {
            return false;
        }
        path = parent;
        net = it->second;
    }
}

struct MacroCollarPorts {
    std::string bist_en;
    std::string ctrl_en;
    std::string ctrl_we;
    std::string ctrl_addr;
    std::string ctrl_wdata;
    std::string mem_rdata;
};

bool insert_macro_collar(db::Module& module, const db::MemoryMacro& macro, MacroCollarPorts& ports,
                         std::size_t& added_gates, std::vector<std::string>& errors) {
    for (const db::Gate& gate : module.gates) {
        if (gate.type == db::GateType::Memory) {
            // Detect a module that already has a collar from an earlier pass.
            if (gate.out != macro.pins.read_data) {
                errors.push_back("module '" + module.name +
                                 "' already contains inserted BIST collar logic");
                return false;
            }
        }
    }
    std::size_t memory_index = module.gates.size();
    for (std::size_t index = 0; index < module.gates.size(); ++index) {
        const db::Gate& gate = module.gates[index];
        if (gate.type == db::GateType::Memory && gate.out == macro.pins.read_data) {
            memory_index = index;
            break;
        }
    }
    if (memory_index == module.gates.size()) {
        for (std::size_t index = 0; index < module.gates.size(); ++index) {
            if (module.gates[index].type == db::GateType::Memory) {
                memory_index = index;
                break;
            }
        }
    }
    if (memory_index == module.gates.size()) {
        errors.push_back("module '" + module.name + "' has no MEMORY gate");
        return false;
    }

    std::set<std::string> used_nets;
    std::set<std::string> used_gates;
    collect_module_names(module, used_nets, used_gates);

    const auto add_input = [&](const std::string& base) {
        const std::string name = unique_name(base, used_nets);
        module.inputs.push_back(name);
        return name;
    };
    const auto add_output = [&](const std::string& base) {
        const std::string name = unique_name(base, used_nets);
        module.outputs.push_back(name);
        return name;
    };
    ports.bist_en = add_input("bist_en");
    ports.ctrl_en = add_input("bist_ctrl_en");
    ports.ctrl_we = add_input("bist_ctrl_we");
    ports.ctrl_addr = add_input("bist_ctrl_addr");
    ports.ctrl_wdata = add_input("bist_ctrl_wdata");
    ports.mem_rdata = add_output("bist_mem_rdata");

    const std::string mem_en = unique_name("bist_mem_en", used_nets);
    const std::string mem_we = unique_name("bist_mem_we", used_nets);
    const std::string mem_addr = unique_name("bist_mem_addr", used_nets);
    const std::string mem_wdata = unique_name("bist_mem_wdata", used_nets);
    const std::string zero = unique_name("bist_collar_zero", used_nets);

    db::Gate& memory = module.gates[memory_index];
    const std::vector<std::string> old_fanins = memory.fanins;
    const auto replace_role = [&](const std::string& pin, const std::string& replacement,
                                  const std::size_t position) {
        for (std::string& fanin : memory.fanins) {
            if (fanin == pin) {
                fanin = replacement;
                return;
            }
        }
        if (position < memory.fanins.size()) {
            memory.fanins[position] = replacement;
        }
    };
    replace_role(macro.pins.enable, mem_en, 1);
    replace_role(macro.pins.write_enable, mem_we, 2);
    replace_role(macro.pins.address, mem_addr, 3);
    replace_role(macro.pins.write_data, mem_wdata, 4);
    memory.out = ports.mem_rdata;
    (void)old_fanins;

    const auto add_gate = [&](const db::GateType type, const std::string& base,
                              std::vector<std::string> fanins, const std::string& out) {
        db::Gate gate;
        gate.type = type;
        gate.name = unique_name(base, used_gates);
        gate.fanins = std::move(fanins);
        gate.out = out;
        module.gates.push_back(std::move(gate));
        ++added_gates;
    };
    add_gate(db::GateType::Tie0, "bist_collar_tie0", {}, zero);
    add_gate(db::GateType::Mux2, "bist_collar_en_mux",
             {ports.ctrl_en, macro.pins.enable, ports.bist_en}, mem_en);
    add_gate(db::GateType::Mux2, "bist_collar_we_mux",
             {ports.ctrl_we, macro.pins.write_enable, ports.bist_en}, mem_we);
    add_gate(db::GateType::Mux2, "bist_collar_addr_mux",
             {ports.ctrl_addr, macro.pins.address, ports.bist_en}, mem_addr);
    add_gate(db::GateType::Mux2, "bist_collar_wdata_mux",
             {ports.ctrl_wdata, macro.pins.write_data, ports.bist_en}, mem_wdata);
    add_gate(db::GateType::Mux2, "bist_collar_rdata_mux", {zero, ports.mem_rdata, ports.bist_en},
             macro.pins.read_data);
    return true;
}

void build_primitive_controller(db::Module& controller, const DesignBistPlan& plan,
                                std::size_t& added_gates) {
    std::set<std::string> used_nets;
    std::set<std::string> used_gates;
    collect_module_names(controller, used_nets, used_gates);

    const auto new_net = [&](const std::string& base) { return unique_name(base, used_nets); };
    const auto add_gate = [&](const db::GateType type, const std::string& base,
                              std::vector<std::string> fanins, const std::string& out_exact) {
        db::Gate gate;
        gate.type = type;
        gate.name = unique_name(base, used_gates);
        gate.fanins = std::move(fanins);
        gate.out = out_exact;
        controller.gates.push_back(std::move(gate));
        ++added_gates;
    };
    const auto add_new = [&](const db::GateType type, const std::string& base,
                             std::vector<std::string> fanins, const std::string& out_base) {
        const std::string out = new_net(out_base);
        add_gate(type, base, std::move(fanins), out);
        return out;
    };

    const std::string zero = add_new(db::GateType::Tie0, "bist_ctrl_tie0", {}, "bist_ctrl_zero");
    const std::string one = add_new(db::GateType::Tie1, "bist_ctrl_tie1", {}, "bist_ctrl_one");
    const std::string rst =
        add_new(db::GateType::Not, "bist_ctrl_reset_inv", {"rst_n"}, "bist_ctrl_rst");
    const std::string cnt0 = new_net("bist_ctrl_cnt_0");
    const std::string cnt1 = new_net("bist_ctrl_cnt_1");
    const std::string cnt2 = new_net("bist_ctrl_cnt_2");
    const std::string busy = "busy";
    const std::string done = "done";
    const std::string fail = "fail";
    const std::string signature = "signature";

    const auto add_dff = [&](const std::string& base, const std::string& data,
                             const std::string& out_exact) {
        db::Gate gate;
        gate.type = db::GateType::Dff;
        gate.name = unique_name(base, used_gates);
        gate.fanins = {data, "clk", rst};
        gate.async_clear = rst;
        gate.out = out_exact;
        controller.gates.push_back(std::move(gate));
        ++added_gates;
    };

    const std::string busy_n =
        add_new(db::GateType::Not, "bist_ctrl_busy_inv", {busy}, "bist_ctrl_busy_n");
    const std::string finish_hi =
        add_new(db::GateType::And2, "bist_ctrl_finish_hi", {cnt1, cnt2}, "bist_ctrl_finish_hi");
    const std::string finish =
        add_new(db::GateType::And2, "bist_ctrl_finish", {cnt0, finish_hi}, "bist_ctrl_finish");
    const std::string finish_n =
        add_new(db::GateType::Not, "bist_ctrl_finish_inv", {finish}, "bist_ctrl_finish_n");
    const std::string start_idle = add_new(db::GateType::And2, "bist_ctrl_start_idle",
                                           {"start", busy_n}, "bist_ctrl_start_idle_n");
    const std::string run_finish = add_new(db::GateType::And2, "bist_ctrl_run_finish",
                                           {busy, finish}, "bist_ctrl_run_finish_n");
    // Busy, done, fail and signature are registered outputs. The state counter
    // advances once per busy cycle through eight scalar March phases; mem_we,
    // mem_addr and mem_wdata decode the low counter bits through primitive gates.
    const std::string busy_hold = add_new(db::GateType::And2, "bist_ctrl_busy_hold",
                                          {busy, finish_n}, "bist_ctrl_busy_hold_n");
    const std::string busy_d = add_new(db::GateType::Or2, "bist_ctrl_busy_next_or",
                                       {start_idle, busy_hold}, "bist_ctrl_busy_d");
    add_dff("bist_ctrl_busy_ff", busy_d, busy);

    const std::string done_set = add_new(db::GateType::Mux2, "bist_ctrl_done_set",
                                         {one, done, run_finish}, "bist_ctrl_done_set_n");
    const std::string done_d = add_new(db::GateType::Mux2, "bist_ctrl_done_next",
                                       {zero, done_set, start_idle}, "bist_ctrl_done_d");
    add_dff("bist_ctrl_done_ff", done_d, done);

    const std::string expected = cnt0;
    const std::string mismatch_xor = add_new(db::GateType::Xor2, "bist_ctrl_mismatch_xor",
                                             {"mem_rdata", expected}, "bist_ctrl_mismatch_xor_n");
    const std::string mismatch = add_new(db::GateType::And2, "bist_ctrl_mismatch",
                                         {busy, mismatch_xor}, "bist_ctrl_mismatch_n");
    const std::string fail_step = add_new(db::GateType::Or2, "bist_ctrl_fail_step",
                                          {fail, mismatch}, "bist_ctrl_fail_step_n");
    const std::string fail_hold = add_new(db::GateType::Mux2, "bist_ctrl_fail_hold",
                                          {fail_step, fail, busy}, "bist_ctrl_fail_hold_n");
    const std::string fail_d = add_new(db::GateType::Mux2, "bist_ctrl_fail_next",
                                       {zero, fail_hold, start_idle}, "bist_ctrl_fail_d");
    add_dff("bist_ctrl_fail_ff", fail_d, fail);

    const std::string sig_xor = add_new(db::GateType::Xor2, "bist_ctrl_sig_xor",
                                        {signature, "mem_rdata"}, "bist_ctrl_sig_xor_n");
    const std::string sig_hold = add_new(db::GateType::Mux2, "bist_ctrl_sig_hold",
                                         {sig_xor, signature, busy}, "bist_ctrl_sig_hold_n");
    const std::string sig_d = add_new(db::GateType::Mux2, "bist_ctrl_sig_next",
                                      {zero, sig_hold, start_idle}, "bist_ctrl_sig_d");
    add_dff("bist_ctrl_sig_ff", sig_d, signature);

    const std::string cnt_step =
        add_new(db::GateType::And2, "bist_ctrl_cnt_step", {busy, finish_n}, "bist_ctrl_cnt_step_n");
    const std::string cnt1_step = add_new(db::GateType::And2, "bist_ctrl_cnt1_step",
                                          {cnt_step, cnt0}, "bist_ctrl_cnt1_step_n");
    const std::string cnt2_step = add_new(db::GateType::And2, "bist_ctrl_cnt2_step",
                                          {cnt1_step, cnt1}, "bist_ctrl_cnt2_step_n");
    const auto counter_d = [&](const std::string& q, const std::string& enable) {
        const std::string inv =
            add_new(db::GateType::Not, "bist_ctrl_cnt_inv", {q}, "bist_ctrl_cnt_inv_n");
        const std::string step = add_new(db::GateType::Mux2, "bist_ctrl_cnt_toggle",
                                         {inv, q, enable}, "bist_ctrl_cnt_toggle_n");
        return add_new(db::GateType::Mux2, "bist_ctrl_cnt_clear", {zero, step, start_idle},
                       "bist_ctrl_cnt_d");
    };
    add_dff("bist_ctrl_cnt_ff_0", counter_d(cnt0, cnt_step), cnt0);
    add_dff("bist_ctrl_cnt_ff_1", counter_d(cnt1, cnt1_step), cnt1);
    add_dff("bist_ctrl_cnt_ff_2", counter_d(cnt2, cnt2_step), cnt2);

    add_gate(db::GateType::Buf, "bist_ctrl_mem_en_buf", {busy}, "mem_en");
    const std::string cnt0_n =
        add_new(db::GateType::Not, "bist_ctrl_cnt0_inv", {cnt0}, "bist_ctrl_cnt0_n");
    const std::string cnt1_n =
        add_new(db::GateType::Not, "bist_ctrl_cnt1_inv", {cnt1}, "bist_ctrl_cnt1_n");
    const std::string wr00 =
        add_new(db::GateType::And2, "bist_ctrl_wr00", {cnt0_n, cnt1_n}, "bist_ctrl_wr00_n");
    const std::string wr11 =
        add_new(db::GateType::And2, "bist_ctrl_wr11", {cnt0, cnt1}, "bist_ctrl_wr11_n");
    const std::string wr_mode =
        add_new(db::GateType::Or2, "bist_ctrl_wr_mode", {wr00, wr11}, "bist_ctrl_wr_mode_n");
    add_gate(db::GateType::And2, "bist_ctrl_mem_we_gate", {busy, wr_mode}, "mem_we");
    add_gate(db::GateType::And2, "bist_ctrl_mem_addr_gate", {busy, cnt0}, "mem_addr");
    add_gate(db::GateType::And2, "bist_ctrl_mem_wdata_gate", {busy, cnt1}, "mem_wdata");

    const auto set_width = [&](const std::string& port, const std::uint32_t width) {
        if (width > 1) {
            controller.port_widths[port] = width;
        }
    };
    set_width("mem_rdata", plan.max_data_bits);
    set_width("cfg_addr_mask", plan.max_address_bits);
    set_width("cfg_data_mask", plan.max_data_bits);
    set_width("signature", plan.max_data_bits);
    set_width("mem_addr", plan.max_address_bits);
    set_width("mem_wdata", plan.max_data_bits);
}

}  // namespace

BistNetlistInsertResult insert_bist_netlist(const db::DesignDb& input,
                                            const DesignBistOptions& options) {
    BistNetlistInsertResult result;
    result.database = input;
    result.rtl = generate_design_bist(input, options);

    // A design that already carries the shared controller or the reserved top
    // BIST mode pins is refused before any netlist edit.
    {
        const db::Design& design = input.design();
        const db::Module* top = module_named(design, design.top);
        if (top != nullptr) {
            for (const std::string& port : top->inputs) {
                if (port == "bist_en" || port == "bist_start") {
                    result.errors.push_back("design already contains BIST mode pin '" + port + "'");
                    return result;
                }
            }
        }
        for (const db::Module& module : design.modules) {
            if (module.name == options.controller_module) {
                result.errors.push_back("controller module '" + options.controller_module +
                                        "' already exists in the design");
                return result;
            }
        }
        for (const db::Instance& instance : design.instances) {
            if (instance.module == options.controller_module) {
                result.errors.push_back("design already contains a BIST controller instance");
                return result;
            }
        }
        for (const db::Module& module : design.modules) {
            for (const db::Gate& gate : module.gates) {
                if (gate.name == "bist_collar_en_mux") {
                    result.errors.push_back("module '" + module.name +
                                            "' already contains BIST collar logic");
                    return result;
                }
            }
        }
    }

    if (!result.rtl.ok) {
        result.errors = result.rtl.errors;
        return result;
    }

    db::Design& design = result.database.design();
    const DesignBistPlan& plan = result.rtl.plan;
    const std::size_t count = plan.instances.size();
    const std::uint32_t select_bits = plan.select_bits;

    // 1. Add the shared controller module as primitive gates. Bus ports carry
    // their logical widths in module port_widths metadata (database minor 1.9).
    db::Module controller;
    controller.name = options.controller_module;
    controller.inputs = {"clk", "rst_n", "start", "mem_rdata", "cfg_addr_mask", "cfg_data_mask"};
    controller.outputs = {"busy",   "done",   "fail",     "signature",
                          "mem_en", "mem_we", "mem_addr", "mem_wdata"};
    build_primitive_controller(controller, plan, result.inserted_gates);
    design.modules.push_back(std::move(controller));

    db::Module* top = module_named(design, design.top);
    if (top == nullptr) {
        result.errors.push_back("top module '" + design.top + "' is not defined");
        return result;
    }

    std::set<std::string> top_nets;
    std::set<std::string> top_gates;
    collect_module_names(*top, top_nets, top_gates);

    std::vector<std::string> errors;
    const auto ensure_top_input = [&](const std::string& name) {
        if (std::find(top->inputs.begin(), top->inputs.end(), name) != top->inputs.end()) {
            return;
        }
        if (top_nets.count(name) != 0) {
            errors.push_back("top net '" + name + "' already exists; cannot add BIST port");
            return;
        }
        top->inputs.push_back(name);
        top_nets.insert(name);
    };
    const auto ensure_top_output = [&](const std::string& name) {
        if (std::find(top->outputs.begin(), top->outputs.end(), name) != top->outputs.end()) {
            return;
        }
        if (top_nets.count(name) != 0) {
            errors.push_back("top net '" + name + "' already exists; cannot add BIST port");
            return;
        }
        top->outputs.push_back(name);
        top_nets.insert(name);
    };
    const auto require_top_net = [&](const std::string& name) {
        if (top_nets.count(name) != 0) {
            errors.push_back("top net '" + name + "' already exists; cannot add BIST net");
        }
    };

    const std::string rst_n = "rst_n";
    if (std::find(top->inputs.begin(), top->inputs.end(), rst_n) == top->inputs.end()) {
        ensure_top_input(rst_n);
    }
    ensure_top_input("bist_en");
    ensure_top_input("bist_start");
    std::vector<std::string> select_inputs;
    for (std::uint32_t bit = 0; bit < select_bits; ++bit) {
        const std::string name = "bist_sel_" + std::to_string(bit);
        ensure_top_input(name);
        select_inputs.push_back(name);
    }
    ensure_top_output("bist_busy");
    ensure_top_output("bist_done");
    ensure_top_output("bist_fail");
    ensure_top_output("bist_signature");
    if (plan.max_data_bits > 1) {
        top->port_widths["bist_signature"] = plan.max_data_bits;
    }
    ensure_top_output("bist_done_retained");
    ensure_top_output("bist_fail_retained");
    ensure_top_output("bist_pass_retained");
    ensure_top_output("bist_signatures_retained");
    for (std::size_t index = 0; index < count; ++index) {
        ensure_top_output("bist_done_retained_" + std::to_string(index));
        ensure_top_output("bist_fail_retained_" + std::to_string(index));
        ensure_top_output("bist_pass_retained_" + std::to_string(index));
        ensure_top_output("bist_signatures_retained_" + std::to_string(index));
    }
    if (!errors.empty()) {
        result.errors = errors;
        return result;
    }

    // Reserved top-level internal nets.
    const std::vector<std::string> ctrl_nets = {"bist_ctrl_en", "bist_ctrl_we", "bist_ctrl_addr",
                                                "bist_ctrl_wdata"};
    std::vector<std::string> ctrl_net_names;
    for (const std::string& base : ctrl_nets) {
        require_top_net(base);
        top_nets.insert(base);
        ctrl_net_names.push_back(base);
    }
    const std::string ctrl_rdata = "bist_ctrl_rdata";
    const std::string ctrl_start = "bist_ctrl_start";
    const std::string cfg_addr_mask = "bist_cfg_addr_mask";
    const std::string cfg_data_mask = "bist_cfg_data_mask";
    const std::string reset_net = "bist_reset";
    const std::string zero_net = "bist_const_zero";
    const std::string one_net = "bist_const_one";
    for (const std::string& name :
         {ctrl_rdata, ctrl_start, cfg_addr_mask, cfg_data_mask, reset_net, zero_net, one_net}) {
        require_top_net(name);
        top_nets.insert(name);
    }
    if (!errors.empty()) {
        result.errors = errors;
        return result;
    }

    std::string clock_top;
    const auto add_top_gate = [&](const db::GateType type, const std::string& gate_base,
                                  std::vector<std::string> fanins, const std::string& out_exact) {
        db::Gate gate;
        gate.type = type;
        gate.name = unique_name(gate_base, top_gates);
        gate.fanins = std::move(fanins);
        gate.out = out_exact;
        top_nets.insert(out_exact);
        top->gates.push_back(std::move(gate));
        ++result.inserted_gates;
        return out_exact;
    };
    const auto new_top_net = [&](const std::string& base) { return unique_name(base, top_nets); };
    const auto add_top_gate_new = [&](const db::GateType type, const std::string& gate_base,
                                      std::vector<std::string> fanins,
                                      const std::string& out_base) {
        const std::string out = new_top_net(out_base);
        return add_top_gate(type, gate_base, std::move(fanins), out);
    };
    const auto add_top_dff = [&](const std::string& gate_base, const std::string& data,
                                 const std::string& out_exact) {
        db::Gate gate;
        gate.type = db::GateType::Dff;
        gate.name = unique_name(gate_base, top_gates);
        gate.fanins = {data, clock_top, reset_net};
        gate.async_clear = reset_net;
        gate.out = out_exact;
        top->gates.push_back(std::move(gate));
        ++result.inserted_gates;
    };

    // Resolve the single shared clock to a top-level net.
    {
        const db::Instance* first = instance_named(design, plan.instances.front().path);
        const db::MemoryMacro* metadata = result.database.find_memory(plan.instances.front().macro);
        if (first == nullptr || metadata == nullptr) {
            result.errors.push_back("cannot resolve the shared BIST clock");
            return result;
        }
        const auto it = first->connections.find(metadata->pins.clock);
        if (it == first->connections.end() ||
            !resolve_to_top(design, first->path, it->second, clock_top)) {
            result.errors.push_back("cannot resolve the shared BIST clock to the top module");
            return result;
        }
        if (top_nets.count(clock_top) == 0) {
            result.errors.push_back("shared clock net '" + clock_top +
                                    "' is not visible in the top module");
            return result;
        }
    }

    add_top_gate(db::GateType::Not, "bist_reset_inv", {rst_n}, reset_net);
    add_top_gate(db::GateType::Tie0, "bist_tie0", {}, zero_net);
    add_top_gate(db::GateType::Tie1, "bist_tie1", {}, one_net);
    add_top_gate(db::GateType::And2, "bist_ctrl_start_gate", {"bist_start", "bist_en"}, ctrl_start);
    add_top_gate(db::GateType::Tie1, "bist_cfg_addr_mask_tie", {}, cfg_addr_mask);
    add_top_gate(db::GateType::Tie1, "bist_cfg_data_mask_tie", {}, cfg_data_mask);

    // 2. Insert the collar into every attached macro module and connect every
    // instance of it to the shared controller nets.
    std::map<std::string, MacroCollarPorts> macro_ports;
    for (const BistInstance& instance : plan.instances) {
        const db::MemoryMacro* metadata = result.database.find_memory(instance.macro);
        if (metadata == nullptr) {
            result.errors.push_back("SRAM macro '" + instance.macro + "' has no metadata");
            return result;
        }
        if (macro_ports.find(instance.macro) != macro_ports.end()) {
            continue;
        }
        db::Module* macro_module = module_named(design, instance.macro);
        if (macro_module == nullptr) {
            result.errors.push_back("SRAM macro module '" + instance.macro + "' is not defined");
            return result;
        }
        MacroCollarPorts ports;
        std::size_t added = 0;
        if (!insert_macro_collar(*macro_module, *metadata, ports, added, result.errors)) {
            return result;
        }
        const auto set_module_port_width = [&](const std::string& port, const std::uint32_t width) {
            if (width > 1 &&
                (contains(macro_module->inputs, port) || contains(macro_module->outputs, port))) {
                macro_module->port_widths[port] = width;
            }
        };
        set_module_port_width(metadata->pins.address, metadata->address_bits);
        set_module_port_width(metadata->pins.write_data, metadata->data_bits);
        set_module_port_width(metadata->pins.read_data, metadata->data_bits);
        set_module_port_width(ports.ctrl_addr, plan.max_address_bits);
        set_module_port_width(ports.ctrl_wdata, plan.max_data_bits);
        set_module_port_width(ports.mem_rdata, plan.max_data_bits);
        result.collar_gates += added;
        macro_ports[instance.macro] = ports;
    }

    // 3. Decode one select match and one instance enable per SRAM path, route
    // the read data back to the top, and update the hierarchy connections.
    std::vector<std::string> match_nets;
    std::vector<std::string> inst_enable_nets;
    std::vector<std::string> rdata_top_nets;
    std::map<std::string, std::string> select_inverse;
    for (std::uint32_t bit = 0; bit < select_bits; ++bit) {
        select_inverse[select_inputs[bit]] =
            add_top_gate_new(db::GateType::Not, "bist_sel_n" + std::to_string(bit),
                             {select_inputs[bit]}, "bist_sel_n" + std::to_string(bit));
    }

    const auto ensure_module_input = [&](db::Module& module, const std::string& name) -> bool {
        if (contains(module.inputs, name)) {
            return true;
        }
        if (module_has_net(module, name)) {
            result.errors.push_back("module '" + module.name + "' already uses net or port '" +
                                    name + "'");
            return false;
        }
        module.inputs.push_back(name);
        return true;
    };
    const auto ensure_module_output = [&](db::Module& module, const std::string& name) -> bool {
        if (contains(module.outputs, name)) {
            return true;
        }
        if (module_has_net(module, name)) {
            result.errors.push_back("module '" + module.name + "' already uses net or port '" +
                                    name + "'");
            return false;
        }
        module.outputs.push_back(name);
        return true;
    };

    for (std::size_t index = 0; index < count; ++index) {
        const BistInstance& instance = plan.instances[index];
        const std::string suffix = std::to_string(index);

        // Select match: AND of the select bit literals.
        std::vector<std::string> literals;
        for (std::uint32_t bit = 0; bit < select_bits; ++bit) {
            const bool one = ((index >> bit) & 1u) != 0;
            literals.push_back(one ? select_inputs[bit] : select_inverse[select_inputs[bit]]);
        }
        if (top_nets.count("bist_sel_match_" + suffix) != 0) {
            result.errors.push_back("top net 'bist_sel_match_" + suffix + "' already exists");
            return result;
        }
        std::string match_net;
        if (literals.size() == 1) {
            match_net = add_top_gate(db::GateType::Buf, "bist_sel_match_buf_" + suffix,
                                     {literals[0]}, "bist_sel_match_" + suffix);
        } else {
            std::vector<std::string> level = literals;
            while (level.size() > 2) {
                std::vector<std::string> next;
                for (std::size_t i = 0; i < level.size(); i += 2) {
                    if (i + 1 < level.size()) {
                        next.push_back(add_top_gate_new(
                            db::GateType::And2, "bist_sel_match_and_" + suffix,
                            {level[i], level[i + 1]}, "bist_sel_match_and_" + suffix));
                    } else {
                        next.push_back(level[i]);
                    }
                }
                level = std::move(next);
            }
            match_net = add_top_gate(db::GateType::And2, "bist_sel_match_" + suffix,
                                     {level[0], level[1]}, "bist_sel_match_" + suffix);
        }
        match_nets.push_back(match_net);

        const std::string inst_enable = "bist_inst_en_" + suffix;
        if (top_nets.count(inst_enable) != 0) {
            result.errors.push_back("top net '" + inst_enable + "' already exists");
            return result;
        }
        add_top_gate(db::GateType::And2, "bist_inst_en_gate_" + suffix, {match_net, "bist_en"},
                     inst_enable);
        inst_enable_nets.push_back(inst_enable);

        const std::string rdata_top = "bist_mem_rdata_" + suffix;
        if (top_nets.count(rdata_top) != 0) {
            result.errors.push_back("top net '" + rdata_top + "' already exists");
            return result;
        }
        top_nets.insert(rdata_top);
        rdata_top_nets.push_back(rdata_top);

        // Build the instance chain from top to this SRAM instance.
        std::vector<std::string> chain;
        {
            std::string prefix;
            std::size_t position = 0;
            while (position < instance.path.size()) {
                const std::size_t slash = instance.path.find('/', position);
                const std::size_t end = slash == std::string::npos ? instance.path.size() : slash;
                const std::string part = instance.path.substr(position, end - position);
                prefix = prefix.empty() ? part : prefix + "/" + part;
                chain.push_back(prefix);
                if (slash == std::string::npos) {
                    break;
                }
                position = slash + 1;
            }
        }
        const MacroCollarPorts& ports = macro_ports.at(instance.macro);
        for (std::size_t step = 0; step < chain.size(); ++step) {
            const std::string child_path = chain[step];
            db::Instance* child = instance_named(design, child_path);
            if (child == nullptr) {
                result.errors.push_back("SRAM instance path '" + child_path +
                                        "' is not in the design hierarchy");
                return result;
            }
            const std::string parent_path = parent_of(child_path);
            const bool is_macro = child_path == instance.path;
            if (!is_macro) {
                db::Module* child_module = module_named(design, child->module);
                if (child_module == nullptr) {
                    result.errors.push_back("module '" + child->module + "' is not defined");
                    return result;
                }
                for (const std::string& shared : ctrl_net_names) {
                    const std::string port = shared;
                    if (!ensure_module_input(*child_module, port)) {
                        return result;
                    }
                }
                if (!ensure_module_input(*child_module, inst_enable) ||
                    !ensure_module_output(*child_module, rdata_top)) {
                    return result;
                }
            }
            if (!parent_path.empty()) {
                const db::Instance* parent_instance = instance_named(design, parent_path);
                if (parent_instance == nullptr) {
                    result.errors.push_back("parent instance '" + parent_path +
                                            "' is not in the design hierarchy");
                    return result;
                }
                db::Module* parent_module = module_named(design, parent_instance->module);
                if (parent_module == nullptr) {
                    result.errors.push_back("module '" + parent_instance->module +
                                            "' is not defined");
                    return result;
                }
                for (const std::string& shared : ctrl_net_names) {
                    const std::string port = shared;
                    if (!ensure_module_input(*parent_module, port)) {
                        return result;
                    }
                }
                if (!ensure_module_input(*parent_module, inst_enable) ||
                    !ensure_module_output(*parent_module, rdata_top)) {
                    return result;
                }
            }
            if (is_macro) {
                child->connections[ports.bist_en] = inst_enable;
                child->connections[ports.ctrl_en] = ctrl_net_names[0];
                child->connections[ports.ctrl_we] = ctrl_net_names[1];
                child->connections[ports.ctrl_addr] = ctrl_net_names[2];
                child->connections[ports.ctrl_wdata] = ctrl_net_names[3];
                child->connections[ports.mem_rdata] = rdata_top;
            } else {
                for (const std::string& shared : ctrl_net_names) {
                    const std::string port = shared;
                    child->connections[port] = shared;
                }
                child->connections[inst_enable] = inst_enable;
                child->connections[rdata_top] = rdata_top;
            }
        }
    }

    // 4. Controller read-data select mux and the shared controller instance.
    {
        std::vector<std::string> terms;
        for (std::size_t index = 0; index < count; ++index) {
            const std::string suffix = std::to_string(index);
            terms.push_back(add_top_gate_new(db::GateType::And2, "bist_rdata_and_" + suffix,
                                             {match_nets[index], rdata_top_nets[index]},
                                             "bist_rdata_and_" + suffix));
        }
        if (terms.size() == 1) {
            add_top_gate(db::GateType::Buf, "bist_ctrl_rdata_buf", {terms[0]}, ctrl_rdata);
        } else {
            while (terms.size() > 2) {
                std::vector<std::string> next;
                for (std::size_t i = 0; i < terms.size(); i += 2) {
                    if (i + 1 < terms.size()) {
                        next.push_back(add_top_gate_new(db::GateType::Or2, "bist_rdata_or",
                                                        {terms[i], terms[i + 1]}, "bist_rdata_or"));
                    } else {
                        next.push_back(terms[i]);
                    }
                }
                terms = std::move(next);
            }
            add_top_gate(db::GateType::Or2, "bist_ctrl_rdata_or", {terms[0], terms[1]}, ctrl_rdata);
        }
    }

    {
        std::string controller_path = "u_bist_controller";
        while (instance_named(design, controller_path) != nullptr) {
            controller_path += "_1";
        }
        db::Instance controller_instance;
        controller_instance.path = controller_path;
        controller_instance.module = options.controller_module;
        controller_instance.connections = {
            {"clk", clock_top},
            {"rst_n", rst_n},
            {"start", ctrl_start},
            {"busy", "bist_busy"},
            {"done", "bist_done"},
            {"fail", "bist_fail"},
            {"signature", "bist_signature"},
            {"mem_en", ctrl_net_names[0]},
            {"mem_we", ctrl_net_names[1]},
            {"mem_addr", ctrl_net_names[2]},
            {"mem_wdata", ctrl_net_names[3]},
            {"mem_rdata", ctrl_rdata},
            {"cfg_addr_mask", cfg_addr_mask},
            {"cfg_data_mask", cfg_data_mask},
        };
        design.instances.push_back(std::move(controller_instance));
        result.controller_instances = 1;
    }

    // 5. Retained per-instance pass/fail/signature registers.
    const std::string capture_pending = "bist_capture_pending";
    if (top_nets.count(capture_pending) != 0) {
        result.errors.push_back("top net '" + capture_pending + "' already exists");
        return result;
    }
    top_nets.insert(capture_pending);
    // capture_pending <= start_en ? 1 : (capture_pending && done ? 0 : hold)
    const std::string capture_done =
        add_top_gate_new(db::GateType::And2, "bist_capture_done", {capture_pending, "bist_done"},
                         "bist_capture_done");
    const std::string pending_hold =
        add_top_gate_new(db::GateType::Mux2, "bist_pending_hold",
                         {zero_net, capture_pending, capture_done}, "bist_pending_hold");
    const std::string pending_next =
        add_top_gate_new(db::GateType::Mux2, "bist_pending_next",
                         {one_net, pending_hold, ctrl_start}, "bist_pending_next");
    (void)add_top_dff("bist_capture_pending_ff", pending_next, capture_pending);

    std::vector<std::string> done_retained;
    std::vector<std::string> fail_retained;
    std::vector<std::string> pass_retained;
    std::vector<std::string> signature_retained;
    for (std::size_t index = 0; index < count; ++index) {
        const std::string suffix = std::to_string(index);
        const std::string start_cond =
            add_top_gate_new(db::GateType::And2, "bist_start_cond_" + suffix,
                             {ctrl_start, match_nets[index]}, "bist_start_cond_" + suffix);
        const std::string done_cond =
            add_top_gate_new(db::GateType::And2, "bist_done_cond_" + suffix,
                             {capture_done, match_nets[index]}, "bist_done_cond_" + suffix);

        const std::string done_q = "bist_done_retained_" + suffix;
        const std::string fail_q = "bist_fail_retained_" + suffix;
        const std::string sig_q = "bist_signatures_retained_" + suffix;
        const std::string pass_q = "bist_pass_retained_" + suffix;

        const std::string done_set =
            add_top_gate_new(db::GateType::Mux2, "bist_done_set_" + suffix,
                             {one_net, done_q, done_cond}, "bist_done_set_" + suffix);
        const std::string done_next =
            add_top_gate_new(db::GateType::Mux2, "bist_done_next_" + suffix,
                             {zero_net, done_set, start_cond}, "bist_done_next_" + suffix);
        (void)add_top_dff("bist_done_retained_ff_" + suffix, done_next, done_q);

        const std::string fail_set =
            add_top_gate_new(db::GateType::Mux2, "bist_fail_set_" + suffix,
                             {"bist_fail", fail_q, done_cond}, "bist_fail_set_" + suffix);
        const std::string fail_next =
            add_top_gate_new(db::GateType::Mux2, "bist_fail_next_" + suffix,
                             {zero_net, fail_set, start_cond}, "bist_fail_next_" + suffix);
        (void)add_top_dff("bist_fail_retained_ff_" + suffix, fail_next, fail_q);

        const std::string sig_next =
            add_top_gate_new(db::GateType::Mux2, "bist_sig_next_" + suffix,
                             {"bist_signature", sig_q, done_cond}, "bist_sig_next_" + suffix);
        (void)add_top_dff("bist_signatures_retained_ff_" + suffix, sig_next, sig_q);

        const std::string fail_inv = add_top_gate_new(db::GateType::Not, "bist_fail_inv_" + suffix,
                                                      {fail_q}, "bist_fail_inv_" + suffix);
        add_top_gate(db::GateType::And2, "bist_pass_retained_gate_" + suffix, {done_q, fail_inv},
                     pass_q);

        done_retained.push_back(done_q);
        fail_retained.push_back(fail_q);
        pass_retained.push_back(pass_q);
        signature_retained.push_back(sig_q);
    }

    const auto add_or_summary = [&](const std::vector<std::string>& inputs, const std::string& base,
                                    const std::string& out_exact) {
        std::vector<std::string> level = inputs;
        while (level.size() > 2) {
            std::vector<std::string> next;
            for (std::size_t i = 0; i < level.size(); i += 2) {
                if (i + 1 < level.size()) {
                    next.push_back(
                        add_top_gate_new(db::GateType::Or2, base, {level[i], level[i + 1]}, base));
                } else {
                    next.push_back(level[i]);
                }
            }
            level = std::move(next);
        }
        if (level.size() == 1) {
            add_top_gate(db::GateType::Buf, base + "_buf", {level[0]}, out_exact);
        } else {
            add_top_gate(db::GateType::Or2, base + "_or", {level[0], level[1]}, out_exact);
        }
    };
    add_or_summary(done_retained, "bist_done_retained_sum", "bist_done_retained");
    add_or_summary(fail_retained, "bist_fail_retained_sum", "bist_fail_retained");
    add_or_summary(pass_retained, "bist_pass_retained_sum", "bist_pass_retained");
    add_or_summary(signature_retained, "bist_signatures_retained_sum", "bist_signatures_retained");

    result.collar_instances = count;

    const db::Status flattened = result.database.flatten();
    if (!flattened.ok()) {
        result.errors.push_back("cannot flatten the BIST-inserted design: " + flattened.message());
        return result;
    }
    const long before = static_cast<long>(input.flat().gate_count());
    const long after = static_cast<long>(result.database.flat().gate_count());
    result.inserted_gates = static_cast<std::size_t>(after > before ? after - before : 0);
    result.rtl.netlist_inserted = true;
    result.rtl.controller_instances = result.controller_instances;
    result.rtl.collar_instances = result.collar_instances;
    result.rtl.inserted_gates = result.inserted_gates;
    result.ok = true;
    return result;
}

}  // namespace gmax::bist
