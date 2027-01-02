#include "core/dft/scan_insert.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/crc32.h"
#include "core/frontend/json.h"

namespace gmax::dft {
namespace {

using frontend::JsonValue;

std::string json_escape(const std::string_view text) {
    std::string out;
    out.push_back('"');
    for (const char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == '"') {
            out += "\\\"";
        } else if (c == '\\') {
            out += "\\\\";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c < 0x20) {
            const char* digits = "0123456789abcdef";
            out += "\\u00";
            out.push_back(digits[(c >> 4) & 0xf]);
            out.push_back(digits[c & 0xf]);
        } else {
            out.push_back(raw);
        }
    }
    out.push_back('"');
    return out;
}

std::string json_string_array(const std::vector<std::string>& values) {
    std::string out = "[";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i != 0) {
            out += ",";
        }
        out += json_escape(values[i]);
    }
    out += "]";
    return out;
}

bool read_file(const std::string& path, std::string& out, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot open '" + path + "'";
        return false;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (file.bad()) {
        error = "cannot read '" + path + "'";
        return false;
    }
    out = buffer.str();
    return true;
}

std::string required_string(const JsonValue& object, const std::string_view key,
                            const std::string& where, std::vector<std::string>& errors) {
    const JsonValue* value = object.find(key);
    if (value == nullptr || !value->is_string()) {
        errors.push_back(where + "." + std::string(key) + " must be a string");
        return {};
    }
    return value->text;
}

std::string optional_string(const JsonValue& object, const std::string_view key,
                            const std::string& where, std::vector<std::string>& errors) {
    const JsonValue* value = object.find(key);
    if (value == nullptr || value->kind == JsonValue::Kind::Null) {
        return {};
    }
    if (!value->is_string()) {
        errors.push_back(where + "." + std::string(key) + " must be a string");
        return {};
    }
    return value->text;
}

bool optional_bool(const JsonValue& object, const std::string_view key, const bool fallback,
                   const std::string& where, std::vector<std::string>& errors) {
    const JsonValue* value = object.find(key);
    if (value == nullptr || value->kind == JsonValue::Kind::Null) {
        return fallback;
    }
    if (value->kind != JsonValue::Kind::Bool) {
        errors.push_back(where + "." + std::string(key) + " must be true or false");
        return fallback;
    }
    return value->boolean;
}

double optional_number(const JsonValue& object, const std::string_view key, const double fallback,
                       const std::string& where, std::vector<std::string>& errors) {
    const JsonValue* value = object.find(key);
    if (value == nullptr || value->kind == JsonValue::Kind::Null) {
        return fallback;
    }
    if (!value->is_number()) {
        errors.push_back(where + "." + std::string(key) + " must be a number");
        return fallback;
    }
    return value->number;
}

std::string net_name(const db::FlatNetlist& flat, const db::StringTable& strings,
                     const db::NetId net) {
    if (net >= flat.net_count() || flat.name_id[net] >= strings.size()) {
        return {};
    }
    return std::string(strings.at(flat.name_id[net]));
}

