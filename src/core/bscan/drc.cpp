#include "core/bscan/drc.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/frontend/json.h"

namespace gmax::bscan {
namespace {

using frontend::JsonValue;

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

bool valid_date(const std::string_view text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return false;
    }
    auto digits = [&](const std::size_t begin, const std::size_t length, int& value) {
        value = 0;
        for (std::size_t i = begin; i < begin + length; ++i) {
            if (text[i] < '0' || text[i] > '9') {
                return false;
            }
            value = value * 10 + (text[i] - '0');
        }
        return true;
    };
    int year = 0;
    int month = 0;
    int day = 0;
    if (!digits(0, 4, year) || !digits(5, 2, month) || !digits(8, 2, day)) {
        return false;
    }
    if (year < 1 || month < 1 || month > 12 || day < 1) {
        return false;
    }
    static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int limit = kDays[month - 1];
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) {
        limit = 29;
    }
    return day <= limit;
}

std::string subject_from(const std::string& error) {
    if (error.rfind("pin '", 0) == 0) {
        const std::size_t end = error.find('\'', 5);
        if (end != std::string::npos) {
            return error.substr(5, end - 5);
        }
    }
    if (error.rfind("cell '", 0) == 0) {
        const std::size_t end = error.find('\'', 6);
        if (end != std::string::npos) {
            return error.substr(6, end - 6);
        }
    }
    return "package";
}

std::string classify_error(const std::string& error) {
    if (error.find("TAP") != std::string::npos) {
        return "BSC001";
    }
    if (error.find("duplicate") != std::string::npos) {
        return "BSC003";
    }
    return "BSC002";
}

}  // namespace

const std::vector<drc::RuleInfo>& rule_table() {
    static const std::vector<drc::RuleInfo> rules = {
        {"BSC001", "TAP pin conflicts", drc::Severity::Error, "None"},
        {"BSC002", "BSR reachability", drc::Severity::Error, "None"},
        {"BSC003", "chain integrity", drc::Severity::Error, "None"},
        {"BSC004", "instruction coverage", drc::Severity::Error, "None"},
    };
    return rules;
}

const drc::RuleInfo* find_rule(const std::string_view id) {
    for (const drc::RuleInfo& rule : rule_table()) {
        if (rule.id == id) {
            return &rule;
        }
    }
    return nullptr;
}

drc::WaiverLoadResult load_waivers(const std::string_view text, const std::string_view today) {
    drc::WaiverLoadResult result;
    JsonValue root;
    std::string parse_error;
    if (!frontend::parse_json(text, root, parse_error)) {
        result.errors.push_back("waiver file is not valid JSON: " + parse_error);
        return result;
    }
    if (!root.is_object()) {
        result.errors.push_back("waiver file must be a JSON object");
        return result;
    }
    const JsonValue* list = root.find("waivers");
    if (list == nullptr || !list->is_array()) {
        result.errors.push_back("waiver file needs a 'waivers' array");
        return result;
    }
    for (std::size_t index = 0; index < list->array.size(); ++index) {
        const JsonValue& entry = *list->array[index];
        const std::string label = "waiver " + std::to_string(index + 1);
        if (!entry.is_object()) {
            result.errors.push_back(label + ": entry must be a JSON object");
            continue;
        }
        drc::Waiver waiver;
        bool ok = true;
        auto read = [&](const char* key, std::string& target, const bool required) {
            const JsonValue* field = entry.find(key);
            if (field == nullptr) {
                if (required) {
                    result.errors.push_back(label + ": '" + std::string(key) + "' is missing");
                    ok = false;
                }
                return;
            }
            if (!field->is_string()) {
                result.errors.push_back(label + ": '" + std::string(key) + "' must be a string");
                ok = false;
                return;
            }
            target = field->text;
        };
        read("rule", waiver.rule, true);
        read("subject", waiver.subject, false);
        read("owner", waiver.owner, true);
        read("reason", waiver.reason, true);
        read("expiry", waiver.expiry, true);
        if (!ok) {
            continue;
        }
        if (find_rule(waiver.rule) == nullptr) {
            result.errors.push_back(label + ": '" + waiver.rule +
                                    "' is not a boundary-scan rule id");
            ok = false;
        }
        if (waiver.owner.empty() || waiver.reason.empty()) {
            result.errors.push_back(label + ": owner and reason must not be empty");
            ok = false;
        }
        if (!valid_date(waiver.expiry)) {
            result.errors.push_back(label + ": expiry '" + waiver.expiry +
                                    "' is not a valid YYYY-MM-DD date");
            ok = false;
        } else if (waiver.expiry < today) {
            result.errors.push_back(label + ": expiry " + waiver.expiry + " is before " +
                                    std::string(today) + ", so the waiver is expired");
            ok = false;
        }
        if (ok) {
            result.waivers.push_back(std::move(waiver));
        }
    }
    result.ok = result.errors.empty();
    if (!result.ok) {
        result.waivers.clear();
    }
    return result;
}

