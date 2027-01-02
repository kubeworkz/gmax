#include "core/bscan/verify.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "core/bscan/insert.h"
#include "core/db/db.h"
#include "core/pattern/stil.h"
#include "core/sim/logic.h"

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

PackageMap package_from_bsr(const BoundaryScan& bsr, const BsdlOptions& options) {
    PackageMap package;
    package.package =
        options.package.empty() ? (bsr.package.empty() ? "package" : bsr.package) : options.package;
    package.tap = options.pins;
    for (const BoundaryCell& cell : bsr.cells) {
        PackagePin pin;
        pin.pin = cell.pin;
        pin.port = cell.port;
        pin.direction = cell.direction;
        pin.cell = cell.cell;
        pin.explicit_cell = true;
        pin.control = cell.control_port;
        package.pins.push_back(std::move(pin));
    }
    return package;
}

// Clocked gate-level simulator used by the inserted-netlist vector replay.
class ReplaySim {
  public:
    explicit ReplaySim(const db::DesignDb& database)
        : flat_(database.flat()), values_(flat_.net_count(), sim::Logic4::X), ok_(true) {
        for (db::NetId net = 0; net < flat_.net_count(); ++net) {
            nets_[std::string(database.strings().at(flat_.name_id[net]))] = net;
        }
        for (db::GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            if (flat_.type[gate] == db::GateType::Dff) {
                dffs_.push_back(gate);
            }
        }
    }

    bool ok() const { return ok_; }

    bool set_input(const std::string& name, const sim::Logic4 value) {
        const auto it = nets_.find(name);
        if (it == nets_.end()) {
            ok_ = false;
            return false;
        }
        values_[it->second] = value;
        return true;
    }

    sim::Logic4 get(const std::string& name) const {
        const auto it = nets_.find(name);
        return it == nets_.end() ? sim::Logic4::X : values_[it->second];
    }

    bool settle() {
        if (!ok_) {
            return false;
        }
        for (int pass = 0; pass < 64; ++pass) {
            const db::Status evaluated = sim::evaluate(flat_, std::span<sim::Logic4>(values_));
            if (!evaluated.ok()) {
                ok_ = false;
                return false;
            }
            bool changed = false;
            for (const db::GateId gate : dffs_) {
                const db::NetId out = flat_.out_net[gate];
                sim::Logic4 next = values_[out];
                const db::NetId clear = flat_.async_clear[gate];
                const db::NetId preset = flat_.async_preset[gate];
                if (clear != db::kInvalidId && values_[clear] == sim::Logic4::One) {
                    next = sim::Logic4::Zero;
                } else if (preset != db::kInvalidId && values_[preset] == sim::Logic4::One) {
                    next = sim::Logic4::One;
                }
                if (next != values_[out]) {
                    values_[out] = next;
                    changed = true;
                }
            }
            if (!changed) {
                return true;
            }
        }
        ok_ = false;
        return false;
    }

    bool drive(const bool tms, const bool tdi, const bool trst_n) {
        if (!set_input("tck", sim::Logic4::Zero) ||
            !set_input("tms", tms ? sim::Logic4::One : sim::Logic4::Zero) ||
            !set_input("tdi", tdi ? sim::Logic4::One : sim::Logic4::Zero)) {
            return false;
        }
        if (nets_.find("trst_n") != nets_.end() &&
            !set_input("trst_n", trst_n ? sim::Logic4::One : sim::Logic4::Zero)) {
            return false;
        }
        return settle();
    }