std::string sanitize_identifier(const std::string_view text) {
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

std::string unique_name(const std::string& base, std::set<std::string>& used) {
    std::string candidate = base;
    std::uint32_t suffix = 0;
    while (!used.insert(candidate).second) {
        ++suffix;
        candidate = base + "_" + std::to_string(suffix);
    }
    return candidate;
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

bool dedicated_cell_ok(const frontend::Library& library, const std::string& name,
                       std::string& si_pin, std::string& se_pin, std::string& out_pin) {
    const frontend::Cell* cell = library.find_cell(name);
    if (cell == nullptr || !cell->test_cell.defined) {
        return false;
    }
    const auto find_signal = [&](const std::string_view signal) -> std::string {
        const auto it = cell->test_cell.signals.find(std::string(signal));
        return it == cell->test_cell.signals.end() ? std::string() : it->second;
    };
    si_pin = find_signal("test_scan_in");
    se_pin = find_signal("test_scan_enable");
    out_pin = find_signal("test_scan_out");
    if (si_pin.empty() || se_pin.empty() || out_pin.empty()) {
        return false;
    }
    return cell->find_pin(si_pin) != nullptr && cell->find_pin(se_pin) != nullptr &&
           cell->find_pin(out_pin) != nullptr;
}

struct Candidate {
    std::size_t gate_index = 0;
    std::string gate_name;
    std::string out_net;
    std::string clock_net;
    std::string d_net;
    std::string library_cell;
    const ScanMappingRow* row = nullptr;
    bool dedicated = false;
    std::uint32_t scan_lib_cell = db::kInvalidId;
    std::string scan_si_pin;
    std::string scan_se_pin;
    std::string scan_out_pin;
};

struct ChainBuild {
    std::string name;
    std::string clock;
    std::string scan_in;
    std::string scan_out;
    std::vector<std::size_t> candidates;  // indices into the candidates vector
};

bool find_gate_by_out(const db::FlatNetlist& flat, const db::StringTable& strings,
                      const std::string& name, db::GateId& out) {
    for (db::GateId gate = 0; gate < flat.gate_count(); ++gate) {
        if (flat.out_net[gate] != db::kInvalidId &&
            net_name(flat, strings, flat.out_net[gate]) == name) {
            out = gate;
            return true;
        }
    }
    return false;
}

const InsertedScanCell* find_cell_record(const InsertResult& result, const std::string& gate_name) {
    for (const InsertedScanCell& cell : result.cells) {
        if (cell.gate_name == gate_name) {
            return &cell;
        }
    }
    return nullptr;
}

bool contains(const std::vector<std::string>& values, const std::string_view value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

std::string gate_reference(const db::Gate& gate) {
    return gate.out.empty() ? std::string("1'b0") : gate.out;
}

bool is_combinational(const db::GateType type) {
    return type == db::GateType::And2 || type == db::GateType::Or2 || type == db::GateType::Nand2 ||
           type == db::GateType::Nor2 || type == db::GateType::Xor2 ||
           type == db::GateType::Xnor2 || type == db::GateType::Not || type == db::GateType::Buf ||
           type == db::GateType::Mux2 || type == db::GateType::Tie0 || type == db::GateType::Tie1 ||
           type == db::GateType::BoundaryCell;
}

}  // namespace

const ScanMappingRow* ScanMapping::find(const std::string_view library_cell) const {
    for (const ScanMappingRow& row : rows) {
        if (row.library_cell == library_cell) {
            return &row;
        }
    }
    return nullptr;
}

ScanMappingReadResult read_scan_mapping(const std::string_view text) {
    ScanMappingReadResult result;
    JsonValue root;
    std::string parse_error;
    if (!frontend::parse_json(text, root, parse_error)) {
        result.errors.push_back("invalid JSON: " + parse_error);
        return result;
    }
    if (!root.is_object()) {
        result.errors.push_back("scan-cell mapping must be an object");
        return result;
    }
    const JsonValue* rows = root.find("rows");
    if (rows == nullptr || !rows->is_array()) {
        result.errors.push_back("scan-cell mapping needs a rows array");
        return result;
    }
    std::set<std::string> seen;
    for (std::size_t i = 0; i < rows->array.size(); ++i) {
        const JsonValue* value = rows->array[i].get();
        const std::string where = "rows[" + std::to_string(i) + "]";
        if (value == nullptr || !value->is_object()) {
            result.errors.push_back(where + " must be an object");
            continue;
        }
        ScanMappingRow row;
        row.library_cell = required_string(*value, "library_cell", where, result.errors);
        row.sequential_type = required_string(*value, "sequential_type", where, result.errors);
        row.data_pin = optional_string(*value, "data_pin", where, result.errors);
        row.clock_pin = optional_string(*value, "clock_pin", where, result.errors);
        row.enable_pin = optional_string(*value, "enable_pin", where, result.errors);
        if (const JsonValue* async = value->find("async_pins");
            async != nullptr && async->kind != JsonValue::Kind::Null) {
            if (!async->is_array()) {
                result.errors.push_back(where + ".async_pins must be an array");
            } else {
                for (const auto& item : async->array) {
                    if (item == nullptr || !item->is_string()) {
                        result.errors.push_back(where + ".async_pins entries must be strings");
                    } else {
                        row.async_pins.push_back(item->text);
                    }
                }
            }
        }
        row.scan_data_pin = optional_string(*value, "scan_data_pin", where, result.errors);
        row.scan_enable_pin = optional_string(*value, "scan_enable_pin", where, result.errors);
        row.scan_out_pin = optional_string(*value, "scan_out_pin", where, result.errors);
        row.active_levels = optional_string(*value, "active_levels", where, result.errors);
        row.scan_equivalent_cell =
            optional_string(*value, "scan_equivalent_cell", where, result.errors);
        row.source = required_string(*value, "source", where, result.errors);
        if (!row.library_cell.empty() && !seen.insert(row.library_cell).second) {
            result.errors.push_back(where + ": library cell '" + row.library_cell +
                                    "' is mapped more than once");
        }
        if (row.sequential_type != "dff" && row.sequential_type != "latch") {
            result.errors.push_back(where + ".sequential_type must be dff or latch");
        }
        if (row.source != "test_cell" && row.source != "fallback") {
            result.errors.push_back(where + ".source must be test_cell or fallback");
        }
        if (row.data_pin.empty() || row.clock_pin.empty()) {
            result.errors.push_back(where + " needs data_pin and clock_pin");
        }
        if (row.scan_data_pin.empty() || row.scan_enable_pin.empty() || row.scan_out_pin.empty()) {
            result.errors.push_back(where +
                                    " needs scan_data_pin, scan_enable_pin and scan_out_pin");
        }
        result.mapping.rows.push_back(std::move(row));
    }
    result.ok = result.errors.empty() && !result.mapping.rows.empty();
    if (result.mapping.rows.empty() && result.errors.empty()) {
        result.errors.push_back("scan-cell mapping has no rows");
    }
    return result;
}

ScanMappingReadResult read_scan_mapping_file(const std::string& path) {
    ScanMappingReadResult result;
    std::string text;
    std::string error;
    if (!read_file(path, text, error)) {
        result.errors.push_back(error);
        return result;
    }
    return read_scan_mapping(text);
}

ScanSpecReadResult read_scan_spec(const std::string_view text) {
    ScanSpecReadResult result;
    JsonValue root;
    std::string parse_error;
    if (!frontend::parse_json(text, root, parse_error)) {
        result.errors.push_back("invalid JSON: " + parse_error);
        return result;
    }
    if (!root.is_object()) {
        result.errors.push_back("scan specification must be an object");
        return result;
    }
    ScanSpec spec;
    spec.chip = optional_string(root, "chip", "scan_spec", result.errors);
    spec.block = optional_string(root, "block", "scan_spec", result.errors);
    spec.scan_style = optional_string(root, "scan_style", "scan_spec", result.errors);
    if (spec.scan_style.empty()) {
        spec.scan_style = "mux_d";
    }
    spec.scan_enable = required_string(root, "scan_enable", "scan_spec", result.errors);
    spec.lockup = optional_string(root, "lockup", "scan_spec", result.errors);
    if (spec.lockup.empty()) {
        spec.lockup = "auto";
    }
    spec.scan_in_prefix = optional_string(root, "scan_in_prefix", "scan_spec", result.errors);
    if (spec.scan_in_prefix.empty()) {
        spec.scan_in_prefix = "si_";
    }
    spec.scan_out_prefix = optional_string(root, "scan_out_prefix", "scan_spec", result.errors);
    if (spec.scan_out_prefix.empty()) {
        spec.scan_out_prefix = "so_";
    }
    spec.acknowledge_fallback =
        optional_bool(root, "acknowledge_fallback", false, "scan_spec", result.errors);
    spec.max_chain_skew = optional_number(root, "max_chain_skew", 0.05, "scan_spec", result.errors);

    const JsonValue* clocks = root.find("test_clocks");
    if (clocks == nullptr || !clocks->is_array() || clocks->array.empty()) {
        result.errors.push_back("scan_spec.test_clocks must be a non-empty array");
    } else {
        for (const auto& item : clocks->array) {
            if (item == nullptr || !item->is_string() || item->text.empty()) {
                result.errors.push_back("scan_spec.test_clocks entries must be non-empty strings");
            } else {
                spec.test_clocks.push_back(item->text);
            }
        }
    }
    const JsonValue* chains = root.find("chain_count");
    if (chains == nullptr || !chains->is_number()) {
        result.errors.push_back("scan_spec.chain_count must be a number");
    } else {
        const double number = chains->number;
        if (number < 1.0 || number != std::floor(number) || number > 1024.0) {
            result.errors.push_back("scan_spec.chain_count must be an integer in 1..1024");
        } else {
            spec.chain_count = static_cast<std::uint32_t>(number);
        }
    }
    if (spec.scan_style != "mux_d" && spec.scan_style != "dedicated" &&
        spec.scan_style != "hybrid") {
        result.errors.push_back("scan_spec.scan_style must be mux_d, dedicated or hybrid");
    }
    if (spec.lockup != "auto" && spec.lockup != "always" && spec.lockup != "never") {
        result.errors.push_back("scan_spec.lockup must be auto, always or never");
    }
    if (spec.max_chain_skew < 0.0 || spec.max_chain_skew > 1.0) {
        result.errors.push_back("scan_spec.max_chain_skew must be in 0..1");
    }
    result.spec = std::move(spec);
    result.ok = result.errors.empty();
    return result;
}

ScanSpecReadResult read_scan_spec_file(const std::string& path) {
    ScanSpecReadResult result;
    std::string text;
    std::string error;
    if (!read_file(path, text, error)) {
        result.errors.push_back(error);
        return result;
    }
    return read_scan_spec(text);
}

InsertResult insert_scan(const db::DesignDb& input, const frontend::Library& library,
                         const ScanMapping& mapping, const ScanSpec& spec) {
    InsertResult result;
    result.database = input;
    result.database.design() = materialize_design(input);
    const db::Status materialized = result.database.flatten();
    if (!materialized.ok()) {
        result.errors.push_back("cannot flatten the design for scan insertion: " +
                                materialized.message());
        return result;
    }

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

    if (spec.scan_enable.empty() || !used_nets.insert(spec.scan_enable).second) {
        result.errors.push_back("scan enable '" + spec.scan_enable +
                                "' is empty or already exists as a net");
    }

    std::vector<Candidate> candidates;
    std::size_t latch_count = 0;
    for (std::size_t index = 0; index < top->gates.size(); ++index) {
        const db::Gate& gate = top->gates[index];
        if (gate.type == db::GateType::Dlat) {
            ++latch_count;
            result.errors.push_back("latch '" + gate.name +
                                    "' is present; v1 scan insertion refuses latches, bypass or "
                                    "remove it before insertion");
            continue;
        }
        if (gate.type != db::GateType::Dff) {
            continue;
        }
        if (gate.fanins.size() < 2) {
            result.errors.push_back("flip-flop '" + gate.name + "' has no data and clock fanin");
            continue;
        }
        const frontend::Cell* library_cell =
            gate.lib_cell < library.cells.size() ? &library.cells[gate.lib_cell] : nullptr;
        if (library_cell == nullptr) {
            result.errors.push_back("flip-flop '" + gate.name +
                                    "' does not name a library cell in the supplied Liberty set");
            continue;
        }
        const ScanMappingRow* row = mapping.find(library_cell->name);
        if (row == nullptr) {
            result.errors.push_back("flip-flop '" + gate.name + "' uses library cell '" +
                                    library_cell->name +
                                    "', which has no row in the scan-cell mapping table");
            continue;
        }
        if (row->sequential_type != "dff") {
            result.errors.push_back("flip-flop '" + gate.name + "' maps to '" + row->library_cell +
                                    "' whose sequential_type is '" + row->sequential_type +
                                    "', not dff");
            continue;
        }
        if (row->source == "fallback" && !spec.acknowledge_fallback) {
            result.errors.push_back("mapping row for '" + row->library_cell +
                                    "' uses source fallback; the scan specification must set "
                                    "acknowledge_fallback to true");
            continue;
        }
        if (!contains(spec.test_clocks, gate.fanins[1])) {
            result.errors.push_back("flip-flop '" + gate.name + "' is clocked by '" +
                                    gate.fanins[1] + "', which is not in scan_spec.test_clocks");
            continue;
        }

        Candidate candidate;
        candidate.gate_index = index;
        candidate.gate_name = gate.name;
        candidate.out_net = gate.out;
        candidate.d_net = gate.fanins[0];
        candidate.clock_net = gate.fanins[1];
        candidate.library_cell = library_cell->name;
        candidate.row = row;

        bool use_dedicated = false;
        if (spec.scan_style != "mux_d" && !row->scan_equivalent_cell.empty()) {
            std::string si_pin;
            std::string se_pin;
            std::string out_pin;
            if (dedicated_cell_ok(library, row->scan_equivalent_cell, si_pin, se_pin, out_pin)) {
                const frontend::Cell* scan_cell = library.find_cell(row->scan_equivalent_cell);
                candidate.dedicated = true;
                candidate.scan_lib_cell = scan_cell->index;
                candidate.scan_si_pin = row->scan_data_pin.empty() ? si_pin : row->scan_data_pin;
                candidate.scan_se_pin =
                    row->scan_enable_pin.empty() ? se_pin : row->scan_enable_pin;
                candidate.scan_out_pin = row->scan_out_pin.empty() ? out_pin : row->scan_out_pin;
                use_dedicated = true;
            } else if (spec.scan_style == "dedicated") {
                result.errors.push_back("mapping row for '" + row->library_cell +
                                        "' names scan_equivalent_cell '" +
                                        row->scan_equivalent_cell +
                                        "', which is not a complete scan cell in the Liberty set");
                continue;
            }
        } else if (spec.scan_style == "dedicated") {
            result.errors.push_back("mapping row for '" + row->library_cell +
                                    "' has no usable scan_equivalent_cell for the dedicated "
                                    "style");
            continue;
        }
        if (!use_dedicated) {
            candidate.scan_si_pin = row->scan_data_pin.empty() ? "SI" : row->scan_data_pin;
            candidate.scan_se_pin = row->scan_enable_pin.empty() ? "SE" : row->scan_enable_pin;
            candidate.scan_out_pin = row->scan_out_pin.empty() ? "Q" : row->scan_out_pin;
        }
        candidates.push_back(std::move(candidate));
    }

    if (top->gates.empty() || candidates.empty()) {
        result.errors.push_back("the design has no flip-flops to scan");
    }
    if (!result.errors.empty()) {
        return result;
    }

    // Target-count allocation across clock partitions. A chain never mixes
    // clocks, so each clock partition gets at least one chain and the rest are
    // assigned to the partition with the largest cells-per-chain ratio.
    std::map<std::string, std::vector<std::size_t>> by_clock;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        by_clock[candidates[i].clock_net].push_back(i);
    }
    if (by_clock.size() > spec.chain_count) {
        result.errors.push_back("the design has " + std::to_string(by_clock.size()) +
                                " clock domains but scan_spec.chain_count is " +
                                std::to_string(spec.chain_count) + "; chains may not mix clocks");
        return result;
    }

    struct Partition {
        std::string clock;
        std::vector<std::size_t> cells;
        std::uint32_t chains = 1;
    };
    std::vector<Partition> partitions;
    for (auto& [clock, cells] : by_clock) {
        Partition partition;
        partition.clock = clock;
        partition.cells = std::move(cells);
        partitions.push_back(std::move(partition));
    }
    std::uint32_t remaining = spec.chain_count - static_cast<std::uint32_t>(partitions.size());
    while (remaining > 0) {
        std::size_t best = 0;
        double best_ratio = -1.0;
        for (std::size_t p = 0; p < partitions.size(); ++p) {
            const double ratio = static_cast<double>(partitions[p].cells.size()) /
                                 static_cast<double>(partitions[p].chains);
            if (ratio > best_ratio + 1e-12) {
                best_ratio = ratio;
                best = p;
            }
        }
        ++partitions[best].chains;
        --remaining;
    }

    std::vector<ChainBuild> chains;
    for (std::uint32_t p = 0; p < partitions.size(); ++p) {
        Partition& partition = partitions[p];
        const std::uint32_t first = static_cast<std::uint32_t>(chains.size());
        for (std::uint32_t k = 0; k < partition.chains; ++k) {
            const std::uint32_t id = first + k;
            ChainBuild chain;
            chain.name = "chain" + std::to_string(id);
            chain.clock = partition.clock;
            chain.scan_in = spec.scan_in_prefix + std::to_string(id);
            chain.scan_out = spec.scan_out_prefix + std::to_string(id);
            if (!used_nets.insert(chain.scan_in).second ||
                !used_nets.insert(chain.scan_out).second) {
                result.errors.push_back("generated scan pin names '" + chain.scan_in + "' / '" +
                                        chain.scan_out + "' collide with existing nets");
            }
            chains.push_back(std::move(chain));
        }
        // Deterministic tie-break: sort the partition's cells by output net
        // name, then place each into the least-loaded allocated chain, lowest
        // chain id first. This is first-fit-decreasing for equal-size cells.
        std::sort(partition.cells.begin(), partition.cells.end(),
                  [&](std::size_t a, std::size_t b) {
                      if (candidates[a].out_net != candidates[b].out_net) {
                          return candidates[a].out_net < candidates[b].out_net;
                      }
                      return candidates[a].gate_name < candidates[b].gate_name;
                  });
        for (std::size_t cell_index : partition.cells) {
            std::size_t best_chain = first;
            for (std::uint32_t k = 1; k < partition.chains; ++k) {
                const std::uint32_t id = first + k;
                if (chains[id].candidates.size() < chains[best_chain].candidates.size()) {
                    best_chain = id;
                }
            }
            chains[best_chain].candidates.push_back(cell_index);
        }
    }
    if (!result.errors.empty()) {
        return result;
    }

    std::size_t min_length = static_cast<std::size_t>(-1);
    std::size_t max_length = 0;
    for (const ChainBuild& chain : chains) {
        min_length = std::min(min_length, chain.candidates.size());
        max_length = std::max(max_length, chain.candidates.size());
        if (chain.candidates.empty()) {
            result.errors.push_back("chain '" + chain.name + "' has no cells");
        }
    }
    const double skew = max_length == 0 ? 0.0
                                        : static_cast<double>(max_length - min_length) /
                                              static_cast<double>(max_length);
    if (skew > spec.max_chain_skew + 1e-12) {
        result.errors.push_back("chain length skew is " + std::to_string(skew * 100.0) +
                                "%, above the " + std::to_string(spec.max_chain_skew * 100.0) +
                                "% limit in the scan specification");
    }
    if (!result.errors.empty()) {
        return result;
    }

    // Insert scan muxes, replace Dff gates with ScanCell gates, and add the
    // scan ports and scan-out buffers.
    top->inputs.push_back(spec.scan_enable);
    for (const ChainBuild& chain : chains) {
        top->inputs.push_back(chain.scan_in);
        top->outputs.push_back(chain.scan_out);
    }

    std::vector<InsertedScanCell> records(candidates.size());
    for (std::size_t c = 0; c < chains.size(); ++c) {
        const ChainBuild& chain = chains[c];
        const std::size_t n = chain.candidates.size();
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t candidate_index = chain.candidates[i];
            Candidate& candidate = candidates[candidate_index];
            db::Gate& gate = top->gates[candidate.gate_index];
            const std::string scan_in_net =
                (i + 1 < n) ? candidates[chain.candidates[i + 1]].out_net : chain.scan_in;

            InsertedScanCell record;
            record.gate_name = gate.name;
            record.out_net = candidate.out_net;
            record.library_cell = candidate.library_cell;
            record.style = candidate.dedicated ? "dedicated" : "mux_d";
            record.chain = static_cast<std::uint32_t>(c);
            record.bit_from_scan_in = static_cast<std::uint32_t>(n - i);
            record.scan_in_net = scan_in_net;
            record.scan_enable_net = spec.scan_enable;
            record.data_pin = candidate.row->data_pin;
            record.clock_pin = candidate.row->clock_pin;
            record.enable_pin = candidate.row->enable_pin;
            record.async_pins = candidate.row->async_pins;
            record.scan_data_pin = candidate.scan_si_pin;
            record.scan_enable_pin = candidate.scan_se_pin;
            record.scan_out_pin = candidate.scan_out_pin;

            if (candidate.dedicated) {
                gate.type = db::GateType::ScanCell;
                gate.lib_cell = candidate.scan_lib_cell;
                record.scan_cell = candidate.row->scan_equivalent_cell;
            } else {
                const std::string mux_name =
                    unique_name("scan_mux_" + sanitize_identifier(gate.name), used_gates);
                const std::string mux_out =
                    unique_name("scan_d_" + sanitize_identifier(gate.name), used_nets);
                gate.type = db::GateType::ScanCell;
                gate.fanins[0] = mux_out;
                db::Gate mux;
                mux.type = db::GateType::Mux2;
                mux.name = mux_name;
                // Mux2 convention: {then, else, select} = {scan-in, D, SE}.
                mux.fanins = {scan_in_net, candidate.d_net, spec.scan_enable};
                mux.out = mux_out;
                mux.lib_cell = db::kInvalidId;
                top->gates.push_back(std::move(mux));
                record.mux_name = mux_name;
                record.scan_cell = candidate.library_cell;
            }
            records[candidate_index] = std::move(record);
        }
        const std::string first_out = candidates[chain.candidates.front()].out_net;
        db::Gate scan_out;
        scan_out.type = db::GateType::Buf;
        scan_out.name = unique_name("scan_out_buf_" + std::to_string(c), used_gates);
        scan_out.fanins = {first_out};
        scan_out.out = chain.scan_out;
        scan_out.lib_cell = db::kInvalidId;
        top->gates.push_back(std::move(scan_out));
    }

    const db::Status flattened = result.database.flatten();
    if (!flattened.ok()) {
        result.errors.push_back("cannot flatten the scan-inserted design: " + flattened.message());
        return result;
    }

    const db::FlatNetlist& flat = result.database.flat();
    const db::StringTable& strings = result.database.strings();
    result.cells = records;

    scan::ChainMap map;
    map.scan_enable = spec.scan_enable;
    map.derived = false;
    for (std::size_t c = 0; c < chains.size(); ++c) {
        const ChainBuild& chain = chains[c];
        scan::ScanChain chain_map;
        chain_map.name = chain.name;
        chain_map.scan_in = chain.scan_in;
        chain_map.scan_out = chain.scan_out;
        for (std::size_t i = 0; i < chain.candidates.size(); ++i) {
            const Candidate& candidate = candidates[chain.candidates[i]];
            db::GateId gate = db::kInvalidId;
            if (!find_gate_by_out(flat, strings, candidate.out_net, gate)) {
                result.errors.push_back("inserted scan cell '" + candidate.gate_name +
                                        "' has no gate in the flattened design");
                return result;
            }
            chain_map.cells.push_back(gate);
        }
        map.chains.push_back(std::move(chain_map));
    }
    std::size_t assigned = 0;
    for (const scan::ScanChain& chain : map.chains) {
        assigned += chain.cells.size();
    }
    std::size_t scan_cells = 0;
    for (db::GateId gate = 0; gate < flat.gate_count(); ++gate) {
        if (flat.type[gate] == db::GateType::ScanCell) {
            ++scan_cells;
        }
        if (flat.type[gate] == db::GateType::Dff) {
            result.errors.push_back("an un-replaced DFF remains after scan insertion");
            break;
        }
    }
    if (assigned != scan_cells) {
        result.errors.push_back("chain map covers " + std::to_string(assigned) + " of " +
                                std::to_string(scan_cells) + " scan cells");
    }
    if (!result.errors.empty()) {
        return result;
    }

    result.map = std::move(map);
    ScanReport report;
    report.chip = spec.chip;
    report.block = spec.block;
    report.scan_style = spec.scan_style;
    report.scan_enable = spec.scan_enable;
    report.lockup = spec.lockup;
    report.flops = candidates.size();
    report.scan_cells = scan_cells;
    report.mux_d_cells = 0;
    report.dedicated_cells = 0;
    for (const InsertedScanCell& cell : records) {
        if (cell.style == "dedicated") {
            ++report.dedicated_cells;
        } else {
            ++report.mux_d_cells;
        }
    }
    report.latches = latch_count;
    report.clock_partitions = partitions.size();
    report.lockups = 0;
    report.chain_count = chains.size();
    report.chain_length_min = min_length;
    report.chain_length_max = max_length;
    report.max_chain_skew = spec.max_chain_skew;
    report.achieved_skew = skew;
    report.chain_map_hash = scan::chain_map_hash(result.map);
    for (const ChainBuild& chain : chains) {
        ChainSummary summary;
        summary.name = chain.name;
        summary.clock = chain.clock;
        summary.length = chain.candidates.size();
        summary.scan_in = chain.scan_in;
        summary.scan_out = chain.scan_out;
        report.chains.push_back(summary);
    }
    report.cells = records;
    report.cost_function =
        "minimize chain length skew (max - min) / max, then max chain length, then lockup "
        "count; partition by clock domain first so lockups are zero";
    report.tie_breaks = {
        "clock partitions sorted by clock net name",
        "cells within a partition sorted by output net name",
        "equal-size first-fit-decreasing packing assigns to the least-loaded chain",
        "equal-load ties go to the lowest chain id",
        "chain map vectors are bit 0 nearest scan-out; report bit positions are 1-based from "
        "scan-in"};
    report.equivalence_proof =
        "SE=0 selects the functional D input at every inserted Mux2; clock, enable and async "
        "controls are copied unchanged from each replaced flip-flop. Dedicated scan cells rely on "
        "the library test_cell SE=0 function. Functional behavior is preserved by construction.";
    result.report = std::move(report);
    result.ok = true;
    return result;
}

