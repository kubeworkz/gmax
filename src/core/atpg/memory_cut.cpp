#include "core/atpg/memory_cut.h"

#include <algorithm>
#include <sstream>
#include <string>

namespace gmax::atpg {
namespace {

void add_unique(std::vector<db::NetId>& list, const db::NetId net) {
    if (net == db::kInvalidId) {
        return;
    }
    if (std::find(list.begin(), list.end(), net) == list.end()) {
        list.push_back(net);
    }
}

}  // namespace

MemoryCut find_memory_cut(const db::FlatNetlist& netlist,
                          const std::span<const db::MemoryMacro> macros) {
    MemoryCut cut;
    for (const db::MemoryMacro& macro : macros) {
        if (macro.address_bits >= 1 && macro.address_bits <= 24 && macro.data_bits >= 1) {
            const std::uint64_t words = std::uint64_t{1} << macro.address_bits;
            cut.memory_array_bits += words * macro.data_bits;
        }
    }
    for (db::GateId gate = 0; gate < netlist.gate_count(); ++gate) {
        if (netlist.type[gate] != db::GateType::Memory) {
            continue;
        }
        ++cut.memory_gates;
        add_unique(cut.read_data, netlist.out_net[gate]);
        const std::uint32_t begin = netlist.fanin_begin[gate];
        const std::uint32_t end = netlist.fanin_begin[gate + 1];
        // WP-511 macro pin order is clock, enable, write_enable, address,
        // write_data. The clock is static for ATPG; the other pins are the
        // observable virtual boundary of the macro.
        for (std::uint32_t index = begin + 1; index < end; ++index) {
            add_unique(cut.pin_observables, netlist.fanins[index]);
        }
    }
    std::sort(cut.read_data.begin(), cut.read_data.end());
    std::sort(cut.pin_observables.begin(), cut.pin_observables.end());
    return cut;
}

std::string memory_cut_json(const MemoryCut& cut) {
    std::ostringstream out;
    out << "{\"gates\":" << cut.memory_gates << ",\"read_data_ppis\":[";
    for (std::size_t index = 0; index < cut.read_data.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        out << cut.read_data[index];
    }
    out << "],\"pin_observables\":[";
    for (std::size_t index = 0; index < cut.pin_observables.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        out << cut.pin_observables[index];
    }
    out << "],\"memory_array_exclusions\":{\"reason\":\"MEMORY_ARRAY\",\"bits\":"
        << cut.memory_array_bits << "}}";
    return out.str();
}

}  // namespace gmax::atpg