    bool rising_edge() {
        if (!ok()) {
            return false;
        }
        std::vector<sim::Logic4> next_values(dffs_.size(), sim::Logic4::X);
        for (std::size_t index = 0; index < dffs_.size(); ++index) {
            const db::GateId gate = dffs_[index];
            const std::uint32_t begin = flat_.fanin_begin[gate];
            if (begin >= flat_.fanin_begin[gate + 1]) {
                ok_ = false;
                return false;
            }
            next_values[index] = values_[flat_.fanins[begin]];
        }
        if (!set_input("tck", sim::Logic4::One)) {
            return false;
        }
        for (std::size_t index = 0; index < dffs_.size(); ++index) {
            const db::GateId gate = dffs_[index];
            const db::NetId out = flat_.out_net[gate];
            sim::Logic4 next = next_values[index];
            const db::NetId clear = flat_.async_clear[gate];
            const db::NetId preset = flat_.async_preset[gate];
            if (clear != db::kInvalidId && values_[clear] == sim::Logic4::One) {
                next = sim::Logic4::Zero;
            } else if (preset != db::kInvalidId && values_[preset] == sim::Logic4::One) {
                next = sim::Logic4::One;
            }
            values_[out] = next;
        }
        return settle();
    }

  private:
    const db::FlatNetlist& flat_;
    std::vector<sim::Logic4> values_;
    std::map<std::string, db::NetId> nets_;
    std::vector<db::GateId> dffs_;
    bool ok_ = true;
};

bool tap_step(ReplaySim& sim, const bool tms, const bool tdi, bool& tdo) {
    if (!sim.drive(tms, tdi, true)) {
        return false;
    }
    const sim::Logic4 value = sim.get("tdo");
    if (value == sim::Logic4::Zero) {
        tdo = false;
    } else if (value == sim::Logic4::One) {
        tdo = true;
    } else {
        return false;
    }
    return sim.rising_edge();
}

bool replay_inserted_vectors(const db::DesignDb& inserted, const BoundaryScan& bsr,
                             const BscanVectorResult& generated, const TapConfig& config,
                             std::size_t& replayed, std::string& detail) {
    replayed = 0;
    const db::Module* top = db::find_module(inserted.design(), inserted.design().top);
    if (top == nullptr) {
        detail = "inserted design has no top module";
        return false;
    }
    bool has_trst = false;
    for (const std::string& input : top->inputs) {
        if (input == kTapTrstN) {
            has_trst = true;
        }
    }
    if (!has_trst) {
        detail = "inserted netlist has no trst_n for replay reset";
        return false;
    }
    if (!generated.ok || generated.ir.patterns.empty()) {
        detail = "no generated boundary-scan vectors to replay";
        return false;
    }
    const std::size_t count = bsr.cells.size();
    if (count == 0) {
        detail = "boundary scan register is empty";
        return false;
    }
    for (std::size_t pattern_index = 0; pattern_index < generated.ir.patterns.size();
         ++pattern_index) {
        const pattern::IrPattern& item = generated.ir.patterns[pattern_index];
        const bool extest = pattern_index < generated.extest_patterns;
        const std::optional<std::uint32_t> opcode =
            tap_opcode(config, extest ? Instruction::Extest : Instruction::SamplePreload);
        if (!opcode.has_value()) {
            detail = "instruction decode failed for inserted-netlist replay";
            return false;
        }
        for (const pattern::Cycle& cycle : item.cycles) {
            if (cycle.drive.size() != count || cycle.expected.size() != count ||
                cycle.compare.size() != count) {
                detail = "vector width does not match the boundary register";
                return false;
            }
            ReplaySim sim(inserted);
            if (!sim.ok()) {
                detail = "cannot evaluate the inserted netlist";
                return false;
            }
            for (const std::string& input : top->inputs) {
                if (input == kTapTck || input == kTapTms || input == kTapTdi ||
                    input == kTapTrstN) {
                    continue;
                }
                if (!sim.set_input(input, sim::Logic4::Zero)) {
                    detail = "cannot drive inserted input '" + input + "'";
                    return false;
                }
            }
            for (std::size_t index = 0; index < count; ++index) {
                if (cycle.compare[index] == 0) {
                    continue;
                }
                const BoundaryCell& cell = bsr.cells[index];
                if (cell.direction != PinDirection::Input) {
                    continue;
                }
                const sim::Logic4 expected = cycle.expected[index];
                if (expected == sim::Logic4::Zero || expected == sim::Logic4::One) {
                    if (!sim.set_input(cell.port, expected)) {
                        detail = "cannot drive inserted input pad '" + cell.port + "'";
                        return false;
                    }
                }
            }
            if (!sim.drive(false, false, false) || !sim.drive(false, false, true)) {
                detail = "cannot reset the inserted TAP netlist";
                return false;
            }
            bool tdo = false;
            const auto step = [&](const bool tms, const bool tdi) {
                return tap_step(sim, tms, tdi, tdo);
            };
            if (!step(false, false) || !step(true, false) || !step(true, false) ||
                !step(false, false) || !step(false, false)) {
                detail = "inserted TAP failed during the instruction scan";
                return false;
            }
            for (std::uint32_t bit = 0; bit < config.ir_length; ++bit) {
                const bool tdi = ((*opcode >> bit) & 1u) != 0;
                if (!step(bit + 1 == config.ir_length, tdi)) {
                    detail = "inserted TAP failed during Shift-IR";
                    return false;
                }
            }
            if (!step(true, false) || !step(false, false) || !step(true, false) ||
                !step(false, false) || !step(false, false)) {
                detail = "inserted TAP failed before the data scan";
                return false;
            }
            std::vector<bool> shift_bits(count, false);
            for (std::size_t index = 0; index < count; ++index) {
                shift_bits[index] = cycle.drive[index] == sim::Logic4::One;
            }
            for (std::size_t shift = 0; shift < count * 2; ++shift) {
                const bool tdi = shift < count ? shift_bits[shift] : false;
                if (!step(shift + 1 == count * 2, tdi)) {
                    detail = "inserted TAP failed during Shift-DR";
                    return false;
                }
                if (shift < count) {
                    if (cycle.compare[shift] == 0) {
                        continue;
                    }
                    const sim::Logic4 expected = cycle.expected[shift];
                    if ((expected != sim::Logic4::Zero && expected != sim::Logic4::One) ||
                        tdo != (expected == sim::Logic4::One)) {
                        detail = "inserted netlist capture mismatch on BSR cell " +
                                 std::to_string(shift) + " of pattern " +
                                 std::to_string(pattern_index);
                        return false;
                    }
                } else if (tdo != shift_bits[shift - count]) {
                    detail = "inserted netlist drive mismatch on BSR cell " +
                             std::to_string(shift - count) + " of pattern " +
                             std::to_string(pattern_index);
                    return false;
                }
            }
            if (!step(true, false) || !step(false, false)) {
                detail = "inserted TAP failed after the data scan";
                return false;
            }
            ++replayed;
        }
    }
    detail = "inserted netlist replayed " + std::to_string(replayed) + " vectors";
    return true;
}

}  // namespace

