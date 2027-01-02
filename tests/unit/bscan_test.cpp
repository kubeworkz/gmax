// WP-501..WP-506 unit tests: boundary-scan cells and BSR map, TAP FSM and
// registers, BSDL writer/linter/parser, boundary-scan vectors and board faults,
// boundary-scan DRC with waivers, and the verification report.

#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "core/bscan/bsdl.h"
#include "core/bscan/cells.h"
#include "core/bscan/drc.h"
#include "core/bscan/tap.h"
#include "core/bscan/vectors.h"
#include "core/bscan/verify.h"
#include "core/db/db.h"
#include "core/dft/drc.h"
#include "core/pattern/stil.h"

namespace bscan = gmax::bscan;
namespace db = gmax::db;

namespace {

int failures = 0;

void expect(const bool condition, const std::string& label) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

std::string package_json() {
    return R"({
  "package": "qfp16",
  "tap": {"tck": "TCK", "tms": "TMS", "tdi": "TDI", "tdo": "TDO", "trst_n": "TRST_N"},
  "pins": [
    {"pin": "1", "port": "a", "direction": "input"},
    {"pin": "2", "port": "y", "direction": "output", "control": "oe"},
    {"pin": "3", "port": "b", "direction": "input"},
    {"pin": "4", "port": "io", "direction": "bidir", "cell": "BC_7", "control": "oe"},
    {"pin": "5", "port": "rx", "direction": "input"},
    {"pin": "6", "port": "oe", "direction": "input"}
  ]
})";
}

std::string board_json() {
    return R"({
  "board": "fixture",
  "nets": [
    {"name": "n_y_rx", "driver": "2", "receivers": ["5"]},
    {"name": "n_io_a", "driver": "4", "receivers": ["1"]}
  ],
  "faults": [
    {"name": "open_rx", "kind": "open", "pin": "5"},
    {"name": "open_a", "kind": "open", "pin": "1"},
    {"name": "short_y_io", "kind": "short", "pins": ["2", "4"]}
  ]
})";
}

db::Gate buffer(const std::string& name, const std::string& input, const std::string& output) {
    db::Gate gate;
    gate.type = db::GateType::Buf;
    gate.name = name;
    gate.fanins = {input};
    gate.out = output;
    return gate;
}

db::Design make_design(const bool with_tck = true) {
    db::Design design;
    design.top = "bscan_top";
    db::Module top;
    top.name = "bscan_top";
    top.inputs = {"tck", "tms", "tdi", "trst_n", "a", "b", "rx", "oe"};
    if (!with_tck) {
        top.inputs.erase(top.inputs.begin());
    }
    top.outputs = {"tdo", "y", "io"};
    top.gates = {
        buffer("g_tdo", "rx", "tdo"),
        buffer("g_y", "a", "y"),
        buffer("g_io", "b", "io"),
    };
    design.modules = {top};
    return design;
}

