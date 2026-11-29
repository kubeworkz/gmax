#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/db/flat.h"
#include "core/db/ids.h"
#include "core/db/status.h"
#include "core/db/string_table.h"
#include "core/frontend/diagnostics.h"

namespace gmax::scan {

// WP-104 section 3.1: the chain map a stitched design produces and the frame
// model consumes. WP-102 owns the real map; until it lands, derive_chain_map
// describes what the netlist already contains so the frame path has an input.
//
// The map is a description, not a rewrite: it adds no net and no id, so a fault
// list built before it stays valid, and nothing here is written back to the
// database.
struct ScanChain {
    // Diagnostic label. Empty for a derived chain, which has no physical identity.
    std::string name;
    // Bit order, bit 0 first: `cells[0]` sits nearest the scan-out pin, so its
    // captured value leaves the chain first and its load value enters last.
    std::vector<db::GateId> cells;
    // Scan pins by name, because a pin is not a net the flattened netlist holds.
    // Empty when the map is derived and nothing is stitched.
    std::string scan_in;
    std::string scan_out;

    friend bool operator==(const ScanChain&, const ScanChain&) = default;
};

struct ChainMap {
    // Chain order is part of the map: the load frame visits chains in this order
    // and the unload list follows it, so two maps that differ only in chain order
    // are different maps.
    std::vector<ScanChain> chains;
    // The scan-enable net, empty when unresolved (always, for a derived map).
    std::string scan_enable;
    // True when derive_chain_map built this map: no cell is physically loadable,
    // the map is not a chain assignment, and a run records the provenance so no
    // output is ambiguous about which map produced it.
    bool derived = false;

    friend bool operator==(const ChainMap&, const ChainMap&) = default;
};

// The fallback map of WP-104 section 3.1: one unnamed chain holding every
// GateType::ScanCell in netlist gate order, bit order equal to that order, no
// scan-in or scan-out pin and no scan-enable. It is deterministic by
// construction, because gate order is, and it is not a physical chain: callers
// must keep `derived` set and must never write it out as one.
//
// A design with no scan cell yields no chains at all, and the map still reports
// `derived: true`, so an empty map and "no map" stay distinguishable.
ChainMap derive_chain_map(const db::FlatNetlist& flat);

// One mapped cell's frame roles (WP-104 section 3.2): Q is the pseudo-primary
// input the load frame drives or the previous capture produced, and D is the
// pseudo-primary output the capture frame observes. Both nets already exist in
// the netlist -- Q is `out_net[cell]` and D is the cell's first fanin, the slot
// the clock's neighbour has always been -- so the view names ids, not new nets.
struct ScanCellView {
    db::GateId cell = db::kInvalidId;
    db::NetId q_net = db::kInvalidId;
    db::NetId d_net = db::kInvalidId;
    db::NetId clock_net = db::kInvalidId;
    // Chain index and bit position in the map, so a frame can place the cell
    // without searching and a compare can follow bit order.
    std::uint32_t chain = 0;
    std::uint32_t bit = 0;

    friend bool operator==(const ScanCellView&, const ScanCellView&) = default;
};

struct ScanView {
    // Chain order, then bit order within each chain.
    std::vector<ScanCellView> cells;
    // Copied from the map: true when the view describes the fallback map rather
    // than a stitched one.
    bool derived = false;

    friend bool operator==(const ScanView&, const ScanView&) = default;
};

// Builds the PPI/PPO view over `map`. A cell the map does not name is absent, so
// an unmapped Dff or Dlat stays an ordinary sequential element: it is not a
// pseudo-primary input and its D input is not an observation.
//
// A map the netlist cannot satisfy is refused rather than trimmed, because
// silently dropping a cell would make a partial map look complete: a cell id the
// netlist does not have, a gate that is not a scan cell, a cell named twice, or a
// cell without a data and clock fanin and an output net. On failure `out` is left
// unspecified and must not be used.
db::Status build_scan_view(const ChainMap& map, const db::FlatNetlist& flat, ScanView& out);

// The canonical payload the map's run-input hash is computed over: the
// scan-enable, then each chain's name, scan pins and cells in bit order. The
// `derived` flag is provenance rather than map, so it is excluded and the
// manifest records it beside the hash; two runs with the same chains therefore
// share one hash whether the map was stitched or derived, which is the same rule
// the capture payload follows for its own flag.
std::string canonical_chain_map_payload(const ChainMap& map);

// CRC32 of the canonical payload, printed as eight hex digits like the other
// run-input hashes. A map is an input to grading once the observation set depends
// on it, so a run records which map produced its coverage.
std::uint32_t chain_map_hash(const ChainMap& map);

// WP-104 slice 4's provisional `--scan-map` document, the one intake surface the
// set predicate needs to be testable: the plan's boundary case, a scan-labelled
// cell that is in no chain, cannot be said through a derived map.
//
//   {
//     "scan_enable": "se",
//     "chains": [
//       {"name": "chain0", "scan_in": "si", "scan_out": "so",
//        "cells": ["n_a0", "n_a1"]}
//     ]
//   }
//
// A cell is named by the net it drives, because the flattened netlist keeps no
// per-gate name: `n_a0` is the Q net of the scan cell it identifies. `chains` is
// ordered and each chain's `cells` is in bit order, bit 0 first, exactly as the
// model's `ScanChain` reads it. `name`, `scan_in`, `scan_out` and `scan_enable`
// are optional and empty when absent. Unknown keys are ignored, so a newer
// document does not fail an older reader, and nothing is written back to a
// `.dfdb` -- the document is a description, not an edit.
//
// This is a test surface, not an interface: WP-102 owns the real map, and when it
// lands this adapter is replaced rather than extended.
struct ChainMapReadResult {
    // False when any error diagnostic was raised. `map` is unspecified then and
    // must not be used.
    bool ok = false;
    ChainMap map;
    std::vector<frontend::Diagnostic> diagnostics;
};

// Reads one map document against the design it describes. A cell the document
// names that the design does not have, a net no scan cell drives, or a cell named
// twice is refused rather than dropped, so a partial map cannot pass as a whole
// one. `source` names the file in diagnostics and defaults to a placeholder for
// tests.
ChainMapReadResult read_chain_map(std::string_view text, const db::FlatNetlist& flat,
                                  const db::StringTable& strings,
                                  std::string_view source = "<scan-map>");

// Reads one map document from `path`. A file that cannot be opened is a
// diagnostic like any other, so the caller reports I/O and syntax the same way.
ChainMapReadResult read_chain_map_file(const std::string& path, const db::FlatNetlist& flat,
                                       const db::StringTable& strings);

}  // namespace gmax::scan
