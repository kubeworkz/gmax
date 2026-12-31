// WP-512: collar and wrapper model for one SRAM macro. Covers the combinational
// macro-port mux, functional bypass, BIST-mode isolation, mode switching over
// the shared macro array, and the generated wrapper RTL. Framework-free like
// the other unit tests.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "core/bist/collar.h"
#include "core/bist/march.h"

namespace bist = gmax::bist;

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

void test_mux() {
    const bist::FunctionalRequest functional{true, false, 2, {1, 0, 1, 0}};
    const bist::BistRequest controller{true, true, 1, {0, 1, 0, 1}};

    // Functional bypass: bist_enable = 0 forwards the functional request
    // unchanged and ignores the controller request, even when the functional
    // port is idle.
    expect(bist::mux_macro_request(false, functional, controller) ==
               bist::MacroRequest{true, false, 2, {1, 0, 1, 0}},
           "functional request bypasses to the macro port");
    const bist::FunctionalRequest idle{false, true, 3, {0, 0, 1, 1}};
    expect(bist::mux_macro_request(false, idle, controller) ==
               bist::MacroRequest{false, true, 3, {0, 0, 1, 1}},
           "idle functional port keeps the macro disabled in functional mode");

    // BIST mode: the controller owns the macro port and the functional request
    // is ignored, including when the controller leaves the macro disabled.
    expect(bist::mux_macro_request(true, functional, controller) ==
               bist::MacroRequest{true, true, 1, {0, 1, 0, 1}},
           "controller request is muxed onto the macro port");
    const bist::BistRequest idle_controller{false, true, 3, {1, 1, 0, 0}};
    expect(bist::mux_macro_request(true, functional, idle_controller) ==
               bist::MacroRequest{false, true, 3, {1, 1, 0, 0}},
           "idle controller keeps the macro disabled in BIST mode");
}

void test_functional_bypass() {
    const bist::MemoryShape shape{2, 4};  // 4 words, 4 data bits
    bist::CollarModel model(shape);
    expect(model.shape().valid(), "model keeps a valid shape");
    expect(!model.bist_enable(), "model starts in functional mode");

    // Functional writes and reads reach the macro directly.
    expect(model.functional_write(2, {1, 0, 1, 1}), "functional write is accepted");
    expect(model.functional_read(2) == std::vector<std::uint8_t>{1, 0, 1, 1},
           "functional read returns what the functional port wrote");
    expect(model.functional_read(0) == std::vector<std::uint8_t>{0, 0, 0, 0},
           "functional read returns the untouched macro contents");
    expect(model.memory().cell(2, 0) == 1 && model.memory().cell(2, 1) == 0 &&
               model.memory().cell(2, 2) == 1 && model.memory().cell(2, 3) == 1,
           "functional write reached the shared macro array");

    // In functional mode the BIST controller port is idle and isolated.
    expect(!model.bist_write(2, {0, 0, 0, 0}), "BIST write is refused while functional mode is on");
    expect(model.functional_read(2) == std::vector<std::uint8_t>{1, 0, 1, 1},
           "a refused BIST write leaves the macro unchanged");
    expect(model.bist_read(2) == std::vector<std::uint8_t>{0, 0, 0, 0},
           "BIST read is gated to zero in functional mode");

    // Out-of-range addresses are refused without touching memory.
    expect(!model.functional_write(4, {1, 1, 1, 1}), "address past the macro is refused");
    expect(model.functional_read(4) == std::vector<std::uint8_t>{0, 0, 0, 0},
           "read past the macro returns zeros");
}

