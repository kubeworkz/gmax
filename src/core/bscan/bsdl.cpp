#include "core/bscan/bsdl.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gmax::bscan {
namespace {

std::string trim(const std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

std::string upper(const std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    return out;
}

bool valid_identifier(const std::string_view text) {
    if (text.empty()) {
        return false;
    }
    const auto first = static_cast<unsigned char>(text.front());
    if (std::isalpha(first) == 0 && text.front() != '_') {
        return false;
    }
    for (const char c : text) {
        const auto value = static_cast<unsigned char>(c);
        if (std::isalnum(value) == 0 && c != '_') {
            return false;
        }
    }
    return true;
}

bool parse_u32(const std::string_view text, std::uint32_t& out) {
    if (text.empty()) {
        return false;
    }
    std::uint32_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return false;
    }
    out = value;
    return true;
}

bool parse_i32(const std::string_view text, std::int32_t& out) {
    std::uint32_t value = 0;
    if (!parse_u32(text, value) || value > 0x7FFFFFFFu) {
        return false;
    }
    out = static_cast<std::int32_t>(value);
    return true;
}

bool word_boundary(const std::string_view text, const std::size_t begin, const std::size_t length) {
    const auto is_word_char = [](const char c) {
        const auto value = static_cast<unsigned char>(c);
        return std::isalnum(value) != 0 || c == '_';
    };
    if (begin > 0 && is_word_char(text[begin - 1])) {
        return false;
    }
    const std::size_t end = begin + length;
    return end >= text.size() || !is_word_char(text[end]);
}

std::size_t find_word(const std::string_view upper_text, const std::string_view word,
                      const std::size_t from = 0) {
    for (std::size_t pos = from; pos + word.size() <= upper_text.size(); ++pos) {
        if (upper_text.compare(pos, word.size(), word) == 0 &&
            word_boundary(upper_text, pos, word.size())) {
            return pos;
        }
    }
    return std::string::npos;
}

std::size_t skip_space(const std::string_view text, std::size_t pos) {
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])) != 0) {
        ++pos;
    }
    return pos;
}

std::string read_token(const std::string_view text, std::size_t& pos) {
    pos = skip_space(text, pos);
    const std::size_t begin = pos;
    while (pos < text.size()) {
        const char c = text[pos];
        const auto value = static_cast<unsigned char>(c);
        if (std::isalnum(value) == 0 && c != '_' && c != '-') {
            break;
        }
        ++pos;
    }
    return std::string(text.substr(begin, pos - begin));
}

std::string strip_comments(const std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool quote = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"') {
            quote = !quote;
            out.push_back(c);
            continue;
        }
        if (!quote && c == '-' && i + 1 < text.size() && text[i + 1] == '-') {
            while (i < text.size() && text[i] != '\n') {
                ++i;
            }
            if (i < text.size()) {
                out.push_back('\n');
            }
            continue;
        }
        out.push_back(c);
    }
    return out;
}

// Returns the concatenation of quoted string segments in `value`, or the
// trimmed raw value when there is no quoted segment.
std::string string_value(const std::string_view value, bool& quoted) {
    std::string out;
    quoted = false;
    bool in_quote = false;
    for (const char c : value) {
        if (c == '"') {
            in_quote = !in_quote;
            if (in_quote) {
                quoted = true;
            }
            continue;
        }
        if (in_quote) {
            out.push_back(c);
        }
    }
    if (!quoted) {
        out = trim(value);
    }
    return out;
}

std::vector<std::string> split_top_level(const std::string_view text, const char separator) {
    std::vector<std::string> out;
    std::size_t depth = 0;
    bool quote = false;
    std::size_t begin = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"') {
            quote = !quote;
        } else if (!quote && c == '(') {
            ++depth;
        } else if (!quote && c == ')') {
            if (depth > 0) {
                --depth;
            }
        } else if (!quote && depth == 0 && c == separator) {
            out.push_back(trim(text.substr(begin, i - begin)));
            begin = i + 1;
        }
    }
    out.push_back(trim(text.substr(begin)));
    return out;
}

std::string semicolon_value(const std::string_view text, std::size_t pos) {
    bool quote = false;
    const std::size_t begin = pos;
    while (pos < text.size()) {
        const char c = text[pos];
        if (c == '"') {
            quote = !quote;
        } else if (!quote && c == ';') {
            break;
        }
        ++pos;
    }
    return std::string(text.substr(begin, pos - begin));
}