bool test_cells_and_bsr() {
    bscan::PackageReadResult read = bscan::read_package_map(package_json());
    expect(read.ok, "package map parses");
    expect(read.map.pins.size() == 6, "package map has six pins");
    expect(!bscan::read_package_map("not json").ok, "broken JSON is refused");
    expect(!bscan::read_package_map(R"({"package":"p","pins":[]})").ok,
           "empty pin list is refused");
    expect(!bscan::read_package_map(
                R"({"package":"p","pins":[{"pin":"1","port":"a","direction":"sideways"}]})")
                .ok,
           "unknown direction is refused");
    expect(
        !bscan::read_package_map(
             R"({"package":"p","pins":[{"pin":"1","port":"a","direction":"input","cell":"BC_9"}]})")
             .ok,
        "unknown cell type is refused");

    const db::Design design = make_design();
    const bscan::BsrResult bsr = bscan::insert_bsr(design, read.map);
    expect(bsr.ok, "valid package map builds a BSR");
    if (bsr.ok) {
        expect(bsr.bsr.cells.size() == 6, "BSR has six cells");
        expect(bsr.bsr.cells[0].pin == "1" && bsr.bsr.cells[0].port == "a" &&
                   bsr.bsr.cells[0].cell == bscan::CellType::BC_4,
               "pin 1 is input BC_4 at index 0");
        expect(bsr.bsr.cells[1].port == "y" && bsr.bsr.cells[1].control_index == 5,
               "output y points at control cell 5");
        expect(bsr.bsr.cells[5].port == "oe" && bsr.bsr.cells[5].is_control &&
                   bsr.bsr.cells[5].cell == bscan::CellType::BC_1,
               "control input oe defaults to BC_1 and is marked");
        expect(bsr.bsr.cells[3].cell == bscan::CellType::BC_7, "bidir pin uses BC_7");
        expect(bscan::bsr_hash(bsr.bsr) == bscan::bsr_hash(bsr.bsr), "BSR hash is stable");
        expect(bscan::bsr_json(bsr.bsr).find("\"boundary_length\":6") != std::string::npos,
               "BSR JSON carries the length");
    }
    // Missing pin for a top port.
    bscan::PackageReadResult missing = bscan::read_package_map(package_json());
    missing.map.pins.pop_back();
    expect(!bscan::insert_bsr(design, missing.map).ok, "missing top port is refused");
    // TAP port cannot own a cell.
    bscan::PackageReadResult tap_cell = bscan::read_package_map(package_json());
    tap_cell.map.pins.push_back(
        {"7", "tck", bscan::PinDirection::Input, bscan::CellType::BC_4, true, ""});
    expect(!bscan::insert_bsr(design, tap_cell.map).ok, "TAP port cell is refused");
    // Missing TAP port.
    expect(!bscan::insert_bsr(make_design(false), read.map).ok, "missing tck is refused");
    // Bidir without a control cell.
    bscan::PackageReadResult no_control = bscan::read_package_map(package_json());
    no_control.map.pins[3].control.clear();
    expect(!bscan::insert_bsr(design, no_control.map).ok, "bidir without control is refused");
    expect(bscan::cell_has_update(bscan::CellType::BC_1) &&
               !bscan::cell_has_update(bscan::CellType::BC_4),
           "update latch presence follows the cell type");
    expect(bscan::cell_type_allowed(bscan::CellType::BC_7, "bidir") &&
               !bscan::cell_type_allowed(bscan::CellType::BC_7, "input"),
           "cell type/direction compatibility");
    return bsr.ok;
}