std::string scan_map_json(const InsertResult& result) {
    const db::FlatNetlist& flat = result.database.flat();
    const db::StringTable& strings = result.database.strings();
    const scan::ChainMap& map = result.map;
    std::ostringstream out;
    out << "{\"scan_enable\":" << json_escape(map.scan_enable) << ",\"chains\":[";
    for (std::size_t c = 0; c < map.chains.size(); ++c) {
        const scan::ScanChain& chain = map.chains[c];
        if (c != 0) {
            out << ",";
        }
        out << "{\"name\":" << json_escape(chain.name)
            << ",\"scan_in\":" << json_escape(chain.scan_in)
            << ",\"scan_out\":" << json_escape(chain.scan_out) << ",\"cells\":[";
        for (std::size_t i = 0; i < chain.cells.size(); ++i) {
            if (i != 0) {
                out << ",";
            }
            const db::GateId gate = chain.cells[i];
            const db::NetId net = gate < flat.gate_count() ? flat.out_net[gate] : db::kInvalidId;
            out << json_escape(net_name(flat, strings, net));
        }
        out << "]}";
    }
    out << "]}\n";
    return out.str();
}

std::string scan_report_json(const ScanReport& report) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax.scan-report/1\""
        << ",\"chip\":" << json_escape(report.chip) << ",\"block\":" << json_escape(report.block)
        << ",\"scan_style\":" << json_escape(report.scan_style)
        << ",\"scan_enable\":" << json_escape(report.scan_enable)
        << ",\"lockup\":" << json_escape(report.lockup) << ",\"flops\":" << report.flops
        << ",\"scan_cells\":" << report.scan_cells << ",\"mux_d_cells\":" << report.mux_d_cells
        << ",\"dedicated_cells\":" << report.dedicated_cells << ",\"latches\":" << report.latches
        << ",\"clock_partitions\":" << report.clock_partitions << ",\"lockups\":" << report.lockups
        << ",\"chains\":" << report.chain_count
        << ",\"chain_length_min\":" << report.chain_length_min
        << ",\"chain_length_max\":" << report.chain_length_max
        << ",\"max_chain_skew\":" << report.max_chain_skew
        << ",\"achieved_skew\":" << report.achieved_skew << ",\"chain_map_hash\":\"" << std::hex
        << report.chain_map_hash << std::dec << "\""
        << ",\"cost_function\":" << json_escape(report.cost_function)
        << ",\"tie_breaks\":" << json_string_array(report.tie_breaks)
        << ",\"equivalence_proof\":" << json_escape(report.equivalence_proof)
        << ",\"chain_list\":[";
    for (std::size_t i = 0; i < report.chains.size(); ++i) {
        const ChainSummary& chain = report.chains[i];
        if (i != 0) {
            out << ",";
        }
        out << "{\"name\":" << json_escape(chain.name) << ",\"clock\":" << json_escape(chain.clock)
            << ",\"length\":" << chain.length << ",\"scan_in\":" << json_escape(chain.scan_in)
            << ",\"scan_out\":" << json_escape(chain.scan_out) << "}";
    }
    out << "],\"cells\":[";
    for (std::size_t i = 0; i < report.cells.size(); ++i) {
        const InsertedScanCell& cell = report.cells[i];
        if (i != 0) {
            out << ",";
        }
        out << "{\"gate\":" << json_escape(cell.gate_name)
            << ",\"net\":" << json_escape(cell.out_net)
            << ",\"library_cell\":" << json_escape(cell.library_cell)
            << ",\"scan_cell\":" << json_escape(cell.scan_cell)
            << ",\"style\":" << json_escape(cell.style) << ",\"chain\":" << cell.chain
            << ",\"bit_from_scan_in\":" << cell.bit_from_scan_in
            << ",\"scan_in_net\":" << json_escape(cell.scan_in_net)
            << ",\"mux\":" << json_escape(cell.mux_name) << "}";
    }
    out << "]}\n";
    return out.str();
}