bool is_bits(const std::string_view bits) {
    if (bits.empty()) {
        return false;
    }
    return std::all_of(bits.begin(), bits.end(), [](const char c) { return c == '0' || c == '1'; });
}

std::string function_for(const BoundaryCell& cell) {
    if (cell.direction == PinDirection::Input) {
        return "INPUT";
    }
    if (cell.direction == PinDirection::Output) {
        return cell.control_index >= 0 ? "OUTPUT3" : "OUTPUT2";
    }
    return "BIDIR_IN";
}

bool function_valid_for_type(const std::string_view function, const std::string_view type) {
    if (type == "BC_1" || type == "BC_2") {
        return function == "INPUT" || function == "OUTPUT2" || function == "OUTPUT3" ||
               function == "CONTROL" || function == "INTERNAL";
    }
    if (type == "BC_3") {
        return function == "INPUT" || function == "INTERNAL";
    }
    if (type == "BC_4") {
        return function == "INPUT" || function == "CLOCK" || function == "OBSERVE_ONLY";
    }
    if (type == "BC_5") {
        return function == "INPUT" || function == "CONTROL";
    }
    if (type == "BC_6" || type == "BC_7") {
        return function == "BIDIR" || function == "BIDIR_IN" || function == "BIDIR_OUT";
    }
    return false;
}

std::string json_quote(const std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

}  // namespace