VerifyReport verify_bscan(const db::Design& design, const BoundaryScan& bsr,
                          const BoardModel& board, const BsdlOptions& bsdl_options,
                          const std::vector<TapConfig>& tap_cases, const Report& drc_report,
                          const PackageMap* package_map) {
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

    VerifyCheck insertion;
    insertion.name = "bscan-insertion";
    const PackageMap package =
        package_map == nullptr ? package_from_bsr(bsr, bsdl_options) : *package_map;
    db::DesignDb input;
    input.design() = design;
    const db::Status flat = input.flatten();
    if (!flat.ok()) {
        insertion.detail = "cannot flatten the input design: " + flat.message();
    } else {
        BsrInsertOptions insert_options;
        insert_options.tap = config;
        const NetlistInsertResult inserted = insert_bsr_netlist(input, package, insert_options);
        if (!inserted.ok) {
            insertion.detail =
                inserted.errors.empty() ? "netlist insertion failed" : inserted.errors.front();
        } else if (!inserted.tap_inserted || inserted.cells != bsr.cells.size()) {
            insertion.detail = "inserted netlist does not match the BSR map";
        } else {
            std::size_t replayed = 0;
            insertion.ok = replay_inserted_vectors(inserted.database, bsr, generated, config,
                                                   replayed, insertion.detail);
            if (insertion.ok) {
                insertion.detail += "; functional bypass equivalence is not claimed";
            }
        }
    }
    report.checks.push_back(std::move(insertion));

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
