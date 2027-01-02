#include "core/bist/integration.h"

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

#include "core/bist/collar.h"
#include "core/bist/controller.h"

namespace gmax::bist {
namespace {

std::string parent_of(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

const db::Module* module_named(const db::Design& design, const std::string& name) {
    for (const db::Module& module : design.modules) {
        if (module.name == name) {
            return &module;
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

bool valid_identifier(const std::string_view name) {
    if (name.empty()) {
        return false;
    }
    const auto first = static_cast<unsigned char>(name.front());
    if (std::isalpha(first) == 0 && name.front() != '_') {
        return false;
    }
    for (const char c : name) {
        const auto value = static_cast<unsigned char>(c);
        if (std::isalnum(value) == 0 && c != '_') {
            return false;
        }
    }
    return true;
}

std::uint32_t bits_for(const std::uint64_t count) {
    std::uint32_t bits = 1;
    while ((std::uint64_t{1} << bits) < count) {
        ++bits;
    }
    return bits;
}

std::string escape_json(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    return out;
}

// Mask expression for a low-bits-of-width vector: all ones in the low `bits`.
std::string low_mask_expr(const std::uint32_t width, const std::uint32_t bits) {
    if (bits == width) {
        return "{" + std::to_string(width) + "{1'b1}}";
    }
    if (bits == 0) {
        return "{" + std::to_string(width) + "{1'b0}}";
    }
    return "{{" + std::to_string(width - bits) + "{1'b0}}, {" + std::to_string(bits) + "{1'b1}}}";
}

}  // namespace

DesignBistPlan plan_design_bist(const db::DesignDb& database, const MarchSequence& sequence) {
    DesignBistPlan plan;
    plan.sequence = sequence;
    const db::Design& design = database.design();
    const db::Module* top = module_named(design, design.top);
    if (top == nullptr) {
        plan.errors.push_back("top module '" + design.top + "' is not defined");
        return plan;
    }

    // Any module that carries a MEMORY gate must have attached macro metadata.
    for (const db::Module& module : design.modules) {
        bool has_memory = false;
        for (const db::Gate& gate : module.gates) {
            if (gate.type == db::GateType::Memory) {
                has_memory = true;
                break;
            }
        }
        if (has_memory && database.find_memory(module.name) == nullptr) {
            plan.errors.push_back("module '" + module.name +
                                  "' has a MEMORY gate but no attached SRAM metadata");
        }
    }

    std::map<std::string, std::vector<const db::Instance*>> children;
    for (const db::Instance& instance : design.instances) {
        children[parent_of(instance.path)].push_back(&instance);
    }
    for (auto& entry : children) {
        std::sort(entry.second.begin(), entry.second.end(),
                  [](const db::Instance* left, const db::Instance* right) {
                      return left->path < right->path;
                  });
    }

    std::set<std::string> seen;
    const auto add_instance = [&](const db::Instance& instance) {
        const db::MemoryMacro* metadata = database.find_memory(instance.module);
        if (metadata == nullptr) {
            return false;
        }
        if (!seen.insert(instance.path).second) {
            plan.errors.push_back("duplicate SRAM instance path '" + instance.path + "'");
            return true;
        }
        BistInstance entry;
        entry.path = instance.path;
        entry.macro = instance.module;
        entry.shape = {metadata->address_bits, metadata->data_bits};
        entry.pins.clock = metadata->pins.clock;
        entry.pins.enable = metadata->pins.enable;
        entry.pins.write_enable = metadata->pins.write_enable;
        entry.pins.address = metadata->pins.address;
        entry.pins.write_data = metadata->pins.write_data;
        entry.pins.read_data = metadata->pins.read_data;
        plan.instances.push_back(std::move(entry));
        return true;
    };

    const auto walk = [&](const auto& self, const db::Module& module,
                          const std::string& prefix) -> void {
        (void)module;
        const auto it = children.find(prefix);
        if (it == children.end()) {
            return;
        }
        for (const db::Instance* instance : it->second) {
            if (add_instance(*instance)) {
                continue;
            }
            const db::Module* child = module_named(design, instance->module);
            if (child == nullptr) {
                plan.errors.push_back("instance '" + instance->path + "' names module '" +
                                      instance->module + "', which is not defined");
                continue;
            }
            self(self, *child, instance->path);
        }
    };
    walk(walk, *top, std::string());

    if (plan.instances.empty()) {
        plan.errors.push_back("design has no attached SRAM instances");
    }
    std::sort(
        plan.instances.begin(), plan.instances.end(),
        [](const BistInstance& left, const BistInstance& right) { return left.path < right.path; });
    std::set<std::string> validated_macros;
    for (const BistInstance& instance : plan.instances) {
        if (!instance.shape.valid()) {
            plan.errors.push_back("SRAM instance '" + instance.path + "' has an invalid shape");
            continue;
        }
        if (!valid_identifier(instance.macro)) {
            plan.errors.push_back("SRAM instance '" + instance.path +
                                  "' has an invalid macro name");
        }
        if (validated_macros.insert(instance.macro).second) {
            for (const std::string& error : validate(sequence, instance.shape)) {
                plan.errors.push_back("macro '" + instance.macro + "': " + error);
            }
        }
        plan.max_address_bits = std::max(plan.max_address_bits, instance.shape.address_bits);
        plan.max_data_bits = std::max(plan.max_data_bits, instance.shape.data_bits);
    }
    plan.select_bits = bits_for(plan.instances.size());
    plan.ok = plan.errors.empty();
    return plan;
}

BistDrcReport run_bist_mode_drc(const db::DesignDb& database, const DesignBistPlan& plan,
                                const DesignBistOptions& options) {
    BistDrcReport report;
    const auto add = [&](const std::string& code, const std::string& severity,
                         const std::string& instance, const std::string& message) {
        report.issues.push_back({code, severity, instance, message});
        if (severity == "error") {
            ++report.errors;
        } else {
            ++report.warnings;
        }
    };

    if (!plan.ok) {
        for (const std::string& error : plan.errors) {
            add("BIST001", "error", std::string(), error);
        }
    }
    if (options.pipeline_stages > kMaxWrapperPipelineStages) {
        add("BIST009", "error", std::string(),
            "pipeline stages " + std::to_string(options.pipeline_stages) + " is outside 0.." +
                std::to_string(kMaxWrapperPipelineStages));
    }
    if (!valid_identifier(options.module_name)) {
        add("BIST009", "error", std::string(),
            "module name '" + options.module_name + "' is not an identifier");
    }
    if (!valid_identifier(options.controller_module)) {
        add("BIST009", "error", std::string(),
            "controller module name '" + options.controller_module + "' is not an identifier");
    }

    const db::Design& design = database.design();
    const db::Module* top = module_named(design, design.top);
    if (top != nullptr) {
        const std::set<std::string> reserved = {"bist_en",
                                                "bist_start",
                                                "bist_sel",
                                                "bist_busy",
                                                "bist_done",
                                                "bist_fail",
                                                "bist_signature",
                                                "bist_done_retained",
                                                "bist_fail_retained",
                                                "bist_pass_retained",
                                                "bist_signatures_retained"};
        for (const std::string& port : top->inputs) {
            if (reserved.find(port) != reserved.end()) {
                add("BIST004", "error", std::string(),
                    "top module input '" + port + "' conflicts with a reserved BIST mode pin");
            }
        }
        for (const std::string& port : top->outputs) {
            if (reserved.find(port) != reserved.end()) {
                add("BIST004", "error", std::string(),
                    "top module output '" + port + "' conflicts with a reserved BIST mode pin");
            }
        }
    }

    std::set<std::string> clock_nets;
    for (const BistInstance& instance : plan.instances) {
        const db::Instance* design_instance = instance_named(design, instance.path);
        if (design_instance == nullptr) {
            add("BIST007", "error", instance.path, "SRAM instance is not in the design hierarchy");
            continue;
        }
        const auto require_pin = [&](const std::string& pin, const std::string& role) {
            const auto it = design_instance->connections.find(pin);
            if (it == design_instance->connections.end() || it->second.empty()) {
                add("BIST007", "error", instance.path,
                    "macro " + role + " pin '" + pin + "' is not connected");
                return;
            }
            if (role == "clock") {
                clock_nets.insert(it->second);
            }
        };
        require_pin(instance.pins.clock, "clock");
        require_pin(instance.pins.enable, "enable");
        require_pin(instance.pins.write_enable, "write-enable");
        require_pin(instance.pins.address, "address");
        require_pin(instance.pins.write_data, "write-data");
        require_pin(instance.pins.read_data, "read-data");
        if (!instance.shape.valid()) {
            add("BIST006", "error", instance.path, "macro shape is invalid");
        }
    }
    if (clock_nets.size() > 1) {
        add("BIST003", "error", std::string(),
            "SRAM instances use multiple clock nets (" + std::to_string(clock_nets.size()) +
                "); one shared controller cannot cross clock domains");
    }
    if (plan.sequence.name == "mats_plus") {
        add("BIST011", "warning", std::string(),
            "MATS+ does not target coupling faults; March C- is recommended for full class "
            "coverage");
    }
    return report;
}

DesignBistRtl generate_design_bist(const db::DesignDb& database, const DesignBistOptions& options) {
    DesignBistRtl result;
    result.plan = plan_design_bist(database, options.sequence);
    result.drc = run_bist_mode_drc(database, result.plan, options);
    if (!result.plan.ok) {
        result.errors = result.plan.errors;
        return result;
    }
    if (!result.drc.clean()) {
        for (const BistDrcIssue& issue : result.drc.issues) {
            if (issue.severity == "error") {
                result.errors.push_back(issue.code + ": " + issue.message);
            }
        }
        return result;
    }

    const MemoryShape max_shape{result.plan.max_address_bits, result.plan.max_data_bits};
    ControllerOptions controller_options;
    controller_options.module_name = options.controller_module;
    controller_options.configurable_shape = true;
    const ControllerRtl controller =
        generate_controller(options.sequence, max_shape, controller_options);
    if (!controller.ok) {
        result.errors = controller.errors;
        return result;
    }
    result.controller_text = controller.text;

    const std::uint32_t max_addr = result.plan.max_address_bits;
    const std::uint32_t max_data = result.plan.max_data_bits;
    const std::size_t count = result.plan.instances.size();
    const std::uint32_t select_bits = result.plan.select_bits;

    std::vector<std::string> ports;
    ports.push_back("input wire clk");
    ports.push_back("input wire rst_n");
    ports.push_back("input wire bist_en");
    ports.push_back("input wire bist_start");
    ports.push_back("input wire [" + std::to_string(select_bits - 1) + ":0] bist_sel");
    ports.push_back("output wire bist_busy");
    ports.push_back("output wire bist_done");
    ports.push_back("output wire bist_fail");
    ports.push_back("output wire [31:0] bist_signature");
    ports.push_back("output wire [" + std::to_string(count - 1) + ":0] bist_done_retained");
    ports.push_back("output wire [" + std::to_string(count - 1) + ":0] bist_fail_retained");
    ports.push_back("output wire [" + std::to_string(count - 1) + ":0] bist_pass_retained");
    ports.push_back("output wire [" + std::to_string(count * 32 - 1) +
                    ":0] bist_signatures_retained");
    for (std::size_t index = 0; index < count; ++index) {
        const BistInstance& instance = result.plan.instances[index];
        const std::string base = "inst_" + std::to_string(index);
        const std::uint32_t aw = instance.shape.address_bits;
        const std::uint32_t dw = instance.shape.data_bits;
        ports.push_back("input wire " + base + "_func_en");
        ports.push_back("input wire " + base + "_func_we");
        ports.push_back("input wire [" + std::to_string(aw - 1) + ":0] " + base + "_func_addr");
        ports.push_back("input wire [" + std::to_string(dw - 1) + ":0] " + base + "_func_wdata");
        ports.push_back("output wire [" + std::to_string(dw - 1) + ":0] " + base + "_func_rdata");
        ports.push_back("output wire " + base + "_mem_en");
        ports.push_back("output wire " + base + "_mem_we");
        ports.push_back("output wire [" + std::to_string(aw - 1) + ":0] " + base + "_mem_addr");
        ports.push_back("output wire [" + std::to_string(dw - 1) + ":0] " + base + "_mem_wdata");
        ports.push_back("input wire [" + std::to_string(dw - 1) + ":0] " + base + "_mem_rdata");
    }

    std::ostringstream out;
    out << "// Generated by gmax WP-515 BIST integration; do not edit by hand.\n"
        << "// One shared controller covers " << count
        << " SRAM instance(s) through a select mux.\n"
        << "// Each instance keeps an independent functional bypass, retained fail bit and "
           "signature.\n"
        << "module " << options.module_name << " #(\n"
        << "  parameter integer INSTANCE_COUNT = " << count << ",\n"
        << "  parameter integer SEL_W = " << select_bits << "\n"
        << ") (\n";
    for (std::size_t index = 0; index < ports.size(); ++index) {
        out << "  " << ports[index] << (index + 1 == ports.size() ? "" : ",") << "\n";
    }
    out << ");\n\n"
        << "localparam integer MAX_ADDR_W = " << max_addr << ";\n"
        << "localparam integer MAX_DATA_W = " << max_data << ";\n\n"
        << "wire ctrl_en;\n"
        << "wire ctrl_we;\n"
        << "wire [MAX_ADDR_W-1:0] ctrl_addr;\n"
        << "wire [MAX_DATA_W-1:0] ctrl_wdata;\n"
        << "reg [MAX_DATA_W-1:0] ctrl_rdata;\n"
        << "reg [MAX_ADDR_W-1:0] cfg_addr_mask;\n"
        << "reg [MAX_DATA_W-1:0] cfg_data_mask;\n"
        << "wire ctrl_busy;\n"
        << "wire ctrl_done;\n"
        << "wire ctrl_fail;\n"
        << "wire [31:0] ctrl_signature;\n"
        << "reg [" << (count - 1) << ":0] done_ret;\n"
        << "reg [" << (count - 1) << ":0] fail_ret;\n"
        << "reg [" << (count * 32 - 1) << ":0] sig_ret;\n"
        << "reg capture_pending;\n\n";

    for (std::size_t index = 0; index < count; ++index) {
        const BistInstance& instance = result.plan.instances[index];
        const std::string base = "inst_" + std::to_string(index);
        out << "wire " << base << "_bist_en;\n"
            << "assign " << base << "_bist_en = bist_en && (bist_sel == " << index << ");\n"
            << "assign " << base << "_mem_en = " << base << "_bist_en ? ctrl_en : " << base
            << "_func_en;\n"
            << "assign " << base << "_mem_we = " << base << "_bist_en ? ctrl_we : " << base
            << "_func_we;\n"
            << "assign " << base << "_mem_addr = " << base << "_bist_en ? ctrl_addr["
            << (instance.shape.address_bits - 1) << ":0] : " << base << "_func_addr;\n"
            << "assign " << base << "_mem_wdata = " << base << "_bist_en ? ctrl_wdata["
            << (instance.shape.data_bits - 1) << ":0] : " << base << "_func_wdata;\n"
            << "assign " << base << "_func_rdata = " << base << "_bist_en ? {"
            << instance.shape.data_bits << "{1'b0}} : " << base << "_mem_rdata;\n\n";
    }

    out << "always @* begin\n"
        << "  ctrl_rdata = {MAX_DATA_W{1'b0}};\n";
    for (std::size_t index = 0; index < count; ++index) {
        const BistInstance& instance = result.plan.instances[index];
        const std::string base = "inst_" + std::to_string(index);
        out << "  " << (index == 0 ? "if" : "else if") << " (bist_sel == " << index
            << ") ctrl_rdata = ";
        if (instance.shape.data_bits == max_data) {
            out << base << "_mem_rdata;\n";
        } else {
            out << "{{(MAX_DATA_W - " << instance.shape.data_bits << "){1'b0}}, " << base
                << "_mem_rdata};\n";
        }
    }
    out << "end\n\n";

    out << "always @* begin\n"
        << "  cfg_addr_mask = " << low_mask_expr(max_addr, max_addr) << ";\n"
        << "  cfg_data_mask = " << low_mask_expr(max_data, max_data) << ";\n";
    for (std::size_t index = 0; index < count; ++index) {
        const BistInstance& instance = result.plan.instances[index];
        out << "  " << (index == 0 ? "if" : "else if") << " (bist_sel == " << index << ") begin\n"
            << "    cfg_addr_mask = " << low_mask_expr(max_addr, instance.shape.address_bits)
            << ";\n"
            << "    cfg_data_mask = " << low_mask_expr(max_data, instance.shape.data_bits) << ";\n"
            << "  end\n";
    }
    out << "end\n\n";

    out << options.controller_module << " #(\n"
        << "  .ADDR_W(MAX_ADDR_W),\n"
        << "  .DATA_W(MAX_DATA_W)\n"
        << ") u_bist_controller (\n"
        << "  .clk(clk),\n"
        << "  .rst_n(rst_n),\n"
        << "  .start(bist_start && bist_en),\n"
        << "  .busy(ctrl_busy),\n"
        << "  .done(ctrl_done),\n"
        << "  .fail(ctrl_fail),\n"
        << "  .signature(ctrl_signature),\n"
        << "  .mem_en(ctrl_en),\n"
        << "  .mem_we(ctrl_we),\n"
        << "  .mem_addr(ctrl_addr),\n"
        << "  .mem_wdata(ctrl_wdata),\n"
        << "  .mem_rdata(ctrl_rdata),\n"
        << "  .cfg_addr_mask(cfg_addr_mask),\n"
        << "  .cfg_data_mask(cfg_data_mask)\n"
        << ");\n\n";

    out << "always @(posedge clk or negedge rst_n) begin\n"
        << "  if (!rst_n) begin\n"
        << "    done_ret <= {INSTANCE_COUNT{1'b0}};\n"
        << "    fail_ret <= {INSTANCE_COUNT{1'b0}};\n"
        << "    sig_ret <= {(INSTANCE_COUNT * 32){1'b0}};\n"
        << "    capture_pending <= 1'b0;\n"
        << "  end else if (bist_start && bist_en) begin\n"
        << "    capture_pending <= 1'b1;\n";
    for (std::size_t index = 0; index < count; ++index) {
        out << "    if (bist_sel == " << index << ") begin\n"
            << "      done_ret[" << index << "] <= 1'b0;\n"
            << "      fail_ret[" << index << "] <= 1'b0;\n"
            << "    end\n";
    }
    out << "  end else if (capture_pending && ctrl_done) begin\n"
        << "    capture_pending <= 1'b0;\n";
    for (std::size_t index = 0; index < count; ++index) {
        out << "    if (bist_sel == " << index << ") begin\n"
            << "      done_ret[" << index << "] <= 1'b1;\n"
            << "      fail_ret[" << index << "] <= ctrl_fail;\n"
            << "      sig_ret[" << (index * 32 + 31) << ":" << (index * 32)
            << "] <= ctrl_signature;\n"
            << "    end\n";
    }
    out << "  end\n"
        << "end\n\n"
        << "assign bist_busy = ctrl_busy;\n"
        << "assign bist_done = ctrl_done;\n"
        << "assign bist_fail = ctrl_fail;\n"
        << "assign bist_signature = ctrl_signature;\n"
        << "assign bist_done_retained = done_ret;\n"
        << "assign bist_fail_retained = fail_ret;\n"
        << "assign bist_pass_retained = done_ret & ~fail_ret;\n"
        << "assign bist_signatures_retained = sig_ret;\n\n"
        << "endmodule\n";

    result.text = controller.text + "\n" + out.str();
    result.ok = true;
    return result;
}

DesignBistRun
run_design_bist(const DesignBistPlan& plan, const MarchSequence& sequence,
                const std::vector<std::pair<std::string, std::vector<MemoryFault>>>& faults) {
    DesignBistRun run;
    run.sequence = sequence.name;
    if (!plan.ok) {
        run.error = plan.errors.empty() ? "BIST plan is invalid" : plan.errors.front();
        return run;
    }
    run.ok = true;
    for (const BistInstance& instance : plan.instances) {
        SramMemory memory(SramMacro{instance.macro, instance.shape, instance.pins});
        for (const auto& entry : faults) {
            if (!entry.first.empty() && entry.first != instance.path) {
                continue;
            }
            for (const MemoryFault& fault : entry.second) {
                memory.add_fault(fault);
            }
        }
        const MarchResult result = run_march(sequence, instance.shape, memory);
        InstanceBistResult item;
        item.path = instance.path;
        item.macro = instance.macro;
        item.shape = instance.shape;
        item.executed = result.ok;
        item.passed = result.ok && result.passed;
        item.signature = result.signature;
        item.operations = result.operations;
        item.read_operations = result.read_operations;
        item.mismatches = result.mismatches;
        run.instances.push_back(item);
        if (item.executed) {
            ++run.executed;
        }
        run.total_operations += item.operations;
    }
    return run;
}

std::string design_bist_report_json(const DesignBistRtl& rtl, const db::DesignDb& database) {
    (void)database;
    std::ostringstream out;
    out << "{\"schema\":\"gmax-bist-integration-1\""
        << ",\"sequence\":\"" << escape_json(rtl.plan.sequence.name) << "\""
        << ",\"instances\":" << rtl.plan.instances.size()
        << ",\"max_address_bits\":" << rtl.plan.max_address_bits
        << ",\"max_data_bits\":" << rtl.plan.max_data_bits
        << ",\"select_bits\":" << rtl.plan.select_bits << ",\"instance_list\":[";
    for (std::size_t index = 0; index < rtl.plan.instances.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const BistInstance& instance = rtl.plan.instances[index];
        out << "{\"select\":" << index << ",\"path\":\"" << escape_json(instance.path)
            << "\",\"macro\":\"" << escape_json(instance.macro)
            << "\",\"address_bits\":" << instance.shape.address_bits
            << ",\"data_bits\":" << instance.shape.data_bits << ",\"functional_prefix\":\"inst_"
            << index << "_func\""
            << ",\"macro_prefix\":\"inst_" << index << "_mem\"}";
    }
    out << "],\"drc\":{\"clean\":" << (rtl.drc.clean() ? "true" : "false")
        << ",\"errors\":" << rtl.drc.errors << ",\"warnings\":" << rtl.drc.warnings
        << ",\"issues\":[";
    for (std::size_t index = 0; index < rtl.drc.issues.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const BistDrcIssue& issue = rtl.drc.issues[index];
        out << "{\"code\":\"" << issue.code << "\",\"severity\":\"" << issue.severity
            << "\",\"instance\":\"" << escape_json(issue.instance) << "\",\"message\":\""
            << escape_json(issue.message) << "\"}";
    }
    out << "]},\"rtl\":{\"ok\":" << (rtl.ok ? "true" : "false")
        << ",\"controller_module\":\"sram_bist_controller\""
        << ",\"instance_count\":" << rtl.plan.instances.size()
        << "},\"netlist\":{\"inserted\":" << (rtl.netlist_inserted ? "true" : "false")
        << ",\"controller_instances\":" << rtl.controller_instances
        << ",\"collar_instances\":" << rtl.collar_instances
        << ",\"inserted_gates\":" << rtl.inserted_gates
        << ",\"controller_implementation\":\"primitive_gates\""
        << ",\"controller_gate_netlist\":true"
        << ",\"port_width_metadata\":true"
        << ",\"max_address_bits\":" << rtl.plan.max_address_bits
        << ",\"max_data_bits\":" << rtl.plan.max_data_bits << "}}\n";
    return out.str();
}

}  // namespace gmax::bist