BsdlResult write_bsdl(const db::Design& design, const BoundaryScan& bsr,
                      const BsdlOptions& options) {
    BsdlResult result;
    const std::string config_error = options.tap.error();
    if (!config_error.empty()) {
        result.errors.push_back(config_error);
        return result;
    }
    const db::Module* top = db::find_module(design, design.top);
    if (top == nullptr) {
        result.errors.push_back("top module '" + design.top + "' is not defined");
        return result;
    }
    const std::string entity = options.entity.empty() ? design.top : options.entity;
    const std::string package = options.package.empty() ? bsr.package : options.package;
    if (!valid_identifier(entity)) {
        result.errors.push_back("entity '" + entity + "' is not an identifier");
    }
    if (package.empty()) {
        result.errors.push_back("package name is empty");
    }
    if (bsr.cells.empty()) {
        result.errors.push_back("boundary scan register is empty");
    }
    for (const BoundaryCell& cell : bsr.cells) {
        if (cell.control_index >= static_cast<std::int32_t>(bsr.cells.size())) {
            result.errors.push_back("cell '" + cell.port + "' has an out-of-range control cell");
        }
    }
    if (!result.errors.empty()) {
        return result;
    }

    struct PortDecl {
        std::string name;
        std::string direction;
    };
    std::vector<PortDecl> ports;
    std::set<std::string> seen;
    auto add_port = [&](const std::string& name, const std::string& direction) {
        if (seen.insert(name).second) {
            ports.push_back({name, direction});
        }
    };
    add_port("tck", "in");
    add_port("tms", "in");
    add_port("tdi", "in");
    add_port("tdo", "out");
    const bool has_trst_n =
        std::find(top->inputs.begin(), top->inputs.end(), kTapTrstN) != top->inputs.end();
    if (has_trst_n) {
        add_port("trst_n", "in");
    }
    const auto is_tap = [](const std::string& name) {
        return name == kTapTck || name == kTapTms || name == kTapTdi || name == kTapTdo ||
               name == kTapTrstN;
    };
    for (const std::string& name : top->inputs) {
        if (!is_tap(name)) {
            add_port(name, "in");
        }
    }
    for (const std::string& name : top->outputs) {
        if (!is_tap(name)) {
            bool bidir = false;
            for (const BoundaryCell& cell : bsr.cells) {
                if (cell.port == name && cell.direction == PinDirection::Bidir) {
                    bidir = true;
                }
            }
            add_port(name, bidir ? "inout" : "out");
        }
    }

    std::string package_constant;
    for (const char c : package) {
        package_constant.push_back(std::isalnum(static_cast<unsigned char>(c)) != 0 ? c : '_');
    }
    if (package_constant.empty() ||
        std::isdigit(static_cast<unsigned char>(package_constant[0])) != 0) {
        package_constant = "pkg_" + package_constant;
    }

    std::vector<std::string> pin_entries;
    pin_entries.push_back("tck : " + options.pins.tck);
    pin_entries.push_back("tms : " + options.pins.tms);
    pin_entries.push_back("tdi : " + options.pins.tdi);
    pin_entries.push_back("tdo : " + options.pins.tdo);
    if (has_trst_n) {
        pin_entries.push_back("trst_n : " + options.pins.trst_n);
    }
    for (const BoundaryCell& cell : bsr.cells) {
        pin_entries.push_back(cell.port + " : " + cell.pin);
    }

    std::vector<std::string> opcode_entries;
    for (const Instruction instruction :
         {Instruction::Extest, Instruction::SamplePreload, Instruction::Idcode, Instruction::Bypass,
          Instruction::Intest, Instruction::Clamp, Instruction::Highz}) {
        const std::optional<std::uint32_t> code = tap_opcode(options.tap, instruction);
        if (!code.has_value()) {
            continue;
        }
        opcode_entries.push_back(std::string(instruction_bsdl_name(instruction)) + " (" +
                                 tap_opcode_bits(*code, options.tap.ir_length) + ")");
    }

    std::vector<std::string> register_entries;
    for (const BoundaryCell& cell : bsr.cells) {
        const std::string function = function_for(cell);
        std::string entry = std::to_string(cell.index) + " (" +
                            std::string(cell_type_name(cell.cell)) + ", " + cell.port + ", " +
                            function + ", X";
        if (function == "OUTPUT3" || function == "BIDIR_IN") {
            entry += ", " + std::to_string(cell.control_index) + ", 0, Z";
        }
        entry += ")";
        register_entries.push_back(entry);
    }

    std::string idcode_bits(32, '0');
    for (int bit = 0; bit < 32; ++bit) {
        if (((options.tap.idcode >> bit) & 1u) != 0) {
            idcode_bits[static_cast<std::size_t>(31 - bit)] = '1';
        }
    }

    std::ostringstream out;
    out << "-- Generated by gmax; deterministic IEEE 1149.1 BSDL subset.\n";
    out << "entity " << entity << " is\n";
    out << "  generic (PHYSICAL_PIN_MAP : string := " << json_quote(package) << ");\n";
    out << "  port (\n";
    for (std::size_t index = 0; index < ports.size(); ++index) {
        out << "    " << ports[index].name << " : " << ports[index].direction << " bit";
        out << (index + 1 == ports.size() ? "\n" : ";\n");
    }
    out << "  );\n";
    out << "end " << entity << ";\n\n";

    out << "architecture " << entity << "_arch of " << entity << " is\n\n";
    out << "  attribute COMPONENT_CONFORMANCE of " << entity
        << " : entity is \"STD_1149_1_2001\";\n";
    out << "  attribute PIN_MAP of " << entity << " : entity is PHYSICAL_PIN_MAP;\n";
    out << "  constant " << package_constant << "_PIN_MAP : PIN_MAP_STRING :=\n";
    for (std::size_t index = 0; index < pin_entries.size(); ++index) {
        out << "    \"" << pin_entries[index];
        if (index + 1 != pin_entries.size()) {
            out << ", \" &\n";
        } else {
            out << "\";\n";
        }
    }
    out << "  attribute TAP_SCAN_IN of tdi : signal is true;\n";
    out << "  attribute TAP_SCAN_OUT of tdo : signal is true;\n";
    out << "  attribute TAP_SCAN_MODE of tms : signal is true;\n";
    out << "  attribute TAP_SCAN_CLOCK of tck : signal is (10.0e6, BOTH);\n";
    if (has_trst_n) {
        out << "  attribute TAP_SCAN_RESET of trst_n : signal is true;\n";
    }
    out << "  attribute INSTRUCTION_LENGTH of " << entity << " : entity is "
        << options.tap.ir_length << ";\n";
    out << "  attribute INSTRUCTION_OPCODE of " << entity << " : entity is \"";
    for (std::size_t index = 0; index < opcode_entries.size(); ++index) {
        if (index != 0) {
            out << ", ";
        }
        out << opcode_entries[index];
    }
    out << "\";\n";
    out << "  attribute INSTRUCTION_CAPTURE of " << entity << " : entity is \""
        << tap_capture_value(options.tap) << "\";\n";
    out << "  attribute IDCODE_REGISTER of " << entity << " : entity is \"" << idcode_bits
        << "\";\n";
    out << "  attribute BOUNDARY_LENGTH of " << entity << " : entity is " << bsr.cells.size()
        << ";\n";
    out << "  attribute BOUNDARY_REGISTER of " << entity << " : entity is\n";
    for (std::size_t index = 0; index < register_entries.size(); ++index) {
        out << "    \"" << register_entries[index];
        if (index + 1 != register_entries.size()) {
            out << ", \" &\n";
        } else {
            out << "\";\n";
        }
    }
    out << "end " << entity << "_arch;\n";

    result.text = out.str();
    const BsdlValidation validation = validate_bsdl(result.text);
    if (!validation.ok) {
        for (const BsdlIssue& issue : validation.issues) {
            if (issue.error) {
                result.errors.push_back("BSDl validation: " + issue.message);
            }
        }
        result.text.clear();
        return result;
    }
    const BsdlParseResult parsed = parse_bsdl(result.text);
    if (!parsed.ok) {
        for (const std::string& error : parsed.errors) {
            result.errors.push_back("BSDl round-trip parse: " + error);
        }
        result.text.clear();
        return result;
    }
    std::string mismatch;
    if (!bsdl_matches(parsed.device, design, bsr, options, mismatch)) {
        result.errors.push_back("BSDl round-trip mismatch: " + mismatch);
        result.text.clear();
        return result;
    }
    result.ok = true;
    return result;
}

