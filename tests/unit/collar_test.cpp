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

}  // namespace

int main() {
    test_mux();
    test_functional_bypass();
    test_bist_muxing();
    test_wrapper_rtl();
    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "collar: all checks passed" << std::endl;
    return 0;
}
