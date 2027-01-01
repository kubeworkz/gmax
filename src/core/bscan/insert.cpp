#include "core/bscan/insert.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/bscan/drc.h"
#include "core/db/design.h"

namespace gmax::bscan {
namespace {

std::string net_name(const db::FlatNetlist& flat, const db::StringTable& strings,
                     const db::NetId net) {
    if (net == db::kInvalidId || net >= flat.net_count()) {
        return std::string();
    }
    const std::uint32_t name = flat.name_id[net];
    return name < strings.size() ? std::string(strings.at(name)) : std::string();
}

std::string sanitize_identifier(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_') {
            out.push_back(c);
        } else {
            out.push_back('_');
        }
    }
    if (out.empty()) {
        out = "cell";
    }
    if (out.front() >= '0' && out.front() <= '9') {
        out.insert(out.begin(), 'n');
    }
    return out;
}

std::string pad_id(const std::uint32_t value) {
    std::string text = std::to_string(value);
    while (text.size() < 6) {
        text.insert(text.begin(), '0');
    }
    return text;
}

db::Design materialize_design(const db::DesignDb& input) {
    const db::Design& original = input.design();
    const db::FlatNetlist& flat = input.flat();
    const db::StringTable& strings = input.strings();
    const db::Module* top = db::find_module(original, original.top);
    if (top != nullptr && original.instances.empty() && top->gates.size() == flat.gate_count()) {
        return original;
    }

    db::Design design;
    design.top = original.top;
    db::Module module;
    module.name = original.top;
    if (top != nullptr) {
        module.inputs = top->inputs;
        module.outputs = top->outputs;
    }
    for (db::GateId id = 0; id < flat.gate_count(); ++id) {
        db::Gate gate;
        gate.type = flat.type[id];
        gate.lib_cell = flat.lib_cell[id];
        gate.clock_edge = flat.clock_edge[id];
        for (std::uint32_t i = flat.fanin_begin[id]; i < flat.fanin_begin[id + 1]; ++i) {
            gate.fanins.push_back(net_name(flat, strings, flat.fanins[i]));
        }
        if (flat.out_net[id] != db::kInvalidId) {
            gate.out = net_name(flat, strings, flat.out_net[id]);
        }
        gate.name =
            "g" + pad_id(id) + "_" + (gate.out.empty() ? "n" : sanitize_identifier(gate.out));
        gate.enable = flat.enable[id] == db::kInvalidId ? std::string()
                                                        : net_name(flat, strings, flat.enable[id]);
        gate.async_clear = flat.async_clear[id] == db::kInvalidId
                               ? std::string()
                               : net_name(flat, strings, flat.async_clear[id]);
        gate.async_preset = flat.async_preset[id] == db::kInvalidId
                                ? std::string()
                                : net_name(flat, strings, flat.async_preset[id]);
        module.gates.push_back(std::move(gate));
    }
    design.modules.push_back(std::move(module));
    return design;
}

std::string unique_name(const std::string& base, std::set<std::string>& used) {
    std::string candidate = base;
    std::uint32_t suffix = 0;
    while (!used.insert(candidate).second) {
        ++suffix;
        candidate = base + "_" + std::to_string(suffix);
    }
    return candidate;
}

std::string json_escape(const std::string_view text) {
    std::string out;
    out.push_back('"');
    for (const char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
        }
        if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c < 0x20) {
            constexpr char kHex[] = "0123456789abcdef";
            out += "\\u00";
            out.push_back(kHex[(c >> 4) & 0x0Fu]);
            out.push_back(kHex[c & 0x0Fu]);
        } else {
            out.push_back(raw);
        }
    }
    out.push_back('"');
    return out;
}

std::string hex32(const std::uint32_t value) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string out(8, '0');
    for (int i = 0; i < 8; ++i) {
        out[static_cast<std::size_t>(7 - i)] = kHex[(value >> (i * 4)) & 0x0Fu];
    }
    return out;
}

}  // namespace