BsdlParseResult parse_bsdl(const std::string_view text) {
    BsdlParseResult result;
    const std::string clean = strip_comments(text);
    const std::string up = upper(clean);

    // Entity and architecture names.
    const std::size_t entity_pos = find_word(up, "ENTITY");
    if (entity_pos == std::string::npos) {
        result.errors.push_back("missing entity declaration");
        return result;
    }
    std::size_t pos = entity_pos + 6;
    std::string entity = read_token(clean, pos);
    if (!valid_identifier(entity)) {
        result.errors.push_back("invalid entity name");
        return result;
    }
    result.device.entity = entity;
    const std::size_t arch_pos = find_word(up, "ARCHITECTURE", pos);
    if (arch_pos == std::string::npos) {
        result.errors.push_back("missing architecture declaration");
        return result;
    }
    pos = arch_pos + 12;
    result.device.architecture = read_token(clean, pos);
    pos = skip_space(clean, pos);
    if (up.compare(pos, 2, "OF") != 0) {
        result.errors.push_back("architecture has no 'of' clause");
        return result;
    }
    pos += 2;
    const std::string arch_entity = read_token(clean, pos);
    if (arch_entity != entity) {
        result.errors.push_back("architecture entity '" + arch_entity + "' does not match '" +
                                entity + "'");
    }

    // Port declaration list.
    for (std::size_t p = find_word(up, "PORT", entity_pos); p != std::string::npos;
         p = find_word(up, "PORT", p + 4)) {
        std::size_t cursor = skip_space(clean, p + 4);
        if (cursor >= clean.size() || clean[cursor] != '(') {
            continue;
        }
        ++cursor;
        const std::size_t close = clean.find(')', cursor);
        if (close == std::string::npos) {
            result.errors.push_back("unterminated port list");
            return result;
        }
        for (const std::string& chunk :
             split_top_level(clean.substr(cursor, close - cursor), ';')) {
            const std::size_t colon = chunk.find(':');
            if (colon == std::string::npos) {
                continue;
            }
            const std::string direction = upper(trim(chunk.substr(colon + 1))).substr(0, 5);
            std::string dir = direction.rfind("INOUT", 0) == 0
                                  ? "inout"
                                  : (direction.rfind("IN", 0) == 0
                                         ? "in"
                                         : (direction.rfind("OUT", 0) == 0 ? "out" : "in"));
            for (const std::string& name : split_top_level(chunk.substr(0, colon), ',')) {
                if (!name.empty()) {
                    result.device.ports.emplace_back(name, dir);
                }
            }
        }
        break;
    }

    // Attribute map.
    std::map<std::string, std::string> attributes;
    std::size_t search = 0;
    while (true) {
        const std::size_t attr = find_word(up, "ATTRIBUTE", search);
        if (attr == std::string::npos) {
            break;
        }
        std::size_t cursor = attr + 9;
        const std::string name = upper(read_token(clean, cursor));
        cursor = skip_space(clean, cursor);
        if (name.empty() || upper(read_token(clean, cursor)) != "OF") {
            result.errors.push_back("malformed attribute header near '" + name + "'");
            search = attr + 9;
            continue;
        }
        const std::string target = read_token(clean, cursor);
        (void)target;
        cursor = skip_space(clean, cursor);
        if (cursor < clean.size() && clean[cursor] == ':') {
            ++cursor;
        }
        const std::string kind = upper(read_token(clean, cursor));
        if ((kind != "ENTITY" && kind != "SIGNAL") || upper(read_token(clean, cursor)) != "IS") {
            result.errors.push_back("malformed attribute '" + name + "'");
            search = attr + 9;
            continue;
        }
        const std::size_t value_begin = cursor;
        const std::string raw = semicolon_value(clean, value_begin);
        bool quoted = false;
        const std::string value = string_value(raw, quoted);
        attributes[name] = value;
        search = value_begin + raw.size() + 1;
    }

    // PIN_MAP_STRING constant.
    const std::size_t pin_map_pos = up.find("PIN_MAP_STRING");
    if (pin_map_pos == std::string::npos) {
        result.errors.push_back("missing PIN_MAP_STRING constant");
    } else {
        const std::size_t assign = clean.find(":=", pin_map_pos);
        if (assign == std::string::npos) {
            result.errors.push_back("PIN_MAP_STRING has no ':=' value");
        } else {
            const std::string raw = semicolon_value(clean, assign + 2);
            bool quoted = false;
            const std::string value = string_value(raw, quoted);
            for (const std::string& entry : split_top_level(value, ',')) {
                const std::size_t colon = entry.find(':');
                if (colon == std::string::npos) {
                    result.errors.push_back("malformed PIN_MAP entry '" + entry + "'");
                    continue;
                }
                const std::string port = trim(entry.substr(0, colon));
                const std::string pin = trim(entry.substr(colon + 1));
                if (port.empty() || pin.empty()) {
                    result.errors.push_back("malformed PIN_MAP entry '" + entry + "'");
                    continue;
                }
                result.device.pin_map.emplace_back(port, pin);
            }
        }
    }

    const auto attr = [&attributes](const std::string_view key) -> const std::string* {
        const auto it = attributes.find(std::string(key));
        return it == attributes.end() ? nullptr : &it->second;
    };

    if (const std::string* length = attr("INSTRUCTION_LENGTH"); length != nullptr) {
        if (!parse_u32(trim(*length), result.device.instruction_length)) {
            result.errors.push_back("INSTRUCTION_LENGTH is not an integer");
        }
    } else {
        result.errors.push_back("missing INSTRUCTION_LENGTH attribute");
    }
    if (const std::string* capture = attr("INSTRUCTION_CAPTURE"); capture != nullptr) {
        result.device.instruction_capture = trim(*capture);
    } else {
        result.errors.push_back("missing INSTRUCTION_CAPTURE attribute");
    }
    if (const std::string* opcode = attr("INSTRUCTION_OPCODE"); opcode != nullptr) {
        for (const std::string& entry : split_top_level(*opcode, ',')) {
            const std::size_t open = entry.find('(');
            const std::size_t close = entry.find(')', open == std::string::npos ? 0 : open);
            if (open == std::string::npos || close == std::string::npos) {
                result.errors.push_back("malformed INSTRUCTION_OPCODE entry '" + entry + "'");
                continue;
            }
            const std::string name = upper(trim(entry.substr(0, open)));
            std::string bits;
            for (const char c : entry.substr(open + 1, close - open - 1)) {
                if (!std::isspace(static_cast<unsigned char>(c))) {
                    bits.push_back(c);
                }
            }
            result.device.opcodes.emplace_back(name, bits);
        }
    } else {
        result.errors.push_back("missing INSTRUCTION_OPCODE attribute");
    }
    if (const std::string* idcode = attr("IDCODE_REGISTER"); idcode != nullptr) {
        std::string bits;
        for (const char c : *idcode) {
            if (!std::isspace(static_cast<unsigned char>(c))) {
                bits.push_back(c);
            }
        }
        if (!is_bits(bits) || bits.size() != 32) {
            result.errors.push_back("IDCODE_REGISTER is not a 32-bit binary value");
        } else {
            std::uint32_t value = 0;
            for (const char c : bits) {
                value = (value << 1) | (c == '1' ? 1u : 0u);
            }
            result.device.idcode = value;
            result.device.has_idcode_register = true;
        }
    }
    if (const std::string* boundary = attr("BOUNDARY_LENGTH"); boundary != nullptr) {
        if (!parse_u32(trim(*boundary), result.device.boundary_length)) {
            result.errors.push_back("BOUNDARY_LENGTH is not an integer");
        }
    } else {
        result.errors.push_back("missing BOUNDARY_LENGTH attribute");
    }
    if (const std::string* reg = attr("BOUNDARY_REGISTER"); reg != nullptr) {
        for (const std::string& entry : split_top_level(*reg, ',')) {
            const std::size_t open = entry.find('(');
            const std::size_t close = entry.rfind(')');
            if (open == std::string::npos || close == std::string::npos || close <= open) {
                result.errors.push_back("malformed BOUNDARY_REGISTER entry '" + entry + "'");
                continue;
            }
            BsdlCell cell;
            if (!parse_u32(trim(entry.substr(0, open)), cell.index)) {
                result.errors.push_back("BOUNDARY_REGISTER entry has a bad cell number '" +
                                        trim(entry.substr(0, open)) + "'");
                continue;
            }
            const std::vector<std::string> tokens =
                split_top_level(entry.substr(open + 1, close - open - 1), ',');
            if (tokens.size() < 4) {
                result.errors.push_back("BOUNDARY_REGISTER cell " + std::to_string(cell.index) +
                                        " has fewer than four fields");
                continue;
            }
            cell.type = upper(tokens[0]);
            cell.port = tokens[1];
            cell.function = upper(tokens[2]);
            cell.safe = upper(tokens[3]);
            if (tokens.size() >= 6) {
                if (!parse_i32(tokens[4], cell.control) || !parse_i32(tokens[5], cell.disval)) {
                    result.errors.push_back("BOUNDARY_REGISTER cell " + std::to_string(cell.index) +
                                            " has a bad control field");
                    continue;
                }
            }
            if (tokens.size() >= 7) {
                cell.rslt = upper(tokens[6]);
            }
            result.device.cells.push_back(std::move(cell));
        }
    } else {
        result.errors.push_back("missing BOUNDARY_REGISTER attribute");
    }

    result.ok = result.errors.empty();
    return result;
}