void test_bist_muxing() {
    const bist::MemoryShape shape{2, 4};
    bist::CollarModel model(shape);
    model.set_bist_enable(true);
    expect(model.bist_enable(), "model enters BIST mode");
    expect(model.functional_read(1) == std::vector<std::uint8_t>{0, 0, 0, 0},
           "functional read is isolated in BIST mode");

    // The controller port drives the macro.
    expect(model.bist_write(1, {0, 1, 1, 0}), "BIST write is accepted in BIST mode");
    expect(model.bist_read(1) == std::vector<std::uint8_t>{0, 1, 1, 0},
           "BIST read returns what the controller port wrote");
    expect(model.memory().cell(1, 1) == 1 && model.memory().cell(1, 2) == 1,
           "BIST write reached the shared macro array");

    // The functional port cannot read or change the macro in BIST mode.
    expect(!model.functional_write(1, {1, 1, 1, 1}), "functional write is refused in BIST mode");
    expect(model.bist_read(1) == std::vector<std::uint8_t>{0, 1, 1, 0},
           "a refused functional write leaves the macro unchanged");
    expect(model.functional_read(1) == std::vector<std::uint8_t>{0, 0, 0, 0},
           "functional read stays isolated in BIST mode");

    // Returning to functional mode restores the bypass without losing data.
    model.set_bist_enable(false);
    expect(model.functional_read(1) == std::vector<std::uint8_t>{0, 1, 1, 0},
           "functional read sees data written by the controller after BIST mode");
    expect(model.functional_write(1, {1, 0, 0, 1}), "functional write works again");
    expect(model.bist_read(1) == std::vector<std::uint8_t>{0, 0, 0, 0},
           "BIST read is isolated again in functional mode");

    // Invalid shape never touches storage.
    bist::CollarModel invalid(bist::MemoryShape{0, 4});
    expect(!invalid.functional_write(0, {1, 1, 1, 1}), "invalid shape refuses functional write");
    expect(invalid.functional_read(0) == std::vector<std::uint8_t>{0, 0, 0, 0},
           "invalid shape returns zeros");
    expect(!invalid.bist_write(0, {1, 1, 1, 1}), "invalid shape refuses BIST write");
}

void test_wrapper_rtl() {
    const bist::MemoryShape shape{2, 4};
    const bist::WrapperRtl wrapper = bist::generate_wrapper(shape);
    expect(wrapper.ok, "wrapper generates for a valid shape");
    expect(!wrapper.text.empty(), "wrapper has text");
    for (const std::string_view needle :
         {"module sram_bist_wrapper #(",
          "parameter integer ADDR_W = 2,",
          "parameter integer DATA_W = 4",
          "input wire bist_en,",
          "input wire func_en,",
          "input wire func_we,",
          "input wire [ADDR_W-1:0] func_addr,",
          "input wire [DATA_W-1:0] func_wdata,",
          "output wire [DATA_W-1:0] func_rdata,",
          "input wire bist_start,",
          "output wire bist_busy,",
          "output wire bist_done,",
          "output wire bist_fail,",
          "output wire [31:0] bist_signature,",
          "output reg mem_en,",
          "output reg [ADDR_W-1:0] mem_addr,",
          "output reg [DATA_W-1:0] mem_wdata,",
          "sram_bist_controller #(",
          ".ADDR_W(ADDR_W),",
          ".DATA_W(DATA_W)",
          ".start(bist_start && bist_en),",
          ".mem_en(ctrl_en),",
          ".mem_we(ctrl_we),",
          ".mem_addr(ctrl_addr),",
          ".mem_wdata(ctrl_wdata),",
          ".mem_rdata(mem_rdata)",
          "if (bist_en) begin",
          "mem_en = ctrl_en;",
          "mem_we = ctrl_we;",
          "mem_addr = ctrl_addr;",
          "mem_wdata = ctrl_wdata;",
          "end else begin",
          "mem_en = func_en;",
          "mem_we = func_we;",
          "mem_addr = func_addr;",
          "mem_wdata = func_wdata;",
          "assign func_rdata = bist_en ? {DATA_W{1'b0}} : mem_rdata;",
          "endmodule"}) {
        expect(contains(wrapper.text, needle),
               std::string("wrapper RTL contains '") + std::string(needle) + "'");
    }
    const bist::WrapperRtl again = bist::generate_wrapper(shape);
    expect(again.text == wrapper.text, "wrapper RTL is deterministic");

    bist::WrapperOptions options;
    options.module_name = "macro_wrap";
    options.controller_module = "march_ctrl";
    const bist::WrapperRtl custom = bist::generate_wrapper(shape, options);
    expect(custom.ok, "custom wrapper generates");
    expect(contains(custom.text, "module macro_wrap #("), "custom wrapper module name");
    expect(contains(custom.text, "march_ctrl #("), "custom controller module name");

    bist::WrapperOptions bad_module;
    bad_module.module_name = "9wrap";
    const bist::WrapperRtl refused_name = bist::generate_wrapper(shape, bad_module);
    expect(!refused_name.ok && !refused_name.errors.empty() && refused_name.text.empty(),
           "wrapper refuses an invalid module name");

    bist::WrapperOptions bad_controller;
    bad_controller.controller_module = "bad-name";
    const bist::WrapperRtl refused_controller = bist::generate_wrapper(shape, bad_controller);
    expect(!refused_controller.ok && !refused_controller.errors.empty() &&
               refused_controller.text.empty(),
           "wrapper refuses an invalid controller module name");

    const bist::WrapperRtl refused_shape = bist::generate_wrapper(bist::MemoryShape{0, 4});
    expect(!refused_shape.ok && !refused_shape.errors.empty() && refused_shape.text.empty(),
           "wrapper refuses an invalid shape");
}

