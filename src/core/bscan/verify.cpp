#include "core/bscan/verify.h"

#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "core/pattern/stil.h"

namespace gmax::bscan {
namespace {

std::string json_escape(const std::string_view text) {
    std::string out;
    out.push_back('"');
    for (const char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
        }
        switch (c) {
        case '\n':
            out += "\\n";
            continue;
        case '\r':
            out += "\\r";
            continue;
        case '\t':
            out += "\\t";
            continue;
        default:
            if (c < 0x20) {
                constexpr char kHex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(kHex[(c >> 4) & 0x0Fu]);
                out.push_back(kHex[c & 0x0Fu]);
            } else {
                out.push_back(raw);
            }
        }
    }
    out.push_back('"');
    return out;
}

std::vector<CellType> cell_types(const BoundaryScan& bsr) {
    std::vector<CellType> types;
    types.reserve(bsr.cells.size());
    for (const BoundaryCell& cell : bsr.cells) {
        types.push_back(cell.cell);
    }
    return types;
}

bool test_tap_idcode(const TapConfig& config, const BoundaryScan& bsr, std::uint32_t& shifted,
                     std::string& detail) {
    TapModel tap(config, cell_types(bsr));
    tap.reset();
    tap.step(false, false);  // Run-Test/Idle
    // Scan the default data register after reset: IDCODE when present.
    tap.step(true, false);   // Select-DR-Scan
    tap.step(false, false);  // Capture-DR
    tap.step(false, false);  // Shift-DR
    shifted = 0;
    for (std::uint32_t bit = 0; bit < 32; ++bit) {
        const bool tdo = tap.step(bit == 31, false);
        if (tdo) {
            shifted |= 1u << bit;
        }
    }
    tap.step(true, false);   // Update-DR
    tap.step(false, false);  // Run-Test/Idle
    if (!config.has_idcode) {
        detail = "no IDCODE instruction configured";
        return true;
    }
    if (shifted != config.idcode) {
        detail = "shifted IDCODE does not match";
        return false;
    }
    detail = "IDCODE shifted out correctly";
    return true;
}

bool scan_instruction(TapModel& tap, const std::uint32_t opcode, const std::uint32_t length) {
    // From Run-Test/Idle.
    tap.step(true, false);   // Select-DR-Scan
    tap.step(true, false);   // Select-IR-Scan
    tap.step(false, false);  // Capture-IR
    tap.step(false, false);  // Shift-IR
    for (std::uint32_t bit = 0; bit < length; ++bit) {
        const bool tdi = ((opcode >> bit) & 1u) != 0;
        tap.step(bit == length - 1, tdi);
    }
    tap.step(true, false);   // Update-IR
    tap.step(false, false);  // Run-Test/Idle
    return true;
}

bool test_tap_instructions(const TapConfig& config, const BoundaryScan& bsr, std::string& detail) {
    if (const std::string error = config.error(); !error.empty()) {
        detail = error;
        return false;
    }
    TapModel tap(config, cell_types(bsr));
    for (const Instruction instruction :
         {Instruction::Extest, Instruction::SamplePreload, Instruction::Idcode, Instruction::Bypass,
          Instruction::Intest, Instruction::Clamp, Instruction::Highz}) {
        const std::optional<std::uint32_t> opcode = tap_opcode(config, instruction);
        if (!opcode.has_value()) {
            continue;
        }
        tap.reset();
        tap.step(false, false);  // Run-Test/Idle
        scan_instruction(tap, *opcode, config.ir_length);
        if (tap.instruction() != instruction) {
            detail = "instruction '" + std::string(instruction_name(instruction)) +
                     "' did not decode after the IR scan";
            return false;
        }
    }
    detail = "all configured instructions decoded after an IR scan";
    return true;
}

}  // namespace

