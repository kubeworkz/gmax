#include "core/bist/collar.h"

#include <cctype>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace gmax::bist {
namespace {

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

std::vector<std::uint8_t> zeros(const std::uint32_t width) {
    return std::vector<std::uint8_t>(width, 0);
}

bool address_in_range(MemoryShape shape, const std::uint32_t address) {
    return shape.valid() && address < shape.words();
}

}  // namespace

MacroRequest mux_macro_request(const bool bist_enable, const FunctionalRequest& functional,
                               const BistRequest& bist) {
    if (bist_enable) {
        return {bist.enable, bist.write, bist.address, bist.write_data};
    }
    return {functional.enable, functional.write, functional.address, functional.write_data};
}

CollarModel::CollarModel(const MemoryShape shape, const std::uint32_t pipeline_stages)
    : shape_(shape), memory_(shape), pipeline_stages_(pipeline_stages), pipeline_(pipeline_stages) {
}

void CollarModel::set_bist_enable(const bool enabled) { bist_enable_ = enabled; }

bool CollarModel::bist_enable() const { return bist_enable_; }

MemoryShape CollarModel::shape() const { return shape_; }

std::uint32_t CollarModel::pipeline_stages() const { return pipeline_stages_; }

std::vector<std::uint8_t> CollarModel::functional_cycle(const FunctionalCycle& cycle) {
    const FunctionalRequest input{cycle.enable, cycle.write, cycle.address, cycle.write_data};
    if (bist_enable_) {
        // The wrapper holds the functional pipeline clear while BIST owns the
        // macro, so a mode switch does not release a stale functional request.
        for (FunctionalRequest& stage : pipeline_) {
            stage = {};
        }
        return zeros(shape_.data_bits);
    }
    FunctionalRequest output = input;
    if (pipeline_stages_ > 0) {
        output = pipeline_.back();
        for (std::size_t index = pipeline_.size() - 1; index > 0; --index) {
            pipeline_[index] = pipeline_[index - 1];
        }
        pipeline_.front() = input;
    }
    if (!address_in_range(shape_, output.address)) {
        return zeros(shape_.data_bits);
    }
    if (output.enable && output.write) {
        memory_.write(output.address, output.write_data);
    }
    std::vector<std::uint8_t> bits;
    memory_.read(output.address, bits);
    return bits;
}

bool CollarModel::functional_write(const std::uint32_t address,
                                   const std::vector<std::uint8_t>& data) {
    if (bist_enable_ || !address_in_range(shape_, address)) {
        return false;
    }
    (void)functional_cycle({true, true, address, data});
    return true;
}

std::vector<std::uint8_t> CollarModel::functional_read(const std::uint32_t address) {
    if (bist_enable_ || !address_in_range(shape_, address)) {
        return zeros(shape_.data_bits);
    }
    return functional_cycle({true, false, address, {}});
}

bool CollarModel::bist_write(const std::uint32_t address, const std::vector<std::uint8_t>& data) {
    if (!bist_enable_ || !address_in_range(shape_, address)) {
        return false;
    }
    memory_.write(address, data);
    return true;
}

std::vector<std::uint8_t> CollarModel::bist_read(const std::uint32_t address) {
    if (!bist_enable_ || !address_in_range(shape_, address)) {
        return zeros(shape_.data_bits);
    }
    std::vector<std::uint8_t> bits;
    memory_.read(address, bits);
    return bits;
}

const ArrayMemory& CollarModel::memory() const { return memory_; }

CollarGateCount collar_gate_count(const MemoryShape shape, const std::uint32_t pipeline_stages) {
    CollarGateCount count;
    if (!shape.valid() || pipeline_stages > kMaxWrapperPipelineStages) {
        return count;
    }
    count.address_bits = shape.address_bits;
    count.data_bits = shape.data_bits;
    count.pipeline_stages = pipeline_stages;
    count.bypass_mux_bits = 2 + shape.address_bits + shape.data_bits;
    count.bypass_mux_gates = count.bypass_mux_bits * 3;
    count.read_isolation_gates = shape.data_bits;
    count.pipeline_flops = pipeline_stages * count.bypass_mux_bits;
    count.pipeline_gates = count.pipeline_flops * 6;
    count.total_gates = count.bypass_mux_gates + count.read_isolation_gates + count.pipeline_gates;
    return count;
}

