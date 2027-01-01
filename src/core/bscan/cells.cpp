#include "core/bscan/cells.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/crc32.h"
#include "core/frontend/json.h"

namespace gmax::bscan {
namespace {

using frontend::JsonValue;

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

bool contains(const std::vector<std::string>& values, const std::string_view needle) {
    return std::any_of(values.begin(), values.end(),
                       [&](const std::string& value) { return value == needle; });
}

std::string json_escape(const std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (const char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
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

bool is_tap_port(const std::string_view port) {
    return port == kTapTck || port == kTapTms || port == kTapTdi || port == kTapTdo ||
           port == kTapTrstN;
}

bool numeric_pin(const std::string& pin, std::uint64_t& value) {
    if (pin.empty()) {
        return false;
    }
    value = 0;
    for (const char c : pin) {
        if (c < '0' || c > '9') {
            return false;
        }
        const auto digit = static_cast<std::uint64_t>(c - '0');
        if (value > (UINT64_MAX - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
    }
    return true;
}

bool pin_less(const PackagePin& left, const PackagePin& right) {
    std::uint64_t left_number = 0;
    std::uint64_t right_number = 0;
    const bool left_numeric = numeric_pin(left.pin, left_number);
    const bool right_numeric = numeric_pin(right.pin, right_number);
    if (left_numeric && right_numeric) {
        if (left_number != right_number) {
            return left_number < right_number;
        }
    } else if (left_numeric != right_numeric) {
        return left_numeric;
    }
    if (left.pin != right.pin) {
        return left.pin < right.pin;
    }
    return left.port < right.port;
}

bool read_string_field(const JsonValue& object, const std::string_view key, bool required,
                       std::string& value, std::vector<std::string>& errors) {
    const JsonValue* field = object.find(key);
    if (field == nullptr) {
        if (required) {
            errors.push_back("missing required field '" + std::string(key) + "'");
            return false;
        }
        return true;
    }
    if (!field->is_string() || field->text.empty()) {
        errors.push_back("field '" + std::string(key) + "' must be a non-empty string");
        return false;
    }
    value = field->text;
    return true;
}

std::string hex32(const std::uint32_t value) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string out(8, '0');
    for (int i = 0; i < 8; ++i) {
        out[static_cast<std::size_t>(7 - i)] = kHex[(value >> (i * 4)) & 0x0Fu];
    }
    return out;
}

std::string canonical_payload_cells(const BoundaryScan& bsr) {
    std::string out = "gmax-bscan-1\n";
    auto field = [&out](const std::string_view text) {
        out += std::to_string(text.size());
        out.push_back(':');
        out.append(text);
        out.push_back(';');
    };
    field(bsr.package);
    out.push_back('\n');
    for (const BoundaryCell& cell : bsr.cells) {
        out += std::to_string(cell.index);
        out.push_back('|');
        field(cell.pin);
        field(cell.port);
        field(pin_direction_name(cell.direction));
        field(cell_type_name(cell.cell));
        field(cell.control_port);
        out += std::to_string(cell.control_index);
        out.push_back(cell.is_control ? '1' : '0');
        out.push_back('\n');
    }
    return out;
}

}  // namespace

std::string_view cell_type_name(const CellType type) {
    switch (type) {
    case CellType::BC_1:
        return "BC_1";
    case CellType::BC_2:
        return "BC_2";
    case CellType::BC_3:
        return "BC_3";
    case CellType::BC_4:
        return "BC_4";
    case CellType::BC_5:
        return "BC_5";
    case CellType::BC_6:
        return "BC_6";
    case CellType::BC_7:
        return "BC_7";
    }
    return "UNKNOWN";
}

bool parse_cell_type(const std::string_view text, CellType& out) {
    for (const CellType type : {CellType::BC_1, CellType::BC_2, CellType::BC_3, CellType::BC_4,
                                CellType::BC_5, CellType::BC_6, CellType::BC_7}) {
        if (cell_type_name(type) == text) {
            out = type;
            return true;
        }
    }
    return false;
}

bool cell_has_update(const CellType type) {
    return type != CellType::BC_3 && type != CellType::BC_4 && type != CellType::BC_5;
}

bool cell_can_drive(const CellType type) {
    return type == CellType::BC_1 || type == CellType::BC_2 || type == CellType::BC_6 ||
           type == CellType::BC_7;
}

bool cell_can_control(const CellType type) {
    return type == CellType::BC_1 || type == CellType::BC_2 || type == CellType::BC_5;
}

bool cell_type_allowed(const CellType type, const std::string_view direction) {
    if (direction == "input") {
        return type == CellType::BC_1 || type == CellType::BC_2 || type == CellType::BC_3 ||
               type == CellType::BC_4 || type == CellType::BC_5;
    }
    if (direction == "output") {
        return type == CellType::BC_1 || type == CellType::BC_2;
    }
    if (direction == "bidir") {
        return type == CellType::BC_6 || type == CellType::BC_7;
    }
    return false;
}

std::string_view pin_direction_name(const PinDirection direction) {
    switch (direction) {
    case PinDirection::Input:
        return "input";
    case PinDirection::Output:
        return "output";
    case PinDirection::Bidir:
        return "bidir";
    }
    return "unknown";
}

std::string_view pin_direction_bsdl(const PinDirection direction) {
    switch (direction) {
    case PinDirection::Input:
        return "in";
    case PinDirection::Output:
        return "out";
    case PinDirection::Bidir:
        return "inout";
    }
    return "in";
}

bool parse_pin_direction(const std::string_view text, PinDirection& out) {
    if (text == "input") {
        out = PinDirection::Input;
        return true;
    }
    if (text == "output") {
        out = PinDirection::Output;
        return true;
    }
    if (text == "bidir") {
        out = PinDirection::Bidir;
        return true;
    }
    return false;
}

PackageReadResult read_package_map(const std::string_view text) {
    PackageReadResult result;
    JsonValue root;
    std::string parse_error;
    if (!frontend::parse_json(text, root, parse_error)) {
        result.errors.push_back("package map is not valid JSON: " + parse_error);
        return result;
    }
    if (!root.is_object()) {
        result.errors.push_back("package map must be a JSON object");
        return result;
    }
    if (!read_string_field(root, "package", true, result.map.package, result.errors)) {
        return result;
    }
    if (!valid_identifier(result.map.package)) {
        result.errors.push_back("field 'package' must be an identifier");
    }
    if (const JsonValue* tap = root.find("tap"); tap != nullptr) {
        if (!tap->is_object()) {
            result.errors.push_back("field 'tap' must be a JSON object");
        } else {
            for (const auto& [key, member] : tap->object) {
                std::string* target = nullptr;
                if (key == "tck") {
                    target = &result.map.tap.tck;
                } else if (key == "tms") {
                    target = &result.map.tap.tms;
                } else if (key == "tdi") {
                    target = &result.map.tap.tdi;
                } else if (key == "tdo") {
                    target = &result.map.tap.tdo;
                } else if (key == "trst_n") {
                    target = &result.map.tap.trst_n;
                } else {
                    result.errors.push_back("unknown field 'tap." + key + "'");
                    continue;
                }
                if (member == nullptr || !member->is_string() || member->text.empty()) {
                    result.errors.push_back("field 'tap." + key + "' must be a non-empty string");
                    continue;
                }
                *target = member->text;
            }
        }
    }
    const JsonValue* pins = root.find("pins");
    if (pins == nullptr || !pins->is_array() || pins->array.empty()) {
        result.errors.push_back("package map needs a non-empty 'pins' array");
        return result;
    }
    std::set<std::string> seen_pins;
    std::set<std::string> seen_ports;
    for (std::size_t index = 0; index < pins->array.size(); ++index) {
        const JsonValue& entry = *pins->array[index];
        const std::string label = "pin " + std::to_string(index + 1);
        if (!entry.is_object()) {
            result.errors.push_back(label + ": entry must be a JSON object");
            continue;
        }
        PackagePin pin;
        const bool pin_ok = read_string_field(entry, "pin", true, pin.pin, result.errors);
        const bool port_ok = read_string_field(entry, "port", true, pin.port, result.errors);
        std::string direction;
        const bool direction_ok =
            read_string_field(entry, "direction", true, direction, result.errors);
        if (!pin_ok || !port_ok || !direction_ok) {
            continue;
        }
        if (!is_tap_port(pin.port) && !valid_identifier(pin.port)) {
            result.errors.push_back(label + ": port '" + pin.port + "' is not an identifier");
            continue;
        }
        if (!parse_pin_direction(direction, pin.direction)) {
            result.errors.push_back(label + ": direction '" + direction +
                                    "' must be input, output or bidir");
            continue;
        }
        if (const JsonValue* cell = entry.find("cell"); cell != nullptr) {
            if (!cell->is_string() || !parse_cell_type(cell->text, pin.cell)) {
                result.errors.push_back(label + ": 'cell' must be BC_1..BC_7");
                continue;
            }
            pin.explicit_cell = true;
        } else {
            pin.cell =
                pin.direction == PinDirection::Input
                    ? CellType::BC_4
                    : (pin.direction == PinDirection::Output ? CellType::BC_1 : CellType::BC_7);
        }
        if (const JsonValue* control = entry.find("control"); control != nullptr) {
            if (!control->is_string() || !valid_identifier(control->text)) {
                result.errors.push_back(label + ": 'control' must be a port identifier");
                continue;
            }
            pin.control = control->text;
        }
        if (!seen_pins.insert(pin.pin).second) {
            result.errors.push_back(label + ": duplicate package pin '" + pin.pin + "'");
            continue;
        }
        if (!seen_ports.insert(pin.port).second) {
            result.errors.push_back(label + ": duplicate port '" + pin.port + "'");
            continue;
        }
        result.map.pins.push_back(std::move(pin));
    }
    result.ok = result.errors.empty();
    if (!result.ok) {
        result.map = PackageMap{};
    }
    return result;
}

PackageReadResult read_package_map_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        PackageReadResult result;
        result.errors.push_back("cannot open package map '" + path + "'");
        return result;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    PackageReadResult result = read_package_map(buffer.str());
    if (!result.ok) {
        for (std::string& error : result.errors) {
            error = path + ": " + error;
        }
    }
    return result;
}

BsrResult insert_bsr(const db::Design& design, const PackageMap& package) {
    BsrResult result;
    const db::Module* top = db::find_module(design, design.top);
    if (top == nullptr) {
        result.errors.push_back("top module '" + design.top + "' is not defined");
        return result;
    }
    if (package.package.empty()) {
        result.errors.push_back("package map has no package name");
    }
    if (package.pins.empty()) {
        result.errors.push_back("package map has no pins");
    }

    // WP-502: the TAP ports must be top-level ports. trst_n is optional.
    for (const std::string_view name : {kTapTck, kTapTms, kTapTdi}) {
        if (!contains(top->inputs, name)) {
            result.errors.push_back("top module has no TAP input '" + std::string(name) + "'");
        }
    }
    if (!contains(top->outputs, kTapTdo)) {
        result.errors.push_back("top module has no TAP output 'tdo'");
    }
    if (contains(top->outputs, kTapTrstN)) {
        result.errors.push_back("TAP pin 'trst_n' must be an input when present");
    }

    std::set<std::string> control_ports;
    for (const PackagePin& pin : package.pins) {
        if (!pin.control.empty()) {
            control_ports.insert(pin.control);
        }
    }

    std::vector<PackagePin> sorted = package.pins;
    std::sort(sorted.begin(), sorted.end(), pin_less);

    std::set<std::string> mapped_ports;
    for (const PackagePin& pin : sorted) {
        const std::string label = "pin '" + pin.pin + "'";
        if (is_tap_port(pin.port)) {
            result.errors.push_back(label + ": TAP port '" + pin.port +
                                    "' cannot own a boundary cell");
            continue;
        }
        const bool is_input = contains(top->inputs, pin.port);
        const bool is_output = contains(top->outputs, pin.port);
        if (!is_input && !is_output) {
            result.errors.push_back(label + ": port '" + pin.port + "' is not a top-level port");
            continue;
        }
        if (pin.direction == PinDirection::Input && (is_output || !is_input)) {
            result.errors.push_back(label + ": input direction does not match top port '" +
                                    pin.port + "'");
            continue;
        }
        if (pin.direction == PinDirection::Output && !is_output) {
            result.errors.push_back(label + ": output direction does not match top port '" +
                                    pin.port + "'");
            continue;
        }
        if (pin.direction == PinDirection::Bidir && !is_output) {
            result.errors.push_back(label + ": bidir direction needs a top output or inout '" +
                                    pin.port + "'");
            continue;
        }
        CellType cell = pin.cell;
        if (!pin.explicit_cell && pin.direction == PinDirection::Input &&
            control_ports.count(pin.port) != 0) {
            cell = CellType::BC_1;
        }
        if (!cell_type_allowed(cell, pin_direction_name(pin.direction))) {
            result.errors.push_back(label + ": cell " + std::string(cell_type_name(cell)) +
                                    " is not allowed for a " +
                                    std::string(pin_direction_name(pin.direction)) + " pin");
            continue;
        }
        if (pin.direction == PinDirection::Bidir && pin.control.empty()) {
            result.errors.push_back(label + ": bidir pin '" + pin.port + "' needs a control cell");
            continue;
        }
        if (!mapped_ports.insert(pin.port).second) {
            result.errors.push_back(label + ": duplicate port '" + pin.port + "'");
        }
    }

    for (const std::string& port : top->inputs) {
        if (!is_tap_port(port) && mapped_ports.count(port) == 0) {
            result.errors.push_back("top input '" + port + "' has no package pin");
        }
    }
    for (const std::string& port : top->outputs) {
        if (!is_tap_port(port) && mapped_ports.count(port) == 0) {
            result.errors.push_back("top output '" + port + "' has no package pin");
        }
    }

    // Resolve controls only after the cell list is sorted and indexed.
    result.bsr.package = package.package;
    for (std::size_t index = 0; index < sorted.size(); ++index) {
        const PackagePin& pin = sorted[index];
        if (!cell_type_allowed(pin.cell, pin_direction_name(pin.direction)) &&
            !(pin.direction == PinDirection::Input && control_ports.count(pin.port) != 0 &&
              cell_can_control(pin.cell))) {
            continue;
        }
        CellType cell = pin.cell;
        if (!pin.explicit_cell && pin.direction == PinDirection::Input &&
            control_ports.count(pin.port) != 0) {
            cell = CellType::BC_1;
        }
        BoundaryCell boundary;
        boundary.index = static_cast<std::uint32_t>(index);
        boundary.pin = pin.pin;
        boundary.port = pin.port;
        boundary.direction = pin.direction;
        boundary.cell = cell;
        boundary.control_port = pin.control;
        result.bsr.cells.push_back(std::move(boundary));
    }
    for (BoundaryCell& cell : result.bsr.cells) {
        if (cell.control_port.empty()) {
            continue;
        }
        const auto target = std::find_if(
            result.bsr.cells.begin(), result.bsr.cells.end(),
            [&](const BoundaryCell& candidate) { return candidate.port == cell.control_port; });
        if (target == result.bsr.cells.end()) {
            result.errors.push_back("control port '" + cell.control_port + "' of cell '" +
                                    cell.port + "' is not in the package map");
            continue;
        }
        if (target->port == cell.port) {
            result.errors.push_back("cell '" + cell.port + "' cannot control itself");
            continue;
        }
        if (target->direction != PinDirection::Input || !cell_can_control(target->cell)) {
            result.errors.push_back(
                "control port '" + cell.control_port +
                "' must be an input cell that can control (BC_1, BC_2 or BC_5)");
            continue;
        }
        cell.control_index = static_cast<std::int32_t>(target->index);
        target->is_control = true;
    }
    for (const BoundaryCell& cell : result.bsr.cells) {
        if (cell.direction == PinDirection::Input && control_ports.count(cell.port) != 0 &&
            !cell_can_control(cell.cell)) {
            result.errors.push_back("input '" + cell.port + "' is used as a control but its cell " +
                                    std::string(cell_type_name(cell.cell)) + " cannot control");
        }
    }
    result.ok = result.errors.empty();
    if (!result.ok) {
        result.bsr = BoundaryScan{};
    }
    return result;
}

std::string bsr_payload(const BoundaryScan& bsr) { return canonical_payload_cells(bsr); }

std::uint32_t bsr_hash(const BoundaryScan& bsr) { return db::crc32(bsr_payload(bsr)); }

std::string bsr_json(const BoundaryScan& bsr) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax-bscan-1\"";
    out << ",\"package\":" << json_escape(bsr.package);
    out << ",\"hash\":\"" << hex32(bsr_hash(bsr)) << "\"";
    out << ",\"boundary_length\":" << bsr.cells.size();
    out << ",\"cells\":[";
    for (std::size_t index = 0; index < bsr.cells.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const BoundaryCell& cell = bsr.cells[index];
        out << "{\"index\":" << cell.index;
        out << ",\"pin\":" << json_escape(cell.pin);
        out << ",\"port\":" << json_escape(cell.port);
        out << ",\"direction\":" << json_escape(pin_direction_name(cell.direction));
        out << ",\"cell\":" << json_escape(cell_type_name(cell.cell));
        out << ",\"control\":" << json_escape(cell.control_port);
        out << ",\"control_index\":" << cell.control_index;
        out << ",\"is_control\":" << (cell.is_control ? "true" : "false");
        out << '}';
    }
    out << "]}";
    return out.str();
}

std::string bsr_report_json(const BsrResult& result, const PackageMap& package) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax-bscan-report-1\"";
    out << ",\"ok\":" << (result.ok ? "true" : "false");
    out << ",\"package\":" << json_escape(package.package);
    out << ",\"pins\":" << package.pins.size();
    out << ",\"bsr\":";
    if (result.ok) {
        out << bsr_json(result.bsr);
    } else {
        out << "null";
    }
    out << ",\"errors\":[";
    for (std::size_t index = 0; index < result.errors.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        out << json_escape(result.errors[index]);
    }
    out << "]}";
    return out.str();
}

}  // namespace gmax::bscan
