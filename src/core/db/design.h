#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/db/ids.h"

namespace gmax::db {

// One primitive inside a module (architecture 6.2). Nets are named, not
// numbered, at this level: numbering is a property of the flattened view.
struct Gate {
    GateType type = GateType::Buf;
    std::string name;
    std::vector<std::string> fanins;
    std::string out;
    std::uint32_t lib_cell = kInvalidId;

    // Sequential controls (architecture 6.2). enable holds the output while it
    // is low; async_clear and async_preset force the output to 0 or 1 without a
    // clock edge. All are normalized to active high during liberty import, so
    // the polarity of the library pin never reaches ATPG. Empty means the gate
    // has no such control. Each also appears in fanins, which keeps reachability
    // and levelization from missing the control; these fields say which role it
    // has. enable is set only on a DFF: a DLAT's transparency control is its
    // second fanin. A DFF's fanins are data, clock, enable, clear, preset and a
    // DLAT's are data, enable, clear, preset, each control only when present;
    // consumers should read these fields rather than infer roles from positions.
    std::string enable;
    std::string async_clear;
    std::string async_preset;

    // A DFF's capturing edge. Falling means clocked_on named the complement of
    // its clock pin; the net itself is stored unchanged, so no inverter is added
    // to the clock tree. A DLAT is level-sensitive and leaves this at Rising.
    ClockEdge clock_edge = ClockEdge::Rising;

    friend bool operator==(const Gate&, const Gate&) = default;
};

// Design -> Module -> Instance -> Port/Net (architecture 6.1). The module keeps
// declaration order; the writer sorts modules by name before serializing.
struct Module {
    std::string name;
    std::vector<std::string> inputs;
    std::vector<std::string> outputs;
    std::vector<Gate> gates;
    // WP-515 bus metadata: a port whose logical width is above one bit. The
    // scalar primitive net list still names the port as one net (bit 0 in the
    // scalar memory model); this map records the intended bus width for tools
    // that build or expand bus-aware logic and is stored as .dfdb minor 1.9.
    std::map<std::string, std::uint32_t> port_widths;

    friend bool operator==(const Module&, const Module&) = default;
};

// Connections are keyed by port name in a std::map, so sorted-key serialization
// (architecture 6.6) holds by construction rather than by remembering to sort.
struct Instance {
    std::string path;  // relative to top, e.g. "u03"
    std::string module;
    std::map<std::string, std::string> connections;

    friend bool operator==(const Instance&, const Instance&) = default;
};

struct Design {
    std::string top;
    std::vector<Module> modules;
    std::vector<Instance> instances;

    friend bool operator==(const Design&, const Design&) = default;
};

// WP-501: one inserted boundary-scan cell. `gate` names the BoundaryCell gate in
// the top module; `index` is the BSR position (0 nearest TDO).
struct BoundaryCellRecord {
    std::uint32_t index = 0;
    std::string gate;
    std::string pin;
    std::string port;
    std::string direction;  // input, output or bidir
    std::string cell_type;  // BC_1..BC_7
    std::string control_port;
    std::int32_t control_index = -1;
    bool is_control = false;

    friend bool operator==(const BoundaryCellRecord&, const BoundaryCellRecord&) = default;
};

// Inserted boundary register metadata stored with the design (`.dfdb` minor
// 1.8 when cells are present). `package` is the package map name.
struct BoundaryNetlist {
    std::string package;
    std::vector<BoundaryCellRecord> cells;

    friend bool operator==(const BoundaryNetlist&, const BoundaryNetlist&) = default;
};

const Module* find_module(const Design& design, std::string_view name);

}  // namespace gmax::db