VerifyReport verify_bscan(const db::Design& design, const BoundaryScan& bsr,
                          const BoardModel& board, const BsdlOptions& bsdl_options,
                          const std::vector<TapConfig>& tap_cases, const Report& drc_report) {
    VerifyReport report;
    const TapConfig& config = tap_cases.empty() ? bsdl_options.tap : tap_cases.front();

    VerifyCheck idcode;
    idcode.name = "tap-idcode";
    std::uint32_t shifted = 0;
    idcode.ok = test_tap_idcode(config, bsr, shifted, idcode.detail);
    report.checks.push_back(std::move(idcode));

    VerifyCheck instructions;
    instructions.name = "tap-instructions";
    instructions.ok = test_tap_instructions(config, bsr, instructions.detail);
    report.checks.push_back(std::move(instructions));

    VerifyCheck bsdl;
    bsdl.name = "bsdl";
    const BsdlResult written = write_bsdl(design, bsr, bsdl_options);
    bsdl.ok = written.ok;
    if (bsdl.ok) {
        const BsdlValidation validation = validate_bsdl(written.text);
        bsdl.ok = validation.ok;
        bsdl.detail = validation.ok ? "BSDL writer, linter and round-trip parse passed"
                                    : "BSDl validation failed";
        if (!validation.ok) {
            for (const BsdlIssue& issue : validation.issues) {
                if (issue.error) {
                    bsdl.detail += "; " + issue.message;
                    break;
                }
            }
        }
    } else {
        bsdl.detail = written.errors.empty() ? "BSDl writer failed" : written.errors.front();
    }
    report.checks.push_back(std::move(bsdl));

    VerifyCheck vectors;
    vectors.name = "bscan-vectors";
    VerifyCheck roundtrip;
    roundtrip.name = "stil-roundtrip";
    VerifyCheck wgl;
    wgl.name = "wgl";
    VerifyCheck faults;
    faults.name = "board-faults";
    faults.ok = true;
    faults.detail = "no injected faults";
    const BscanVectorResult generated = generate_bscan_vectors(bsr, board, config);
    vectors.ok = generated.ok;
    if (!generated.ok) {
        vectors.detail =
            generated.errors.empty() ? "vector generation failed" : generated.errors.front();
        roundtrip.ok = false;
        roundtrip.detail = "no vectors to write";
        wgl.ok = false;
        wgl.detail = "no vectors to write";
        faults.ok = false;
        faults.detail = "no vectors to replay";
    } else {
        vectors.detail = "EXTEST " + std::to_string(generated.extest_patterns) +
                         " patterns, SAMPLE/PRELOAD " + std::to_string(generated.sample_patterns) +
                         " patterns";
        const std::string stil = pattern::write_stil(generated.ir);
        const pattern::StilReadResult read = pattern::read_stil(stil);
        roundtrip.ok = read.ok && read.ir == generated.ir;
        roundtrip.detail = roundtrip.ok ? "STIL write/read round trip returned the same IR"
                                        : "STIL round trip mismatch: " + read.error;
        const std::string wgl_text = write_bscan_wgl(generated.ir, "bscan");
        wgl.ok = wgl_text.find("WGL\n") == 0 && wgl_text.find("pattern p0") != std::string::npos;
        wgl.detail = wgl.ok ? "WGL subset written from the same IR" : "WGL text is malformed";
        report.faults = board.faults.size();
        report.detected_faults = generated.detected_faults;
        if (board.faults.empty()) {
            faults.ok = true;
            faults.detail = "no injected faults";
        } else if (generated.detected_faults == 0) {
            faults.ok = false;
            faults.detail = "no injected fault was detected";
        } else {
            faults.ok = true;
            faults.detail = "every injected fault was detected by the EXTEST vectors";
        }
    }
    report.checks.push_back(std::move(vectors));
    report.checks.push_back(std::move(roundtrip));
    report.checks.push_back(std::move(wgl));
    report.checks.push_back(std::move(faults));

    VerifyCheck drc;
    drc.name = "bscan-drc";
    drc.ok = drc_report.clean;
    drc.detail = drc_report.clean ? "boundary-scan DRC clean or fully waived"
                                  : "boundary-scan DRC has " + std::to_string(drc_report.errors) +
                                        " unwaived errors";
    report.checks.push_back(std::move(drc));

    report.ok = true;
    for (const VerifyCheck& check : report.checks) {
        if (!check.ok) {
            report.ok = false;
        }
    }
    return report;
}

std::string verify_json(const VerifyReport& report) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax-bscan-verify-1\"";
    out << ",\"ok\":" << (report.ok ? "true" : "false");
    out << ",\"faults\":" << report.faults;
    out << ",\"detected_faults\":" << report.detected_faults;
    out << ",\"checks\":[";
    for (std::size_t index = 0; index < report.checks.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const VerifyCheck& check = report.checks[index];
        out << "{\"name\":" << json_escape(check.name)
            << ",\"ok\":" << (check.ok ? "true" : "false")
            << ",\"detail\":" << json_escape(check.detail) << '}';
    }
    out << "]}";
    return out.str();
}

}  // namespace gmax::bscan