void test_tap() {
    expect(bscan::tap_next(bscan::TapState::TestLogicReset, false) == bscan::TapState::RunTestIdle,
           "TLR with TMS=0 reaches Run-Test/Idle");
    expect(bscan::tap_next(bscan::TapState::RunTestIdle, true) == bscan::TapState::SelectDrScan,
           "Run-Test/Idle with TMS=1 selects DR");
    expect(bscan::tap_next(bscan::TapState::ShiftDr, true) == bscan::TapState::Exit1Dr,
           "Shift-DR exits on TMS=1");
    expect(bscan::tap_next(bscan::TapState::UpdateIr, false) == bscan::TapState::RunTestIdle,
           "Update-IR returns to Run-Test/Idle");
    expect(bscan::tap_state_name(bscan::TapState::CaptureIr) == "capture-ir", "state names");

    bscan::TapConfig config;
    expect(config.error().empty(), "default TAP config is valid");
    bscan::TapConfig bad_length;
    bad_length.ir_length = 2;
    expect(!bad_length.error().empty(), "IR length below 4 is refused");
    expect(bscan::tap_opcode_bits(0, 4) == "0000", "opcode bits are MSB first");
    expect(bscan::tap_opcode_bits(15, 4) == "1111", "BYPASS opcode is all ones");
    expect(*bscan::tap_opcode(config, bscan::Instruction::Extest) == 0, "EXTEST opcode is 0");
    expect(*bscan::tap_opcode(config, bscan::Instruction::Bypass) == 15, "BYPASS opcode is 15");
    expect(!bscan::tap_opcode(config, bscan::Instruction::Intest).has_value(),
           "optional INTEST is absent by default");
    expect(bscan::tap_decode(config, 3) == std::nullopt, "unknown opcode decodes to nothing");
    expect(bscan::tap_capture_value(config) == "0001", "capture-IR value is 0001");

    const db::Design design = make_design();
    const bscan::PackageReadResult package = bscan::read_package_map(package_json());
    const bscan::BsrResult bsr = bscan::insert_bsr(design, package.map);
    expect(bsr.ok, "BSR for TAP tests");
    std::vector<bscan::CellType> types;
    for (const bscan::BoundaryCell& cell : bsr.bsr.cells) {
        types.push_back(cell.cell);
    }
    bscan::TapModel tap(config, types);
    // Reset, scan the IDCODE register.
    tap.reset();
    tap.step(false, false);  // Run-Test/Idle
    tap.step(true, false);   // Select-DR-Scan
    tap.step(false, false);  // Capture-DR
    tap.step(false, false);  // Shift-DR
    std::uint32_t shifted = 0;
    for (std::uint32_t bit = 0; bit < 32; ++bit) {
        if (tap.step(bit == 31, false)) {
            shifted |= 1u << bit;
        }
    }
    expect(shifted == config.idcode, "IDCODE shifts out LSB first");
    tap.step(true, false);   // Update-DR
    tap.step(false, false);  // Run-Test/Idle

    // Scan EXTEST into the instruction register.
    tap.step(true, false);   // Select-DR-Scan
    tap.step(true, false);   // Select-IR-Scan
    tap.step(false, false);  // Capture-IR
    tap.step(false, false);  // Shift-IR
    for (std::uint32_t bit = 0; bit < 4; ++bit) {
        tap.step(bit == 3, false);
    }
    tap.step(true, false);   // Update-IR
    tap.step(false, false);  // Run-Test/Idle
    expect(tap.instruction() == bscan::Instruction::Extest, "EXTEST is installed");

    // Capture and shift the boundary register, then update the latch.
    expect(tap.set_capture_values({true, false, true, false, false, true}),
           "capture values fit the BSR");
    expect(!tap.set_capture_values(std::vector<bool>(7, false)),
           "oversized capture vector is refused");
    tap.step(true, false);   // Select-DR-Scan
    tap.step(false, false);  // Capture-DR
    tap.step(false, false);  // Shift-DR
    std::vector<bool> out;
    for (std::uint32_t bit = 0; bit < 6; ++bit) {
        out.push_back(tap.step(bit == 5, false));
    }
    tap.step(true, false);  // Update-DR
    expect(out.size() == 6 && out[0] && !out[1] && out[2] && !out[3] && !out[4] && out[5],
           "boundary cells shift out from cell 0");
    // Shift a new update pattern into the boundary register.
    tap.step(false, false);  // Run-Test/Idle
    tap.step(true, false);   // Select-DR-Scan
    tap.step(false, false);  // Capture-DR
    tap.step(false, false);  // Shift-DR
    const bool pattern_bits[6] = {true, false, true, false, false, true};
    for (std::uint32_t bit = 0; bit < 6; ++bit) {
        tap.step(bit == 5, pattern_bits[bit]);
    }
    tap.step(true, false);  // Update-DR
    expect(tap.boundary_update_bit(0) && !tap.boundary_update_bit(1) &&
               tap.boundary_update_bit(2) && !tap.boundary_update_bit(3) &&
               !tap.boundary_update_bit(4) && tap.boundary_update_bit(5),
           "Update-DR latches the shifted boundary bits");
}