std::string scan_netlist_verilog(const InsertResult& result) {
    const db::Design& design = result.database.design();
    const db::Module* top = db::find_module(design, design.top);
    if (top == nullptr) {
        return std::string();
    }
    std::set<std::string> inputs(top->inputs.begin(), top->inputs.end());
    std::set<std::string> outputs(top->outputs.begin(), top->outputs.end());
    std::set<std::string> nets;
    for (const db::Gate& gate : top->gates) {
        for (const std::string& fanin : gate.fanins) {
            nets.insert(fanin);
        }
        if (!gate.out.empty()) {
            nets.insert(gate.out);
        }
    }
    for (const std::string& name : inputs) {
        nets.erase(name);
    }
    for (const std::string& name : outputs) {
        nets.erase(name);
    }

    std::ostringstream out;
    out << "// gmax scan-inserted netlist (WP-101 scan replacement, WP-102 chain stitching)\n";
    out << "// scan_style: " << result.report.scan_style
        << ", scan_enable: " << result.report.scan_enable
        << ", chains: " << result.report.chain_count << "\n";
    out << "// SE=0 selects the functional D input; scan nets follow the scan map bit order.\n";
    out << "module " << top->name << " (";
    bool first = true;
    for (const std::string& port : top->inputs) {
        out << (first ? "" : ", ") << port;
        first = false;
    }
    for (const std::string& port : top->outputs) {
        out << ", " << port;
    }
    out << ");\n";
    std::set<std::string> reg_nets;
    for (const db::Gate& gate : top->gates) {
        if (gate.type != db::GateType::ScanCell) {
            continue;
        }
        const InsertedScanCell* record = find_cell_record(result, gate.name);
        if (record != nullptr && record->style != "dedicated" && gate.fanins.size() >= 2) {
            reg_nets.insert(gate.out);
        }
    }
    for (const std::string& port : top->inputs) {
        out << "  input " << port << ";\n";
    }
    for (const std::string& port : top->outputs) {
        out << "  " << (reg_nets.count(port) != 0 ? "output reg " : "output ") << port << ";\n";
    }
    for (const std::string& net : nets) {
        out << "  " << (reg_nets.count(net) != 0 ? "reg " : "wire ") << net << ";\n";
    }

    const auto mux_expr = [](const db::Gate& gate) -> std::string {
        if (gate.fanins.size() < 3) {
            return "1'b0";
        }
        return gate.fanins[2] + " ? " + gate.fanins[0] + " : " + gate.fanins[1];
    };

    for (const db::Gate& gate : top->gates) {
        if (gate.type == db::GateType::ScanCell) {
            const InsertedScanCell* record = find_cell_record(result, gate.name);
            if (record == nullptr) {
                continue;
            }
            if (record->style == "dedicated" && gate.fanins.size() >= 2) {
                out << "  " << record->scan_cell << " " << gate.name << " (."
                    << (record->data_pin.empty() ? "D" : record->data_pin) << "(" << gate.fanins[0]
                    << "), ." << (record->clock_pin.empty() ? "CLK" : record->clock_pin) << "("
                    << gate.fanins[1] << "), ." << record->scan_data_pin << "("
                    << record->scan_in_net << "), ." << record->scan_enable_pin << "("
                    << record->scan_enable_net << "), ." << record->scan_out_pin << "(" << gate.out
                    << ")";
                if (!gate.enable.empty() && !record->enable_pin.empty()) {
                    out << ", ." << record->enable_pin << "(" << gate.enable << ")";
                }
                for (std::size_t i = 0; i < record->async_pins.size() && i + 3 < gate.fanins.size();
                     ++i) {
                    out << ", ." << record->async_pins[i] << "(" << gate.fanins[i + 3] << ")";
                }
                out << ");\n";
                continue;
            }
            if (gate.fanins.size() >= 2) {
                out << "  // scan cell " << gate.name << " chain " << record->chain
                    << " bit from scan-in " << record->bit_from_scan_in << "\n";
                const std::string edge =
                    gate.clock_edge == db::ClockEdge::Falling ? "negedge " : "posedge ";
                std::string sensitivity = edge + gate.fanins[1];
                if (!gate.async_clear.empty()) {
                    sensitivity += " or posedge " + gate.async_clear;
                }
                if (!gate.async_preset.empty()) {
                    sensitivity += " or posedge " + gate.async_preset;
                }
                out << "  always @(" << sensitivity << ") begin\n";
                if (!gate.async_clear.empty()) {
                    out << "    if (" << gate.async_clear << ") " << gate.out << " <= 1'b0;\n";
                } else if (!gate.async_preset.empty()) {
                    out << "    if (" << gate.async_preset << ") " << gate.out << " <= 1'b1;\n";
                }
                if (!gate.async_clear.empty() || !gate.async_preset.empty()) {
                    out << "    else ";
                } else {
                    out << "    ";
                }
                if (!gate.enable.empty()) {
                    out << "if (" << gate.enable << ") ";
                }
                out << gate.out << " <= " << gate.fanins[0] << ";\n";
                out << "  end\n";
            }
            continue;
        }
        if (gate.type == db::GateType::Dff) {
            continue;
        }
        if (!is_combinational(gate.type)) {
            out << "  // unsupported gate " << gate.name << " (" << db::gate_type_name(gate.type)
                << ")\n";
            continue;
        }
        std::string expression;
        switch (gate.type) {
        case db::GateType::And2:
            expression = gate.fanins.size() >= 2 ? gate.fanins[0] + " & " + gate.fanins[1] : "1'b0";
            break;
        case db::GateType::Or2:
            expression = gate.fanins.size() >= 2 ? gate.fanins[0] + " | " + gate.fanins[1] : "1'b0";
            break;
        case db::GateType::Nand2:
            expression = gate.fanins.size() >= 2
                             ? "~(" + gate.fanins[0] + " & " + gate.fanins[1] + ")"
                             : "1'b0";
            break;
        case db::GateType::Nor2:
            expression = gate.fanins.size() >= 2
                             ? "~(" + gate.fanins[0] + " | " + gate.fanins[1] + ")"
                             : "1'b0";
            break;
        case db::GateType::Xor2:
            expression = gate.fanins.size() >= 2 ? gate.fanins[0] + " ^ " + gate.fanins[1] : "1'b0";
            break;
        case db::GateType::Xnor2:
            expression = gate.fanins.size() >= 2
                             ? "~(" + gate.fanins[0] + " ^ " + gate.fanins[1] + ")"
                             : "1'b0";
            break;
        case db::GateType::Not:
            expression = gate.fanins.empty() ? "1'b0" : "~" + gate.fanins[0];
            break;
        case db::GateType::Buf:
        case db::GateType::BoundaryCell:
            expression = gate.fanins.empty() ? "1'b0" : gate.fanins[0];
            break;
        case db::GateType::Mux2:
            expression = mux_expr(gate);
            break;
        case db::GateType::Tie0:
            expression = "1'b0";
            break;
        case db::GateType::Tie1:
            expression = "1'b1";
            break;
        default:
            expression = "1'b0";
            break;
        }
        out << "  // " << gate.name << "\n";
        out << "  assign " << gate_reference(gate) << " = " << expression << ";\n";
    }
    out << "endmodule\n";
    return out.str();
}