drc::WaiverLoadResult load_waivers_file(const std::string& path, const std::string_view today) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        drc::WaiverLoadResult result;
        result.errors.push_back("cannot open waiver file '" + path + "'");
        return result;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return load_waivers(buffer.str(), today);
}

Report run_drc(const db::Design& design, const PackageMap& package, const TapConfig& tap,
               const std::vector<drc::Waiver>& waivers) {
    Report report;
    auto add = [&](const std::string& rule, const std::string& subject, const std::string& message,
                   const bool warning = false) {
        const drc::RuleInfo* info = find_rule(rule);
        drc::Finding finding;
        finding.rule = rule;
        finding.severity = warning ? drc::Severity::Warning
                                   : (info != nullptr ? info->severity : drc::Severity::Error);
        finding.subject = subject;
        finding.message = message;
        finding.auto_fix = info != nullptr ? std::string(info->auto_fix) : std::string("None");
        report.findings.push_back(std::move(finding));
    };

    // BSC001: TAP pins must exist with the right direction and must not carry a
    // boundary cell. The TAP package pin names must be distinct.
    const db::Module* top = db::find_module(design, design.top);
    if (top == nullptr) {
        add("BSC002", "design", "top module '" + design.top + "' is not defined");
    } else {
        for (const std::string_view name : {kTapTck, kTapTms, kTapTdi}) {
            if (std::find(top->inputs.begin(), top->inputs.end(), name) == top->inputs.end()) {
                add("BSC001", std::string(name),
                    "top module has no TAP input '" + std::string(name) + "'");
            }
        }
        if (std::find(top->outputs.begin(), top->outputs.end(), kTapTdo) == top->outputs.end()) {
            add("BSC001", "tdo", "top module has no TAP output 'tdo'");
        }
        if (std::find(top->outputs.begin(), top->outputs.end(), kTapTrstN) != top->outputs.end()) {
            add("BSC001", "trst_n", "TAP pin 'trst_n' must be an input when present");
        }
    }
    std::set<std::string> tap_pins = {package.tap.tck, package.tap.tms, package.tap.tdi,
                                      package.tap.tdo};
    const bool has_trst_n = top != nullptr && std::find(top->inputs.begin(), top->inputs.end(),
                                                        kTapTrstN) != top->inputs.end();
    if (has_trst_n) {
        tap_pins.insert(package.tap.trst_n);
    }
    if (tap_pins.size() != (has_trst_n ? 5u : 4u)) {
        add("BSC001", "package", "TAP package pins must be distinct");
    }
    for (const PackagePin& pin : package.pins) {
        if (pin.port == kTapTck || pin.port == kTapTms || pin.port == kTapTdi ||
            pin.port == kTapTdo || pin.port == kTapTrstN) {
            add("BSC001", pin.port, "TAP port '" + pin.port + "' cannot own a boundary cell");
        }
        if (tap_pins.count(pin.pin) != 0) {
            add("BSC001", pin.pin, "package pin '" + pin.pin + "' is used by the TAP and a cell");
        }
    }

    // BSC002 and BSC003: run the BSR builder and classify each refusal.
    const BsrResult bsr = insert_bsr(design, package);
    if (!bsr.ok) {
        for (const std::string& error : bsr.errors) {
            if (error.find("TAP") != std::string::npos) {
                continue;  // already reported by BSC001
            }
            add(classify_error(error), subject_from(error), error);
        }
    }

    // BSC003: duplicate pins and ports, and a valid contiguous subsequent BSR.
    std::set<std::string> pins;
    std::set<std::string> ports;
    for (const PackagePin& pin : package.pins) {
        if (!pins.insert(pin.pin).second) {
            add("BSC003", pin.pin, "duplicate package pin '" + pin.pin + "'");
        }
        if (!ports.insert(pin.port).second) {
            add("BSC003", pin.port, "duplicate port '" + pin.port + "'");
        }
    }
    if (package.pins.empty()) {
        add("BSC003", "package", "package map has no pins");
    }
    if (bsr.ok) {
        for (std::size_t index = 0; index < bsr.bsr.cells.size(); ++index) {
            const BoundaryCell& cell = bsr.bsr.cells[index];
            if (cell.index != index) {
                add("BSC003", cell.port, "boundary cell index is not contiguous");
            }
            if (cell.control_index >= static_cast<std::int32_t>(bsr.bsr.cells.size())) {
                add("BSC003", cell.port, "boundary cell control index is out of range");
            }
        }
        if (bsr.bsr.cells.empty()) {
            add("BSC003", "package", "boundary scan register is empty");
        }
    }

    // BSC004: instruction coverage.
    if (const std::string error = tap.error(); !error.empty()) {
        add("BSC004", "tap", error);
    } else {
        for (const Instruction instruction :
             {Instruction::Extest, Instruction::SamplePreload, Instruction::Bypass}) {
            if (!tap_opcode(tap, instruction).has_value()) {
                add("BSC004", std::string(instruction_name(instruction)),
                    "required instruction '" + std::string(instruction_name(instruction)) +
                        "' is not defined");
            }
        }
        if (!tap.has_idcode) {
            add("BSC004", "IDCODE", "IDCODE instruction is not defined", true);
        }
        std::set<std::uint32_t> opcodes;
        for (const Instruction instruction :
             {Instruction::Extest, Instruction::SamplePreload, Instruction::Idcode,
              Instruction::Bypass, Instruction::Intest, Instruction::Clamp, Instruction::Highz}) {
            const std::optional<std::uint32_t> code = tap_opcode(tap, instruction);
            if (!code.has_value()) {
                continue;
            }
            if (!opcodes.insert(*code).second) {
                add("BSC004", std::string(instruction_name(instruction)),
                    "instruction opcode collides with another instruction");
            }
        }
    }

    // Apply waivers in rule/subject order over deterministic findings.
    std::sort(report.findings.begin(), report.findings.end(),
              [](const drc::Finding& left, const drc::Finding& right) {
                  if (left.rule != right.rule) {
                      return left.rule < right.rule;
                  }
                  if (left.subject != right.subject) {
                      return left.subject < right.subject;
                  }
                  return left.message < right.message;
              });
    for (drc::Finding& finding : report.findings) {
        for (const drc::Waiver& waiver : waivers) {
            if (waiver.rule != finding.rule) {
                continue;
            }
            if (!waiver.subject.empty() && waiver.subject != "*" &&
                waiver.subject != finding.subject) {
                continue;
            }
            finding.waived = true;
            finding.waiver_owner = waiver.owner;
            finding.waiver_reason = waiver.reason;
            finding.waiver_expiry = waiver.expiry;
            report.waived.push_back(finding);
            break;
        }
        if (finding.waived) {
            continue;
        }
        if (finding.severity == drc::Severity::Error) {
            ++report.errors;
        } else {
            ++report.warnings;
        }
    }
    report.clean = report.errors == 0;
    return report;
}