NetlistInsertResult insert_bsr_netlist(const db::DesignDb& input, const PackageMap& package,
                                       const BsrInsertOptions& options) {
    NetlistInsertResult result;
    if (const std::string error = options.tap.error(); !error.empty()) {
        result.errors.push_back(error);
        return result;
    }

    // A design that already carries boundary cells is not inserted a second
    // time: the cell gates and BSR records would be duplicated.
    for (const db::Module& module : input.design().modules) {
        for (const db::Gate& gate : module.gates) {
            if (gate.type == db::GateType::BoundaryCell) {
                result.errors.push_back("design already contains boundary cell gate '" + gate.name +
                                        "'");
                return result;
            }
        }
    }

    const BsrResult bsr = insert_bsr(input.design(), package);
    if (!bsr.ok) {
        result.errors = bsr.errors;
        return result;
    }
    const Report drc = run_drc(input.design(), package, options.tap, {});
    if (!drc.clean) {
        for (const drc::Finding& finding : drc.findings) {
            if (!finding.waived && finding.severity == drc::Severity::Error) {
                result.errors.push_back(finding.rule + ' ' + finding.subject + ": " +
                                        finding.message);
            }
        }
        if (result.errors.empty()) {
            result.errors.push_back("boundary-scan DRC is not clean");
        }
        return result;
    }

    result.database = input;
    result.database.design() = materialize_design(input);
    result.database.boundary() = db::BoundaryNetlist{};
    const std::string top_name = result.database.design().top;
    db::Module* top = nullptr;
    for (db::Module& module : result.database.design().modules) {
        if (module.name == top_name) {
            top = &module;
            break;
        }
    }
    if (top == nullptr) {
        result.errors.push_back("top module '" + top_name + "' is not defined");
        return result;
    }

    std::set<std::string> used_nets(top->inputs.begin(), top->inputs.end());
    used_nets.insert(top->outputs.begin(), top->outputs.end());
    std::set<std::string> used_gates;
    for (const db::Gate& gate : top->gates) {
        used_gates.insert(gate.name);
        for (const std::string& fanin : gate.fanins) {
            used_nets.insert(fanin);
        }
        if (!gate.out.empty()) {
            used_nets.insert(gate.out);
        }
    }

    const std::string capture_net = "bscan_capture";
    const std::string shift_net = "bscan_shift";
    const std::string update_net = "bscan_update";
    for (const std::string& name : {capture_net, shift_net, update_net}) {
        if (used_nets.count(name) != 0) {
            result.errors.push_back("test-mode net '" + name + "' already exists");
            return result;
        }
        used_nets.insert(name);
    }

    const std::vector<BoundaryCell>& cells = bsr.bsr.cells;
    const std::size_t count = cells.size();
    std::vector<std::string> core(count);
    std::vector<std::string> gate_names(count);
    std::vector<std::string> shift_in(count);
    for (std::size_t index = 0; index < count; ++index) {
        const BoundaryCell& cell = cells[index];
        core[index] = unique_name(cell.port + "_core", used_nets);
        gate_names[index] = unique_name("bcell_" + sanitize_identifier(cell.port), used_gates);
        if (index + 1 == count) {
            shift_in[index] = std::string(kTapTdi);
            continue;
        }
        shift_in[index] = "bscan_shift_in_" + std::to_string(index + 1);
        if (used_nets.count(shift_in[index]) != 0) {
            result.errors.push_back("shift-chain net '" + shift_in[index] + "' already exists");
            return result;
        }
        used_nets.insert(shift_in[index]);
    }

    std::map<std::string, std::string> input_rename;
    std::map<std::string, std::string> output_rename;
    std::vector<std::string> output_core(count);
    std::vector<bool> has_output(count, false);
    for (std::size_t index = 0; index < count; ++index) {
        const BoundaryCell& cell = cells[index];
        if (cell.direction == PinDirection::Input) {
            input_rename[cell.port] = core[index];
        } else {
            output_rename[cell.port] = core[index];
            has_output[index] = true;
        }
    }

    // Every output/bidir pad must have one driver in the flattened design.
    for (std::size_t index = 0; index < count; ++index) {
        if (!has_output[index]) {
            continue;
        }
        const BoundaryCell& cell = cells[index];
        const db::Gate* driver = nullptr;
        for (const db::Gate& gate : top->gates) {
            if (gate.out == cell.port) {
                if (driver != nullptr) {
                    result.errors.push_back("output port '" + cell.port +
                                            "' has more than one driver");
                    break;
                }
                driver = &gate;
            }
        }
        if (driver == nullptr && result.errors.empty()) {
            result.errors.push_back("output port '" + cell.port + "' has no driver");
        }
    }
    if (!result.errors.empty()) {
        return result;
    }

    const auto rename_net = [&](const std::string& name) -> std::string {
        if (const auto it = input_rename.find(name); it != input_rename.end()) {
            return it->second;
        }
        const auto out_it = output_rename.find(name);
        return out_it == output_rename.end() ? name : out_it->second;
    };
    for (db::Gate& gate : top->gates) {
        if (const auto it = output_rename.find(gate.out); it != output_rename.end()) {
            gate.out = it->second;
        }
        for (std::string& fanin : gate.fanins) {
            fanin = rename_net(fanin);
        }
    }

    db::BoundaryNetlist boundary;
    boundary.package = package.package;
    for (std::size_t index = 0; index < count; ++index) {
        const BoundaryCell& cell = cells[index];
        db::Gate gate;
        gate.type = db::GateType::BoundaryCell;
        gate.name = gate_names[index];
        if (cell.direction == PinDirection::Input) {
            gate.fanins = {cell.port, capture_net, shift_net, update_net, shift_in[index]};
            gate.out = core[index];
        } else {
            gate.fanins = {core[index], capture_net, shift_net, update_net, shift_in[index]};
            gate.out = cell.port;
        }
        if (cell.control_index >= 0 && static_cast<std::size_t>(cell.control_index) < count) {
            gate.fanins.push_back(core[static_cast<std::size_t>(cell.control_index)]);
        }
        top->gates.push_back(std::move(gate));

        db::BoundaryCellRecord record;
        record.index = cell.index;
        record.gate = gate_names[index];
        record.pin = cell.pin;
        record.port = cell.port;
        record.direction = std::string(pin_direction_name(cell.direction));
        record.cell_type = std::string(cell_type_name(cell.cell));
        record.control_port = cell.control_port;
        record.control_index = cell.control_index;
        record.is_control = cell.is_control;
        boundary.cells.push_back(std::move(record));
    }
    result.database.boundary() = std::move(boundary);

    const db::Status flattened = result.database.flatten();
    if (!flattened.ok()) {
        result.errors.push_back("cannot flatten the boundary-inserted design: " +
                                flattened.message());
        return result;
    }
    result.bsr = bsr.bsr;
    result.bsr_hash = bsr_hash(bsr.bsr);
    result.cells = count;
    result.ok = true;
    return result;
}

std::string insert_report_json(const NetlistInsertResult& result, const PackageMap& package) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax-bscan-insert-1\"";
    out << ",\"ok\":" << (result.ok ? "true" : "false");
    out << ",\"package\":" << json_escape(package.package);
    out << ",\"boundary_length\":" << result.cells;
    out << ",\"hash\":" << json_escape(hex32(result.bsr_hash));
    out << ",\"cells\":[";
    const std::vector<db::BoundaryCellRecord>& records = result.database.boundary().cells;
    for (std::size_t index = 0; index < records.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const db::BoundaryCellRecord& cell = records[index];
        out << "{\"index\":" << cell.index;
        out << ",\"gate\":" << json_escape(cell.gate);
        out << ",\"pin\":" << json_escape(cell.pin);
        out << ",\"port\":" << json_escape(cell.port);
        out << ",\"direction\":" << json_escape(cell.direction);
        out << ",\"cell\":" << json_escape(cell.cell_type);
        out << ",\"control\":" << json_escape(cell.control_port);
        out << ",\"control_index\":" << cell.control_index;
        out << ",\"is_control\":" << (cell.is_control ? "true" : "false");
        out << '}';
    }
    out << "],\"errors\":[";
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