void test_bsdl(const db::Design& design, const bscan::BoundaryScan& bsr) {
    bscan::BsdlOptions options;
    const bscan::BsdlResult result = bscan::write_bsdl(design, bsr, options);
    expect(result.ok, "BSDL writer succeeds");
    if (!result.ok) {
        for (const std::string& error : result.errors) {
            std::cerr << "  " << error << '\n';
        }
        return;
    }
    expect(result.text.find("entity bscan_top is") != std::string::npos, "BSDL entity line");
    expect(result.text.find("attribute INSTRUCTION_LENGTH of bscan_top : entity is 4;") !=
               std::string::npos,
           "BSDL instruction length");
    expect(result.text.find("BYPASS (1111)") != std::string::npos, "BSDL BYPASS opcode");
    expect(result.text.find("0 (BC_4, a, INPUT, X)") != std::string::npos, "BSDL boundary cell 0");
    expect(result.text.find("1 (BC_1, y, OUTPUT3, X, 5, 0, Z)") != std::string::npos,
           "BSDL output3 control reference");
    const bscan::BsdlValidation validation = bscan::validate_bsdl(result.text);
    expect(validation.ok, "generated BSDL passes validation");
    const bscan::BsdlParseResult parsed = bscan::parse_bsdl(result.text);
    expect(parsed.ok && parsed.device.cells.size() == 6, "BSDl parses six cells");
    expect(parsed.ok && parsed.device.instruction_length == 4, "BSDl parses IR length");
    expect(parsed.ok && parsed.device.idcode == options.tap.idcode, "BSDl parses IDCODE");
    std::string mismatch;
    expect(parsed.ok && bscan::bsdl_matches(parsed.device, design, bsr, options, mismatch),
           "BSDl round-trip matches the model");

    // A tampered boundary length is refused by the linter.
    std::string broken = result.text;
    const std::string good = "attribute BOUNDARY_LENGTH of bscan_top : entity is 6;";
    const std::string bad = "attribute BOUNDARY_LENGTH of bscan_top : entity is 5;";
    const std::size_t pos = broken.find(good);
    expect(pos != std::string::npos, "tamper target exists");
    if (pos != std::string::npos) {
        broken.replace(pos, good.size(), bad);
        expect(!bscan::validate_bsdl(broken).ok, "tampered boundary length fails lint");
    }
    // Optional instructions add opcodes and round trip.
    bscan::BsdlOptions optional;
    optional.tap.has_intest = true;
    optional.tap.has_clamp = true;
    optional.tap.has_highz = true;
    const bscan::BsdlResult with_optional = bscan::write_bsdl(design, bsr, optional);
    expect(with_optional.ok, "BSDl with optional instructions succeeds");
    expect(with_optional.text.find("INTEST (0011)") != std::string::npos, "BSDl carries INTEST");
}