std::size_t BsdlValidation::error_count() const {
    return static_cast<std::size_t>(std::count_if(
        issues.begin(), issues.end(), [](const BsdlIssue& issue) { return issue.error; }));
}

std::size_t BsdlValidation::warning_count() const { return issues.size() - error_count(); }

BsdlValidation validate_bsdl(const std::string_view text) {
    BsdlValidation validation;
    const BsdlParseResult parsed = parse_bsdl(text);
    if (!parsed.ok) {
        for (const std::string& error : parsed.errors) {
            validation.issues.push_back({true, error});
        }
        validation.ok = false;
        return validation;
    }
    const BsdlDevice& device = parsed.device;
    auto error = [&validation](const std::string& message) {
        validation.issues.push_back({true, message});
    };
    auto warning = [&validation](const std::string& message) {
        validation.issues.push_back({false, message});
    };

    if (device.instruction_length < 4 || device.instruction_length > 31) {
        error("instruction length " + std::to_string(device.instruction_length) +
              " is outside 4..31");
    }
    const std::string all_zeros(device.instruction_length, '0');
    const std::string all_ones(device.instruction_length, '1');
    std::map<std::string, std::string> opcodes;
    std::set<std::string> opcode_bits;
    for (const auto& [name, bits] : device.opcodes) {
        if (opcodes.count(name) != 0) {
            error("duplicate instruction opcode '" + name + "'");
        }
        if (bits.size() != device.instruction_length || !is_bits(bits)) {
            error("instruction '" + name + "' has an opcode that is not " +
                  std::to_string(device.instruction_length) + " bits");
            continue;
        }
        if (!opcode_bits.insert(bits).second) {
            error("instruction opcode " + bits + " is used more than once");
        }
        opcodes[name] = bits;
    }
    auto require = [&error, &opcodes](const std::string& name) {
        if (opcodes.count(name) == 0) {
            error("missing required instruction '" + name + "'");
        }
    };
    require("EXTEST");
    if (opcodes.count("SAMPLE") == 0 && opcodes.count("SAMPLE/PRELOAD") == 0) {
        error("missing required instruction 'SAMPLE'");
    }
    require("BYPASS");
    if (opcodes.count("EXTEST") != 0 && opcodes["EXTEST"] != all_zeros) {
        error("EXTEST opcode must be all zeros");
    }
    if (opcodes.count("BYPASS") != 0 && opcodes["BYPASS"] != all_ones) {
        error("BYPASS opcode must be all ones");
    }
    for (const char* optional : {"INTEST", "CLAMP", "HIGHZ"}) {
        if (opcodes.count(optional) != 0 && opcodes[optional] == all_ones) {
            error(std::string("optional instruction '") + optional + "' uses the BYPASS opcode");
        }
    }
    if (opcodes.count("IDCODE") == 0) {
        warning("device declares no IDCODE instruction");
    } else if (!device.has_idcode_register) {
        error("IDCODE instruction present without IDCODE_REGISTER");
    }
    if (device.has_idcode_register && device.idcode == 0) {
        error("IDCODE_REGISTER is all zeros");
    }
    if (device.instruction_capture.size() != device.instruction_length ||
        !is_bits(device.instruction_capture) ||
        (device.instruction_capture.size() >= 2 &&
         device.instruction_capture.substr(device.instruction_capture.size() - 2) != "01")) {
        error("INSTRUCTION_CAPTURE must be the instruction length with two LSBs 01");
    }

    if (device.boundary_length != device.cells.size()) {
        error("BOUNDARY_LENGTH " + std::to_string(device.boundary_length) + " does not match " +
              std::to_string(device.cells.size()) + " BOUNDARY_REGISTER entries");
    }
    std::set<std::uint32_t> indices;
    std::set<std::string> port_seen;
    std::set<std::uint32_t> control_targets;
    for (const BsdlCell& cell : device.cells) {
        if (!indices.insert(cell.index).second) {
            error("duplicate boundary cell index " + std::to_string(cell.index));
        }
        if (cell.index >= device.boundary_length) {
            error("boundary cell index " + std::to_string(cell.index) + " is out of range");
        }
        CellType dummy = CellType::BC_1;
        if (!parse_cell_type(cell.type, dummy)) {
            error("boundary cell " + std::to_string(cell.index) + " has unknown type '" +
                  cell.type + "'");
        }
        if (cell.safe != "0" && cell.safe != "1" && cell.safe != "X") {
            error("boundary cell " + std::to_string(cell.index) + " has an invalid safe value '" +
                  cell.safe + "'");
        }
        CellType type = CellType::BC_1;
        const bool known_type = parse_cell_type(cell.type, type);
        if (known_type && !function_valid_for_type(cell.function, cell.type)) {
            error("boundary cell " + std::to_string(cell.index) + " function '" + cell.function +
                  "' is not valid for " + cell.type);
        }
        if (cell.port != "*" && cell.port.empty()) {
            error("boundary cell " + std::to_string(cell.index) + " has no port");
        }
        if (cell.port != "*") {
            port_seen.insert(cell.port);
        }
        const bool drives = cell.function == "OUTPUT3" || cell.function == "BIDIR_IN" ||
                            cell.function == "BIDIR_OUT" || cell.function == "BIDIR";
        if (drives) {
            if (cell.control < 0) {
                error("boundary cell " + std::to_string(cell.index) +
                      " drives a pin but names no control cell");
            } else {
                control_targets.insert(static_cast<std::uint32_t>(cell.control));
            }
            if (cell.disval != 0 && cell.disval != 1) {
                error("boundary cell " + std::to_string(cell.index) + " has a bad disable value");
            }
            if (cell.rslt != "Z") {
                error("boundary cell " + std::to_string(cell.index) + " must name Z as its result");
            }
        }
    }
    for (const BsdlCell& cell : device.cells) {
        if (cell.control >= 0) {
            const auto target = std::find_if(
                device.cells.begin(), device.cells.end(), [&](const BsdlCell& candidate) {
                    return candidate.index == static_cast<std::uint32_t>(cell.control);
                });
            if (target == device.cells.end()) {
                error("boundary cell " + std::to_string(cell.index) +
                      " controls from a missing cell " + std::to_string(cell.control));
                continue;
            }
            if (static_cast<std::uint32_t>(cell.control) == cell.index) {
                error("boundary cell " + std::to_string(cell.index) + " is its own control");
            }
            CellType target_type = CellType::BC_1;
            if (parse_cell_type(target->type, target_type) && !cell_can_control(target_type)) {
                error("boundary cell " + std::to_string(cell.index) + " uses " + target->type +
                      " as a control cell, which cannot control");
            }
        }
    }
    std::set<std::string> port_names;
    for (const auto& [name, direction] : device.ports) {
        (void)direction;
        if (!port_names.insert(name).second) {
            error("duplicate port '" + name + "'");
        }
    }
    for (const char* tap_port : {"tck", "tms", "tdi", "tdo"}) {
        if (port_names.count(tap_port) == 0) {
            error(std::string("missing TAP port '") + tap_port + "'");
        }
    }
    std::set<std::string> mapped;
    std::set<std::string> pin_values;
    for (const auto& [port, pin] : device.pin_map) {
        if (!mapped.insert(port).second) {
            error("port '" + port + "' appears twice in the pin map");
        }
        if (!pin_values.insert(pin).second) {
            error("package pin '" + pin + "' is assigned to more than one port");
        }
        if (port_names.count(port) == 0) {
            error("pin map names undeclared port '" + port + "'");
        }
    }
    for (const std::string& port : port_names) {
        if (mapped.count(port) == 0) {
            error("port '" + port + "' has no package pin");
        }
    }
    for (const std::string& port : port_seen) {
        if (mapped.count(port) == 0) {
            error("boundary cell port '" + port + "' has no package pin");
        }
    }
    validation.ok = validation.error_count() == 0;
    return validation;
}