std::string report_json(const Report& report) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax-bscan-drc-1\"";
    out << ",\"clean\":" << (report.clean ? "true" : "false");
    out << ",\"errors\":" << report.errors;
    out << ",\"warnings\":" << report.warnings;
    auto write_finding = [&out](const drc::Finding& finding) {
        out << "{\"rule\":" << json_escape(finding.rule);
        out << ",\"severity\":" << json_escape(drc::severity_name(finding.severity));
        out << ",\"subject\":" << json_escape(finding.subject);
        out << ",\"message\":" << json_escape(finding.message);
        out << ",\"auto_fix\":" << json_escape(finding.auto_fix);
        out << ",\"waived\":" << (finding.waived ? "true" : "false");
        out << ",\"waiver\":{\"owner\":" << json_escape(finding.waiver_owner)
            << ",\"reason\":" << json_escape(finding.waiver_reason)
            << ",\"expiry\":" << json_escape(finding.waiver_expiry) << "}}";
    };
    out << ",\"findings\":[";
    for (std::size_t index = 0; index < report.findings.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        write_finding(report.findings[index]);
    }
    out << "],\"waived\":[";
    for (std::size_t index = 0; index < report.waived.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        write_finding(report.waived[index]);
    }
    out << "]}";
    return out.str();
}

std::string report_table(const Report& report) {
    std::ostringstream out;
    for (const drc::Finding& finding : report.findings) {
        out << finding.rule << ' ' << drc::severity_name(finding.severity) << ' ' << finding.subject
            << ": " << finding.message;
        if (finding.waived) {
            out << " [waived by " << finding.waiver_owner << " until " << finding.waiver_expiry
                << ']';
        }
        out << '\n';
    }
    out << "boundary-scan DRC: " << (report.clean ? "clean" : "not clean") << " (" << report.errors
        << " errors, " << report.warnings << " warnings, " << report.waived.size() << " waived)\n";
    return out.str();
}

}  // namespace gmax::bscan
