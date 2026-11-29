#include "core/dft/scan_map.h"

#include <string>
#include <string_view>
#include <utility>

#include "core/db/crc32.h"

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

}  // namespace gmax::scan