bool bsdl_matches(const BsdlDevice& device, const db::Design& design, const BoundaryScan& bsr,
                  const BsdlOptions& options, std::string& error) {
    const std::string entity = options.entity.empty() ? design.top : options.entity;
    const std::string package = options.package.empty() ? bsr.package : options.package;
    if (device.entity != entity) {
        error = "entity '" + device.entity + "' does not match '" + entity + "'";
        return false;
    }
    if (device.architecture != entity + "_arch") {
        error = "architecture '" + device.architecture + "' does not match";
        return false;
    }
    if (device.instruction_length != options.tap.ir_length) {
        error = "instruction length does not match";
        return false;
    }
    if (device.has_idcode_register && device.idcode != options.tap.idcode) {
        error = "IDCODE_REGISTER does not match";
        return false;
    }
    if (device.package != package) {
        // Package is only in the generic default; compare the pin map instead.
    }
    if (device.boundary_length != bsr.cells.size() || device.cells.size() != bsr.cells.size()) {
        error = "boundary length does not match the BSR map";
        return false;
    }
    std::map<std::string, std::string> expected_opcodes;
    for (const Instruction instruction :
         {Instruction::Extest, Instruction::SamplePreload, Instruction::Idcode, Instruction::Bypass,
          Instruction::Intest, Instruction::Clamp, Instruction::Highz}) {
        const std::optional<std::uint32_t> code = tap_opcode(options.tap, instruction);
        if (code.has_value()) {
            expected_opcodes[std::string(instruction_bsdl_name(instruction))] =
                tap_opcode_bits(*code, options.tap.ir_length);
        }
    }
    std::map<std::string, std::string> actual_opcodes;
    for (const auto& [name, bits] : device.opcodes) {
        actual_opcodes[name == "SAMPLE/PRELOAD" ? "SAMPLE" : name] = bits;
    }
    if (actual_opcodes != expected_opcodes) {
        error = "instruction opcodes do not match the TAP configuration";
        return false;
    }
    for (const BoundaryCell& cell : bsr.cells) {
        const BsdlCell& actual = device.cells[cell.index];
        if (actual.index != cell.index || actual.type != cell_type_name(cell.cell) ||
            actual.port != cell.port || actual.function != function_for(cell)) {
            error = "boundary cell " + std::to_string(cell.index) + " does not match";
            return false;
        }
        const bool drives = actual.function == "OUTPUT3" || actual.function == "BIDIR_IN";
        if (drives &&
            (actual.control != cell.control_index || actual.disval != 0 || actual.rslt != "Z")) {
            error = "boundary cell " + std::to_string(cell.index) + " control fields do not match";
            return false;
        }
    }
    std::map<std::string, std::string> pins;
    for (const auto& [port, pin] : device.pin_map) {
        pins[port] = pin;
    }
    for (const BoundaryCell& cell : bsr.cells) {
        if (pins[cell.port] != cell.pin) {
            error = "pin map for '" + cell.port + "' does not match";
            return false;
        }
    }
    std::set<std::string> expected_ports;
    for (const auto& [name, direction] : device.ports) {
        (void)direction;
        expected_ports.insert(name);
    }
    for (const char* tap_port : {"tck", "tms", "tdi", "tdo"}) {
        if (expected_ports.count(tap_port) == 0) {
            error = std::string("TAP port '") + tap_port + "' is missing";
            return false;
        }
    }
    return true;
}

}  // namespace gmax::bscan