std::string collar_gate_report(const CollarGateCount& count) {
    std::ostringstream out;
    out << "collar: " << count.address_bits << " address bits x " << count.data_bits
        << " data bits, " << count.pipeline_stages << " pipeline stage(s): " << count.total_gates
        << " gates (mux " << count.bypass_mux_gates << ", read isolation "
        << count.read_isolation_gates << ", pipeline " << count.pipeline_gates << ")\n";
    return out.str();
}

WrapperRtl generate_wrapper(MemoryShape shape, const WrapperOptions& options) {
    WrapperRtl result;
    if (!shape.valid()) {
        result.errors.push_back("memory shape is invalid: address_bits must be 1..24 and data_bits "
                                "must be 1..256");
    }
    if (!valid_identifier(options.module_name)) {
        result.errors.push_back("wrapper module name '" + options.module_name +
                                "' is not an identifier ([A-Za-z_][A-Za-z0-9_]*)");
    }
    if (!valid_identifier(options.controller_module)) {
        result.errors.push_back("controller module name '" + options.controller_module +
                                "' is not an identifier ([A-Za-z_][A-Za-z0-9_]*)");
    }
    if (options.pipeline_stages > kMaxWrapperPipelineStages) {
        result.errors.push_back("pipeline stages " + std::to_string(options.pipeline_stages) +
                                " is outside 0.." + std::to_string(kMaxWrapperPipelineStages));
    }
    if (!result.errors.empty()) {
        return result;
    }

    const CollarGateCount gates = collar_gate_count(shape, options.pipeline_stages);
    const std::uint32_t stages = options.pipeline_stages;
    const std::string func_en = stages == 0 ? "func_en" : "pipe_en_" + std::to_string(stages - 1);
    const std::string func_we = stages == 0 ? "func_we" : "pipe_we_" + std::to_string(stages - 1);
    const std::string func_addr =
        stages == 0 ? "func_addr" : "pipe_addr_" + std::to_string(stages - 1);
    const std::string func_wdata =
        stages == 0 ? "func_wdata" : "pipe_wdata_" + std::to_string(stages - 1);

    std::ostringstream out;
    out << "// Generated by gmax WP-512 collar wrapper; do not edit by hand.\n"
        << "// Macro: " << shape.address_bits << " address bits x " << shape.data_bits
        << " data bits.\n"
        << "// Collar gates: " << gates.total_gates << " total (mux " << gates.bypass_mux_gates
        << ", read isolation " << gates.read_isolation_gates << ", pipeline "
        << gates.pipeline_gates << ").\n"
        << "// Functional pipeline: " << stages
        << " stage(s); the BIST controller path stays direct.\n"
        << "// bist_en = 0: functional port bypasses the controller to the macro.\n"
        << "// bist_en = 1: the BIST controller drives the macro and the functional port is "
           "isolated.\n"
        << "module " << options.module_name << " #(\n"
        << "  parameter integer ADDR_W = " << shape.address_bits << ",\n"
        << "  parameter integer DATA_W = " << shape.data_bits << "\n"
        << ") (\n"
        << "  input wire clk,\n"
        << "  input wire rst_n,\n"
        << "  input wire bist_en,\n"
        << "  input wire func_en,\n"
        << "  input wire func_we,\n"
        << "  input wire [ADDR_W-1:0] func_addr,\n"
        << "  input wire [DATA_W-1:0] func_wdata,\n"
        << "  output wire [DATA_W-1:0] func_rdata,\n"
        << "  input wire bist_start,\n"
        << "  output wire bist_busy,\n"
        << "  output wire bist_done,\n"
        << "  output wire bist_fail,\n"
        << "  output wire [31:0] bist_signature,\n"
        << "  output reg mem_en,\n"
        << "  output reg mem_we,\n"
        << "  output reg [ADDR_W-1:0] mem_addr,\n"
        << "  output reg [DATA_W-1:0] mem_wdata,\n"
        << "  input wire [DATA_W-1:0] mem_rdata\n"
        << ");\n\n"
        << "wire ctrl_en;\n"
        << "wire ctrl_we;\n"
        << "wire [ADDR_W-1:0] ctrl_addr;\n"
        << "wire [DATA_W-1:0] ctrl_wdata;\n\n";
    for (std::uint32_t stage = 0; stage < stages; ++stage) {
        out << "reg pipe_en_" << stage << ";\n"
            << "reg pipe_we_" << stage << ";\n"
            << "reg [ADDR_W-1:0] pipe_addr_" << stage << ";\n"
            << "reg [DATA_W-1:0] pipe_wdata_" << stage << ";\n";
    }
    if (stages > 0) {
        out << '\n';
    }
    out << options.controller_module << " #(\n"
        << "  .ADDR_W(ADDR_W),\n"
        << "  .DATA_W(DATA_W)\n"
        << ") u_bist_controller (\n"
        << "  .clk(clk),\n"
        << "  .rst_n(rst_n),\n"
        << "  .start(bist_start && bist_en),\n"
        << "  .busy(bist_busy),\n"
        << "  .done(bist_done),\n"
        << "  .fail(bist_fail),\n"
        << "  .signature(bist_signature),\n"
        << "  .mem_en(ctrl_en),\n"
        << "  .mem_we(ctrl_we),\n"
        << "  .mem_addr(ctrl_addr),\n"
        << "  .mem_wdata(ctrl_wdata),\n"
        << "  .mem_rdata(mem_rdata)\n"
        << ");\n\n";
    if (stages > 0) {
        out << "always @(posedge clk or negedge rst_n) begin\n"
            << "  if (!rst_n) begin\n";
        for (std::uint32_t stage = 0; stage < stages; ++stage) {
            out << "    pipe_en_" << stage << " <= 1'b0;\n"
                << "    pipe_we_" << stage << " <= 1'b0;\n"
                << "    pipe_addr_" << stage << " <= {ADDR_W{1'b0}};\n"
                << "    pipe_wdata_" << stage << " <= {DATA_W{1'b0}};\n";
        }
        out << "  end else if (bist_en) begin\n";
        for (std::uint32_t stage = 0; stage < stages; ++stage) {
            out << "    pipe_en_" << stage << " <= 1'b0;\n"
                << "    pipe_we_" << stage << " <= 1'b0;\n"
                << "    pipe_addr_" << stage << " <= {ADDR_W{1'b0}};\n"
                << "    pipe_wdata_" << stage << " <= {DATA_W{1'b0}};\n";
        }
        out << "  end else begin\n"
            << "    pipe_en_0 <= func_en;\n"
            << "    pipe_we_0 <= func_we;\n"
            << "    pipe_addr_0 <= func_addr;\n"
            << "    pipe_wdata_0 <= func_wdata;\n";
        for (std::uint32_t stage = 1; stage < stages; ++stage) {
            out << "    pipe_en_" << stage << " <= pipe_en_" << stage - 1 << ";\n"
                << "    pipe_we_" << stage << " <= pipe_we_" << stage - 1 << ";\n"
                << "    pipe_addr_" << stage << " <= pipe_addr_" << stage - 1 << ";\n"
                << "    pipe_wdata_" << stage << " <= pipe_wdata_" << stage - 1 << ";\n";
        }
        out << "  end\n"
            << "end\n\n";
    }
    out << "always @* begin\n"
        << "  if (bist_en) begin\n"
        << "    mem_en = ctrl_en;\n"
        << "    mem_we = ctrl_we;\n"
        << "    mem_addr = ctrl_addr;\n"
        << "    mem_wdata = ctrl_wdata;\n"
        << "  end else begin\n"
        << "    mem_en = " << func_en << ";\n"
        << "    mem_we = " << func_we << ";\n"
        << "    mem_addr = " << func_addr << ";\n"
        << "    mem_wdata = " << func_wdata << ";\n"
        << "  end\n"
        << "end\n\n"
        << "assign func_rdata = bist_en ? {DATA_W{1'b0}} : mem_rdata;\n\n"
        << "endmodule\n";

    result.ok = true;
    result.text = out.str();
    return result;
}

}  // namespace gmax::bist
