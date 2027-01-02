// WP-211/WP-215 unit tests: the full WGL writer and the tester cycle/timing
// writer over the canonical pattern IR.

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "core/pattern/ir.h"
#include "core/pattern/tester.h"
#include "core/pattern/wgl.h"

namespace pattern = gmax::pattern;
namespace sim = gmax::sim;

namespace {

int failures = 0;

void expect(const bool condition, const std::string& label) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

pattern::PatternIr make_ir() {
    pattern::PatternIr ir;
    ir.pin_map = std::string(pattern::kPinMapVersion);
    ir.signals = {
        {"a", pattern::SignalDirection::Input, "a"},
        {"y", pattern::SignalDirection::Output, "y"},
    };
    ir.timing_sets = {{"wft_0", 10.0, 0.0, 5.0, 8.0, {"clk"}}};
    ir.scan_chains = {{"chain0", "si", "so", {"q0", "q1"}}};
    ir.capture_hash = "1234abcd";
    pattern::IrPattern item;
    item.id = 7;
    item.coverage = 1;
    item.detects = {{"n1", 1}};
    pattern::Cycle first;
    first.timing_set = "wft_0";
    first.group = 0;
    first.drive = {sim::Logic4::One, sim::Logic4::X};
    first.expected = {sim::Logic4::X, sim::Logic4::Zero};
    first.compare = {0, 1};
    first.mask = {0, 0};
    first.high_z = {0, 0};
    pattern::Cycle second;
    second.timing_set = "wft_0";
    second.group = 0;
    second.drive = {sim::Logic4::Zero, sim::Logic4::X};
    second.expected = {sim::Logic4::X, sim::Logic4::One};
    second.compare = {0, 1};
    second.mask = {0, 1};
    second.high_z = {0, 0};
    item.cycles = {first, second};
    pattern::ScanFrame frame;
    frame.phase = pattern::FramePhase::Load;
    frame.cycle = 0;
    frame.group = pattern::kNoFrameGroup;
    frame.pulses = {"clk"};
    frame.bits = {"q0", "q1"};
    frame.values = {sim::Logic4::One, sim::Logic4::X};
    frame.mask = {0, 1};
    item.frames = {frame};
    ir.patterns = {item};
    return ir;
}

void test_wgl() {
    const pattern::PatternIr ir = make_ir();
    std::string reason;
    expect(pattern::valid_ir(ir, reason), "fixture IR is valid");
    const std::string text = pattern::write_wgl(ir);
    expect(text.rfind("WGL\n", 0) == 0, "WGL header");
    expect(contains(text, "module patterns;"), "WGL default module");
    expect(contains(text, "pin-map logical-1"), "WGL pin-map comment");
    expect(contains(text, "hash "), "WGL hash comment");
    expect(contains(text, "signal a In;"), "WGL input signal");
    expect(contains(text, "signal y Out;"), "WGL output signal");
    expect(contains(text, "waveform_table wft_0 {"), "WGL waveform table");
    expect(contains(text, "period 10;"), "WGL period");
    expect(contains(text, "clocks clk;"), "WGL clock pulse");
    expect(contains(text, "scan chain chain0"), "WGL scan chain comment");
    expect(contains(text, "pattern p7 {"), "WGL pattern block");
    expect(contains(text, "coverage=1"), "WGL pattern annotation");
    expect(contains(text, "detects=n1:1"), "WGL detected fault");
    expect(contains(text, "V { a = 1; }"), "WGL drive vector");
    expect(contains(text, "C { y = 0; }"), "WGL compare vector");
    expect(contains(text, "C { y = X; }"), "WGL masked compare vector");
    expect(contains(text, "frame phase=load"), "WGL frame phase");
    expect(contains(text, "frame bits=q0,q1 values=1,X mask=0,1"), "WGL frame data");
    expect(pattern::write_wgl(ir) == text, "WGL output is deterministic");

    pattern::WglOptions options;
    options.module_name = "top";
    expect(contains(pattern::write_wgl(ir, options), "module top;"), "WGL module option");
}

void test_tester() {
    const pattern::PatternIr ir = make_ir();
    const std::string text = pattern::write_tester_cycles(ir);
    expect(text.rfind("gmax-tester-1\n", 0) == 0, "tester header");
    expect(contains(text, "pin_map:\n"), "tester pin map section");
    expect(contains(text, "pin a In a"), "tester input pin");
    expect(contains(text, "pin y Out y"), "tester output pin");
    expect(contains(text, "timing wft_0 period=10ns rise=0ns fall=5ns strobe=8ns clocks=clk"),
           "tester timing set");
    expect(contains(text, "cycles:\n"), "tester cycles section");
    expect(contains(text, "cycle 7 0 wft_0 0 | a In drive=1 expect=- cmp=0 mask=0 hz=0"),
           "tester first cycle drive");
    expect(contains(text, "| y Out drive=X expect=0 cmp=1 mask=0 hz=0"),
           "tester first cycle compare");
    expect(contains(text, "| y Out drive=X expect=X cmp=1 mask=1 hz=0"), "tester masked compare");
    expect(contains(text, "frames:\n"), "tester frames section");
    expect(contains(text, "frame 7 load cycle=0 group=4294967295 pulses=clk bits=q0,q1 "
                          "values=1,X mask=0,1"),
           "tester frame row");
    expect(pattern::write_tester_cycles(ir) == text, "tester output is deterministic");

    pattern::TesterOptions options;
    options.header = "vendor-cycle-1";
    options.time_unit = "ps";
    const std::string custom = pattern::write_tester_cycles(ir, options);
    expect(custom.rfind("vendor-cycle-1\n", 0) == 0, "tester header option");
    expect(contains(custom, "period=10ps"), "tester time unit option");
}

}  // namespace

int main() {
    test_wgl();
    test_tester();
    if (failures == 0) {
        std::cout << "pattern_writer: all tests passed\n";
        return 0;
    }
    std::cerr << failures << " test(s) failed\n";
    return 1;
}