void test_gate_count() {
    const bist::MemoryShape shape{2, 4};
    const bist::CollarGateCount none = bist::collar_gate_count(shape);
    expect(none.address_bits == 2 && none.data_bits == 4, "gate count keeps the shape");
    expect(none.pipeline_stages == 0, "gate count defaults to zero pipeline stages");
    expect(none.bypass_mux_bits == 8, "bypass mux bits are enable, write, address and data");
    expect(none.bypass_mux_gates == 24, "each bypass mux bit is 3 gate equivalents");
    expect(none.read_isolation_gates == 4, "read isolation is one gate per data bit");
    expect(none.pipeline_flops == 0 && none.pipeline_gates == 0,
           "zero pipeline stages add no flops");
    expect(none.total_gates == 28, "no-pipeline collar totals 28 gates");
    expect(bist::collar_gate_report(none) ==
               "collar: 2 address bits x 4 data bits, 0 pipeline stage(s): 28 gates "
               "(mux 24, read isolation 4, pipeline 0)\n",
           "zero-pipeline report line");

    const bist::CollarGateCount one = bist::collar_gate_count(shape, 1);
    expect(one.pipeline_stages == 1, "gate count keeps one pipeline stage");
    expect(one.pipeline_flops == 8, "one stage adds 8 flops on this shape");
    expect(one.pipeline_gates == 48, "each flop is 6 gate equivalents");
    expect(one.total_gates == 76, "one-stage collar totals 76 gates");
    expect(bist::collar_gate_report(one) ==
               "collar: 2 address bits x 4 data bits, 1 pipeline stage(s): 76 gates "
               "(mux 24, read isolation 4, pipeline 48)\n",
           "one-stage report line");

    const bist::CollarGateCount max = bist::collar_gate_count(shape, 4);
    expect(max.pipeline_flops == 32 && max.pipeline_gates == 192 && max.total_gates == 220,
           "four-stage collar totals 220 gates");
    const bist::CollarGateCount too_many = bist::collar_gate_count(shape, 5);
    expect(too_many.total_gates == 0 && too_many.bypass_mux_bits == 0,
           "more than four pipeline stages gives an empty count");
    const bist::CollarGateCount invalid = bist::collar_gate_count(bist::MemoryShape{0, 4});
    expect(invalid.total_gates == 0 && invalid.address_bits == 0,
           "invalid shape gives an empty gate count");
}

void test_wrapper_pipeline_rtl() {
    const bist::MemoryShape shape{2, 4};

    // The default wrapper has no pipeline registers.
    const bist::WrapperRtl plain = bist::generate_wrapper(shape);
    expect(!contains(plain.text, "pipe_en_0"), "zero-stage wrapper has no pipeline register");
    expect(contains(plain.text, "mem_en = func_en;"), "zero-stage wrapper bypasses directly");
    expect(
        contains(plain.text, "// Collar gates: 28 total (mux 24, read isolation 4, pipeline 0)."),
        "zero-stage wrapper reports its gate count");

    bist::WrapperOptions one;
    one.pipeline_stages = 1;
    const bist::WrapperRtl rtl_one = bist::generate_wrapper(shape, one);
    expect(rtl_one.ok, "one-stage wrapper generates");
    for (const std::string_view needle :
         {"// Collar gates: 76 total (mux 24, read isolation 4, pipeline 48).",
          "// Functional pipeline: 1 stage(s); the BIST controller path stays direct.",
          "reg pipe_en_0;", "reg pipe_we_0;", "reg [ADDR_W-1:0] pipe_addr_0;",
          "reg [DATA_W-1:0] pipe_wdata_0;", "pipe_en_0 <= func_en;", "pipe_we_0 <= func_we;",
          "pipe_addr_0 <= func_addr;", "pipe_wdata_0 <= func_wdata;", "end else if (bist_en) begin",
          "pipe_en_0 <= 1'b0;", "mem_en = pipe_en_0;", "mem_we = pipe_we_0;",
          "mem_addr = pipe_addr_0;", "mem_wdata = pipe_wdata_0;", "sram_bist_controller #(",
          ".start(bist_start && bist_en),"}) {
        expect(contains(rtl_one.text, needle),
               std::string("one-stage wrapper contains '") + std::string(needle) + "'");
    }
    expect(!contains(rtl_one.text, "mem_en = func_en;"),
           "one-stage wrapper bypasses through the pipeline register");

    bist::WrapperOptions two;
    two.pipeline_stages = 2;
    const bist::WrapperRtl rtl_two = bist::generate_wrapper(shape, two);
    expect(rtl_two.ok, "two-stage wrapper generates");
    for (const std::string_view needle :
         {"reg pipe_en_1;", "pipe_en_1 <= pipe_en_0;", "pipe_addr_1 <= pipe_addr_0;",
          "mem_en = pipe_en_1;", "mem_wdata = pipe_wdata_1;",
          "// Collar gates: 124 total (mux 24, read isolation 4, pipeline 96)."}) {
        expect(contains(rtl_two.text, needle),
               std::string("two-stage wrapper contains '") + std::string(needle) + "'");
    }

    bist::WrapperOptions too_many;
    too_many.pipeline_stages = 5;
    const bist::WrapperRtl refused = bist::generate_wrapper(shape, too_many);
    expect(!refused.ok && !refused.errors.empty() && refused.text.empty(),
           "wrapper refuses more than four pipeline stages");
}