std::string scan_layout_def(const InsertResult& result) {
    const db::Design& design = result.database.design();
    const db::Module* top = db::find_module(design, design.top);
    const std::string name = top == nullptr ? std::string("top") : top->name;

    // Group cell records by chain in map bit order (bit 0 nearest scan-out).
    std::vector<std::vector<const InsertedScanCell*>> chains(result.report.chains.size());
    for (const InsertedScanCell& cell : result.cells) {
        if (cell.chain < chains.size()) {
            chains[cell.chain].push_back(&cell);
        }
    }
    for (auto& chain : chains) {
        std::sort(chain.begin(), chain.end(),
                  [](const InsertedScanCell* a, const InsertedScanCell* b) {
                      return a->bit_from_scan_in > b->bit_from_scan_in;
                  });
    }

    std::ostringstream out;
    out << "# gmax scan DEF (WP-102 scan chain view). Synthetic deterministic placement:\n";
    out << "# TBD-12 physical data is not an input yet, so coordinates are not real.\n";
    out << "VERSION 5.8 ;\n";
    out << "DIVIDERCHAR \"/\" ;\n";
    out << "BUSBITCHARS \"[]\" ;\n";
    out << "DESIGN " << name << " ;\n";
    out << "UNITS DISTANCE MICRONS 1000 ;\n";
    const std::size_t columns = 8;
    std::size_t rows = (result.cells.size() + columns - 1) / columns;
    if (rows == 0) {
        rows = 1;
    }
    out << "DIEAREA ( 0 0 ) ( " << (columns * 2000) << ' ' << (rows * 2000) << " ) ;\n";
    out << "COMPONENTS " << result.cells.size() << " ;\n";
    std::map<std::string, std::size_t> placement;
    for (std::size_t i = 0; i < result.cells.size(); ++i) {
        const InsertedScanCell& cell = result.cells[i];
        placement[cell.out_net] = i;
        const std::size_t x = (i % columns + 1) * 2000;
        const std::size_t y = (i / columns + 1) * 2000;
        out << "- " << cell.gate_name << ' ' << cell.scan_cell << " + PLACED ( " << x << ' ' << y
            << " ) N ;\n";
    }
    out << "END COMPONENTS\n";

    std::vector<std::string> nets;
    for (std::size_t c = 0; c < chains.size(); ++c) {
        const std::vector<const InsertedScanCell*>& chain = chains[c];
        if (chain.empty()) {
            continue;
        }
        const ChainSummary& summary = result.report.chains[c];
        const InsertedScanCell* first_cell = chain.back();
        const InsertedScanCell* last_cell = chain.front();
        const std::string si_pin =
            first_cell->scan_data_pin.empty() ? "SI" : first_cell->scan_data_pin;
        const std::string se_pin =
            first_cell->scan_enable_pin.empty() ? "SE" : first_cell->scan_enable_pin;
        const std::string q_pin = first_cell->scan_out_pin.empty() ? "Q" : first_cell->scan_out_pin;

        // Scan-in net: PIN -> cell nearest scan-in.
        {
            std::ostringstream net;
            net << "- " << summary.scan_in << " ( PIN " << summary.scan_in << " ) ( "
                << last_cell->gate_name << ' ' << si_pin << " ) ;";
            nets.push_back(net.str());
        }
        // Inter-cell nets follow the map bit order: higher bit drives lower bit.
        for (std::size_t i = chain.size(); i > 1; --i) {
            const InsertedScanCell* driver = chain[i - 1];
            const InsertedScanCell* load = chain[i - 2];
            std::ostringstream net;
            net << "- " << summary.name << "_" << (i - 1) << " ( " << driver->gate_name << ' '
                << q_pin << " ) ( " << load->gate_name << ' ' << si_pin << " ) ;";
            nets.push_back(net.str());
        }
        // Scan-out net: cell nearest scan-out -> PIN.
        {
            std::ostringstream net;
            net << "- " << summary.scan_out << " ( " << first_cell->gate_name << ' ' << q_pin
                << " ) ( PIN " << summary.scan_out << " ) ;";
            nets.push_back(net.str());
        }
    }
    // Scan enable net: PIN -> every scan cell's scan-enable pin.
    {
        std::ostringstream net;
        net << "- " << result.report.scan_enable << " ( PIN " << result.report.scan_enable << " )";
        for (const InsertedScanCell& cell : result.cells) {
            net << " ( " << cell.gate_name << ' '
                << (cell.scan_enable_pin.empty() ? "SE" : cell.scan_enable_pin) << " )";
        }
        net << " ;";
        nets.push_back(net.str());
    }
    out << "NETS " << nets.size() << " ;\n";
    for (const std::string& net : nets) {
        out << net << '\n';
    }
    out << "END NETS\n";
    out << "END DESIGN\n";
    return out.str();
}

}  // namespace gmax::dft