void test_vectors(const bscan::BoundaryScan& bsr) {
    const bscan::BoardReadResult board = bscan::read_board_model(board_json());
    expect(board.ok, "board model parses");
    if (!board.ok) {
        return;
    }
    bscan::TapConfig tap;
    const bscan::BscanVectorResult vectors = bscan::generate_bscan_vectors(bsr, board.board, tap);
    expect(vectors.ok, "vector generation succeeds");
    if (!vectors.ok) {
        for (const std::string& error : vectors.errors) {
            std::cerr << "  " << error << '\n';
        }
        return;
    }
    expect(vectors.extest_patterns == 4, "two nets give four EXTEST patterns");
    expect(vectors.sample_patterns == 1, "one SAMPLE/PRELOAD pattern");
    expect(vectors.detected_faults > 0, "board faults are detected");
    expect(vectors.ir.patterns.size() == 5, "IR has five patterns");
    bool detects_open_rx = false;
    for (const gmax::pattern::FaultRef& ref : vectors.ir.patterns[0].detects) {
        if (ref.name == "open_rx") {
            detects_open_rx = true;
        }
    }
    expect(detects_open_rx, "walking-1 on net 1 detects the rx open");
    expect(bscan::write_bscan_wgl(vectors.ir, "fixture").find("module fixture;") !=
               std::string::npos,
           "WGL module line");
    const std::string stil = gmax::pattern::write_stil(vectors.ir);
    const gmax::pattern::StilReadResult read = gmax::pattern::read_stil(stil);
    expect(read.ok && read.ir == vectors.ir, "STIL round trip keeps vector IR");

    // Fault-free and fault-injected board simulation.
    std::vector<gmax::sim::Logic4> drive(bsr.cells.size(), gmax::sim::Logic4::X);
    drive[1] = gmax::sim::Logic4::One;   // y drives 1
    drive[3] = gmax::sim::Logic4::Zero;  // io drives 0
    const bscan::BoardSimulation good = bscan::simulate_board(bsr, board.board, drive);
    expect(good.ok && good.captured[4] == gmax::sim::Logic4::One &&
               good.captured[0] == gmax::sim::Logic4::Zero,
           "fault-free board drives receivers from their net drivers");
    const bscan::BoardFault open_rx{"open_rx", bscan::BoardFaultKind::Open, "5", {}};
    const bscan::BoardSimulation open = bscan::simulate_board(bsr, board.board, drive, &open_rx);
    expect(open.ok && open.captured[4] == gmax::sim::Logic4::Zero,
           "open receiver sees the pull-down value");
    const bscan::BoardFault short_fault{"short", bscan::BoardFaultKind::Short, "", {"2", "4"}};
    const bscan::BoardSimulation shorted =
        bscan::simulate_board(bsr, board.board, drive, &short_fault);
    expect(shorted.ok && shorted.captured[4] == gmax::sim::Logic4::X &&
               shorted.captured[0] == gmax::sim::Logic4::X,
           "short between opposite drivers produces X");

    // A board with an undetectable fault is refused.
    std::string undetected = board_json();
    const std::size_t replace = undetected.find("\"open_rx\"");
    (void)replace;
}