void test_pipeline_model() {
    const bist::MemoryShape shape{2, 4};
    const std::vector<std::uint8_t> zeros{0, 0, 0, 0};

    // One stage: the write enters on the first cycle and commits on the next.
    bist::CollarModel model(shape, 1);
    expect(model.pipeline_stages() == 1, "model keeps its pipeline stage count");
    (void)model.functional_cycle({true, true, 2, {1, 0, 1, 1}});
    expect(model.memory().cell(2, 0) == 0, "a pipelined write does not commit on its input cycle");
    (void)model.functional_cycle({});
    expect(model.memory().cell(2, 0) == 1 && model.memory().cell(2, 3) == 1,
           "a pipelined write commits one cycle later");

    // One stage read: the address enters on one cycle and its data appears on
    // the next cycle's output.
    expect(model.functional_cycle({true, false, 2, {}}) == zeros,
           "pipelined read output is still the previous request");
    expect(model.functional_cycle({true, false, 2, {}}) == std::vector<std::uint8_t>{1, 0, 1, 1},
           "pipelined read returns the written data one cycle later");

    // Two stages delay the write by two cycles.
    bist::CollarModel two(shape, 2);
    expect(two.pipeline_stages() == 2, "two-stage model keeps its stage count");
    (void)two.functional_cycle({true, true, 1, {0, 1, 0, 1}});
    expect(two.memory().cell(1, 1) == 0, "two-stage write is not committed after one cycle");
    (void)two.functional_cycle({});
    expect(two.memory().cell(1, 1) == 0, "two-stage write is not committed after two cycles");
    (void)two.functional_cycle({});
    expect(two.memory().cell(1, 1) == 1 && two.memory().cell(1, 3) == 1,
           "two-stage write commits after two pipeline shifts");

    // BIST mode holds the functional pipeline clear, so a request captured
    // before the switch does not leak into the macro afterwards.
    bist::CollarModel guarded(shape, 1);
    (void)guarded.functional_cycle({true, true, 0, {1, 1, 1, 1}});
    guarded.set_bist_enable(true);
    expect(guarded.functional_cycle({}) == zeros, "BIST mode returns zero functional data");
    expect(guarded.bist_write(3, {1, 0, 1, 0}), "BIST write works with a pipeline model");
    expect(guarded.bist_read(3) == std::vector<std::uint8_t>{1, 0, 1, 0},
           "BIST read works with a pipeline model");
    guarded.set_bist_enable(false);
    (void)guarded.functional_cycle({});
    expect(guarded.memory().cell(0, 0) == 0,
           "a request captured before BIST mode does not reach the macro afterwards");
    expect(guarded.memory().cell(3, 0) == 1 && guarded.memory().cell(3, 2) == 1,
           "BIST-mode data stays in the shared macro");
}

}  // namespace

int main() {
    test_mux();
    test_functional_bypass();
    test_bist_muxing();
    test_wrapper_rtl();
    test_gate_count();
    test_wrapper_pipeline_rtl();
    test_pipeline_model();
    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "collar: all checks passed" << std::endl;
    return 0;
}
