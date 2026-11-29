#include "core/dft/scan_map.h"

#include <cstddef>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/crc32.h"
#include "core/frontend/json.h"

namespace gmax::scan {

namespace {

void append(std::string& out, const std::string_view field) {
    out.append(field);
    out.push_back('\t');
}

// Names the chain in a diagnostic without claiming an identity it does not have.
std::string chain_label(const ScanChain& chain, const std::size_t index) {
    if (!chain.name.empty()) {
        return "chain '" + chain.name + "'";
    }
    return "chain #" + std::to_string(index);
}

using frontend::Diagnostic;
using frontend::DiagnosticCode;
using frontend::DiagnosticSeverity;
using frontend::JsonValue;

void add_scan_map_diagnostic(std::vector<Diagnostic>& diagnostics, const DiagnosticCode code,
                             std::string where, std::string message,
                             const std::string_view source) {
    Diagnostic diagnostic;
    diagnostic.code = code;
    diagnostic.severity = DiagnosticSeverity::Error;
    diagnostic.message = std::move(message);
    diagnostic.object = std::move(where);
    diagnostic.source.file = std::string(source);
    diagnostics.push_back(std::move(diagnostic));
}

std::string map_position(std::string base, const std::string_view key) {
    base.push_back('.');
    base.append(key);
    return base;
}

std::string map_position(std::string base, const std::size_t index) {
    base.push_back('[');
    base.append(std::to_string(index));
    base.push_back(']');
    return base;
}

// The net a name identifies, or kInvalidId. Linear like the crossing pass's
// lookup: a map document names a handful of cells, and an index would be a second
// definition of a net's identity.
db::NetId net_named(const db::FlatNetlist& flat, const db::StringTable& strings,
                    const std::string& name) {
    if (name.empty()) {
        return db::kInvalidId;
    }
    for (db::NetId net = 0; net < flat.net_count(); ++net) {
        if (strings.at(flat.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

// An optional string member. A member of the wrong kind is a syntax error, so a
// typo cannot silently read as an absent field.
void read_optional_string(const JsonValue& object, const std::string_view key,
                          const std::string& where, std::string& out,
                          std::vector<Diagnostic>& diagnostics, const std::string_view source) {
    const JsonValue* value = object.find(key);
    if (value == nullptr || value->kind == JsonValue::Kind::Null) {
        return;
    }
    if (!value->is_string()) {
        add_scan_map_diagnostic(diagnostics, DiagnosticCode::ScanMapSyntax,
                                map_position(where, key), std::string(key) + " must be a string",
                                source);
        return;
    }
    out = value->text;
}

// Reads one chain, resolving each cell name to the scan cell that drives that
// net. Every cell is checked against the design here rather than left to
// `build_scan_view`, because only the reader knows the document position that
// named it.
void read_chain(const JsonValue& value, const db::FlatNetlist& flat, const db::StringTable& strings,
                const std::string& where, std::vector<bool>& seen, ScanChain& chain,
                std::vector<Diagnostic>& diagnostics, const std::string_view source) {
    read_optional_string(value, "name", where, chain.name, diagnostics, source);
    read_optional_string(value, "scan_in", where, chain.scan_in, diagnostics, source);
    read_optional_string(value, "scan_out", where, chain.scan_out, diagnostics, source);

    const JsonValue* cells = value.find("cells");
    if (cells == nullptr || !cells->is_array()) {
        add_scan_map_diagnostic(diagnostics, DiagnosticCode::ScanMapSyntax,
                                map_position(where, "cells"), "chain needs a cells array", source);
        return;
    }
    for (std::size_t c = 0; c < cells->array.size(); ++c) {
        const JsonValue* cell_value = cells->array[c].get();
        const std::string position = map_position(map_position(where, "cells"), c);
        if (cell_value == nullptr || !cell_value->is_string()) {
            add_scan_map_diagnostic(diagnostics, DiagnosticCode::ScanMapSyntax, position,
                                    "cell must be a string", source);
            continue;
        }
        const std::string& name = cell_value->text;
        const db::NetId net = net_named(flat, strings, name);
        if (net == db::kInvalidId) {
            add_scan_map_diagnostic(diagnostics, DiagnosticCode::ScanMapInvalid, position,
                                    "net '" + name + "' is not in the design", source);
            continue;
        }
        const std::uint32_t driver = flat.driver[net];
        if (driver >= flat.gate_count() || flat.type[driver] != db::GateType::ScanCell) {
            add_scan_map_diagnostic(diagnostics, DiagnosticCode::ScanMapInvalid, position,
                                    "net '" + name + "' is not driven by a scan cell", source);
            continue;
        }
        if (seen[driver]) {
            add_scan_map_diagnostic(diagnostics, DiagnosticCode::ScanMapInvalid, position,
                                    "cell '" + name + "' is named a second time", source);
            continue;
        }
        seen[driver] = true;
        chain.cells.push_back(driver);
    }
}

}  // namespace

ChainMap derive_chain_map(const db::FlatNetlist& flat) {
    ChainMap map;
    map.derived = true;

    ScanChain chain;
    for (db::GateId gate = 0; gate < flat.gate_count(); ++gate) {
        if (flat.type[gate] == db::GateType::ScanCell) {
            chain.cells.push_back(gate);
        }
    }
    // A design without scan cells has no chain, not an empty one: the map
    // describes nothing, and the provenance flag says it was derived anyway.
    if (!chain.cells.empty()) {
        map.chains.push_back(std::move(chain));
    }
    return map;
}

db::Status build_scan_view(const ChainMap& map, const db::FlatNetlist& flat, ScanView& out) {
    ScanView view;
    view.derived = map.derived;

    std::vector<bool> seen(flat.gate_count(), false);
    for (std::size_t c = 0; c < map.chains.size(); ++c) {
        const ScanChain& chain = map.chains[c];
        const std::string where = chain_label(chain, c);
        for (std::size_t b = 0; b < chain.cells.size(); ++b) {
            const db::GateId gate = chain.cells[b];
            const std::string position = where + " bit " + std::to_string(b);
            if (gate >= flat.gate_count()) {
                return db::Status::failure(db::Error::BadPayload,
                                           position + " names a gate the netlist does not have");
            }
            if (flat.type[gate] != db::GateType::ScanCell) {
                return db::Status::failure(
                    db::Error::BadPayload,
                    position + " names gate " + std::to_string(gate) + ", which is a " +
                        std::string(db::gate_type_name(flat.type[gate])) + " not a scan cell");
            }
            if (seen[gate]) {
                return db::Status::failure(db::Error::BadPayload, position + " names gate " +
                                                                      std::to_string(gate) +
                                                                      " a second time");
            }
            const std::uint32_t begin = flat.fanin_begin[gate];
            if (begin + 1 >= flat.fanin_begin[gate + 1]) {
                return db::Status::failure(db::Error::BadPayload,
                                           position + " names gate " + std::to_string(gate) +
                                               ", which has no data and clock fanin");
            }
            const db::NetId q_net = flat.out_net[gate];
            if (q_net == db::kInvalidId) {
                return db::Status::failure(db::Error::BadPayload, position + " names gate " +
                                                                      std::to_string(gate) +
                                                                      ", which has no output net");
            }

            seen[gate] = true;
            ScanCellView cell;
            cell.cell = gate;
            cell.q_net = q_net;
            cell.d_net = flat.fanins[begin];
            cell.clock_net = flat.fanins[begin + 1];
            cell.chain = static_cast<std::uint32_t>(c);
            cell.bit = static_cast<std::uint32_t>(b);
            view.cells.push_back(cell);
        }
    }

    out = std::move(view);
    return {};
}

std::string canonical_chain_map_payload(const ChainMap& map) {
    std::string out = "gmax-scan-map-1\n";
    append(out, map.scan_enable);
    out.push_back('\n');
    append(out, std::to_string(map.chains.size()));
    out.push_back('\n');
    for (const ScanChain& chain : map.chains) {
        append(out, chain.name);
        append(out, chain.scan_in);
        append(out, chain.scan_out);
        append(out, std::to_string(chain.cells.size()));
        out.push_back('\n');
        for (const db::GateId cell : chain.cells) {
            out.append(std::to_string(cell));
            out.push_back(',');
        }
        out.push_back('\n');
    }
    return out;
}

std::uint32_t chain_map_hash(const ChainMap& map) {
    return db::crc32(canonical_chain_map_payload(map));
}

ChainMapReadResult read_chain_map(const std::string_view text, const db::FlatNetlist& flat,
                                  const db::StringTable& strings, const std::string_view source) {
    ChainMapReadResult result;
    result.map.derived = false;

    JsonValue root;
    std::string parse_error;
    if (!frontend::parse_json(text, root, parse_error)) {
        add_scan_map_diagnostic(result.diagnostics, DiagnosticCode::ScanMapSyntax, {},
                                "invalid JSON: " + parse_error, source);
        return result;
    }
    if (!root.is_object()) {
        add_scan_map_diagnostic(result.diagnostics, DiagnosticCode::ScanMapSyntax, {},
                                "scan map must be an object", source);
        return result;
    }

    read_optional_string(root, "scan_enable", {}, result.map.scan_enable, result.diagnostics,
                         source);
    const JsonValue* chains = root.find("chains");
    if (chains == nullptr || !chains->is_array()) {
        add_scan_map_diagnostic(result.diagnostics, DiagnosticCode::ScanMapSyntax, "chains",
                                "scan map needs a chains array", source);
        return result;
    }

    // One flag per gate, so a cell named once in each of two chains is still a
    // duplicate: the view would refuse it too, and the reader says so with the
    // document position instead of a gate id.
    std::vector<bool> seen(flat.gate_count(), false);
    for (std::size_t c = 0; c < chains->array.size(); ++c) {
        const JsonValue* chain_value = chains->array[c].get();
        const std::string where = map_position("chains", c);
        if (chain_value == nullptr || !chain_value->is_object()) {
            add_scan_map_diagnostic(result.diagnostics, DiagnosticCode::ScanMapSyntax, where,
                                    "chain must be an object", source);
            continue;
        }
        ScanChain chain;
        read_chain(*chain_value, flat, strings, where, seen, chain, result.diagnostics, source);
        result.map.chains.push_back(std::move(chain));
    }

    result.ok = !frontend::has_errors(result.diagnostics);
    return result;
}

ChainMapReadResult read_chain_map_file(const std::string& path, const db::FlatNetlist& flat,
                                       const db::StringTable& strings) {
    ChainMapReadResult result;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        add_scan_map_diagnostic(result.diagnostics, DiagnosticCode::IoError, {},
                                "cannot open scan map '" + path + "'", path);
        return result;
    }
    std::string text;
    char buffer[4096];
    while (file.read(buffer, static_cast<std::streamsize>(sizeof(buffer))) || file.gcount() > 0) {
        text.append(buffer, static_cast<std::size_t>(file.gcount()));
    }
    return read_chain_map(text, flat, strings, path);
}

}  // namespace gmax::scan