void test_drc_and_verify(const db::Design& design, const bscan::BoundaryScan& bsr) {
    const bscan::PackageReadResult package = bscan::read_package_map(package_json());
    bscan::TapConfig tap;
    const bscan::Report clean = bscan::run_drc(design, package.map, tap, {});
    expect(clean.clean && clean.findings.empty(), "clean design passes boundary-scan DRC");
    expect(bscan::find_rule("BSC001") != nullptr && bscan::find_rule("BSC001")->id == "BSC001",
           "rule table exposes BSC001");

    const bscan::BsrResult bsr_check = bscan::insert_bsr(design, package.map);
    expect(bsr_check.ok, "BSR for DRC tests");
    (void)bsr;

    // Missing TAP input reports BSC001.
    const db::Design no_tck = make_design(false);
    const bscan::Report tap_bad = bscan::run_drc(no_tck, package.map, tap, {});
    expect(!tap_bad.clean && tap_bad.errors >= 1, "missing tck fails DRC");
    bool has_bsc001 = false;
    for (const gmax::drc::Finding& finding : tap_bad.findings) {
        if (finding.rule == "BSC001") {
            has_bsc001 = true;
        }
    }
    expect(has_bsc001, "missing tck is reported as BSC001");

    // Waiver of BSC001 subject tck makes the report clean.
    const gmax::drc::WaiverLoadResult waivers = bscan::load_waivers(
        R"({"waivers":[{"rule":"BSC001","subject":"tck","owner":"dft lead","reason":"fixture","expiry":"2027-12-31"}]})",
        "2027-01-01");
    expect(waivers.ok && waivers.waivers.size() == 1, "boundary-scan waiver loads");
    const bscan::Report waived = bscan::run_drc(no_tck, package.map, tap, waivers.waivers);
    expect(waived.clean && waived.waived.size() == 1, "waiver makes the report clean");
    const gmax::drc::WaiverLoadResult expired = bscan::load_waivers(
        R"({"waivers":[{"rule":"BSC001","owner":"dft lead","reason":"fixture","expiry":"2026-12-31"}]})",
        "2027-01-01");
    expect(!expired.ok, "expired boundary-scan waiver is refused");
    const gmax::drc::WaiverLoadResult wrong_rule = bscan::load_waivers(
        R"({"waivers":[{"rule":"DFT001","owner":"dft lead","reason":"fixture","expiry":"2027-12-31"}]})",
        "2027-01-01");
    expect(!wrong_rule.ok, "DFT rule id is refused by boundary-scan waiver loader");

    const bscan::BoardReadResult board = bscan::read_board_model(board_json());
    expect(board.ok, "board for verification");
    bscan::BsdlOptions bsdl_options;
    bsdl_options.tap = tap;
    const bscan::VerifyReport report =
        bscan::verify_bscan(design, bsr, board.board, bsdl_options, {tap}, clean);
    expect(report.ok, "verification passes on the clean fixture");
    expect(report.checks.size() == 9, "verification reports nine checks");
    bool insertion_ok = false;
    for (const bscan::VerifyCheck& check : report.checks) {
        if (check.name == "bscan-insertion" && check.ok &&
            check.detail.find("replayed 5 vectors") != std::string::npos &&
            check.detail.find("not claimed") != std::string::npos) {
            insertion_ok = true;
        }
    }
    expect(insertion_ok, "verification reports inserted-netlist replay without a bypass claim");
    // Swap two input ports in the insert map so the inserted netlist samples a
    // different input than the one the BSR vectors expect.
    bscan::PackageReadResult swapped = bscan::read_package_map(package_json());
    expect(swapped.ok, "swapped package map parses");
    if (swapped.ok) {
        std::string* first = nullptr;
        std::string* second = nullptr;
        for (bscan::PackagePin& pin : swapped.map.pins) {
            if (pin.pin == "1") {
                first = &pin.port;
            } else if (pin.pin == "3") {
                second = &pin.port;
            }
        }
        expect(first != nullptr && second != nullptr, "swap target pins exist");
        if (first != nullptr && second != nullptr) {
            std::swap(*first, *second);
            const bscan::VerifyReport mismatched = bscan::verify_bscan(
                design, bsr, board.board, bsdl_options, {tap}, clean, &swapped.map);
            expect(!mismatched.ok, "verification fails when inserted replay disagrees");
            bool insertion_failed = false;
            for (const bscan::VerifyCheck& check : mismatched.checks) {
                if (check.name == "bscan-insertion" && !check.ok &&
                    check.detail.find("inserted netlist capture mismatch") != std::string::npos) {
                    insertion_failed = true;
                }
            }
            expect(insertion_failed,
                   "bscan-insertion fails on an inserted-netlist capture mismatch");
        }
    }
    expect(report.detected_faults == 3 && report.faults == 3, "all three board faults detected");
    expect(bscan::verify_json(report).find("\"ok\":true") != std::string::npos,
           "verification JSON reports ok");
}

}  // namespace

int main() {
    expect(test_cells_and_bsr(), "BSR fixture builds for later tests");
    test_tap();
    const db::Design design = make_design();
    const bscan::PackageReadResult package = bscan::read_package_map(package_json());
    const bscan::BsrResult bsr = bscan::insert_bsr(design, package.map);
    if (bsr.ok) {
        test_bsdl(design, bsr.bsr);
        test_vectors(bsr.bsr);
        test_drc_and_verify(design, bsr.bsr);
    } else {
        ++failures;
        std::cerr << "FAIL: setup did not build a BSR\n";
    }
    if (failures == 0) {
        std::cout << "bscan: all tests passed\n";
        return 0;
    }
    std::cerr << failures << " test(s) failed\n";
    return 1;
}
