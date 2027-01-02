#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/db/design.h"

namespace gmax::bscan {

// WP-501: IEEE 1149.1 boundary-scan cells, the package/pad map intake and the
// boundary-scan register (BSR) map. The map is a deterministic description: cell
// 0 is nearest TDO, cells are ordered by package pin, and every functional top
// port owns exactly one cell.

inline constexpr std::string_view kTapTck = "tck";
inline constexpr std::string_view kTapTms = "tms";
inline constexpr std::string_view kTapTdi = "tdi";
inline constexpr std::string_view kTapTdo = "tdo";
inline constexpr std::string_view kTapTrstN = "trst_n";

enum class CellType : std::uint8_t { BC_1, BC_2, BC_3, BC_4, BC_5, BC_6, BC_7 };

std::string_view cell_type_name(CellType type);
bool parse_cell_type(std::string_view text, CellType& out);
bool cell_has_update(CellType type);
bool cell_can_drive(CellType type);
bool cell_can_control(CellType type);
bool cell_type_allowed(CellType type, std::string_view direction);

enum class PinDirection : std::uint8_t { Input, Output, Bidir };

std::string_view pin_direction_name(PinDirection direction);
std::string_view pin_direction_bsdl(PinDirection direction);
bool parse_pin_direction(std::string_view text, PinDirection& out);

// TAP port names are fixed; the package map only gives their package pin names.
// `trst_n` is optional and is used only when the design top has that input.
struct TapPinMap {
    std::string tck = "TCK";
    std::string tms = "TMS";
    std::string tdi = "TDI";
    std::string tdo = "TDO";
    std::string trst_n = "TRST_N";

    friend bool operator==(const TapPinMap&, const TapPinMap&) = default;
};

struct PackagePin {
    std::string pin;
    std::string port;
    PinDirection direction = PinDirection::Input;
    // Default cell is applied by insert_bsr (input BC_4, output BC_1, bidir
    // BC_7). `explicit_cell` records that the map named the cell type.
    CellType cell = CellType::BC_4;
    bool explicit_cell = false;
    // Optional control port for a three-state output or a bidirectional pin.
    std::string control;

    friend bool operator==(const PackagePin&, const PackagePin&) = default;
};

struct PackageMap {
    std::string package;
    TapPinMap tap;
    std::vector<PackagePin> pins;

    friend bool operator==(const PackageMap&, const PackageMap&) = default;
};

struct PackageReadResult {
    bool ok = false;
    PackageMap map;
    std::vector<std::string> errors;
};

// Package map document:
//   {
//     "package": "qfp64",
//     "tap": {"tck": "TCK", "tms": "TMS", "tdi": "TDI", "tdo": "TDO",
//             "trst_n": "TRST_N"},
//     "pins": [
//       {"pin": "1", "port": "a", "direction": "input"},
//       {"pin": "2", "port": "y", "direction": "output", "control": "oe"},
//       {"pin": "3", "port": "io", "direction": "bidir", "cell": "BC_7",
//        "control": "oe"}
//     ]
//   }
PackageReadResult read_package_map(std::string_view text);
PackageReadResult read_package_map_file(const std::string& path);

struct BoundaryCell {
    std::uint32_t index = 0;  // 0 is nearest TDO
    std::string pin;
    std::string port;
    PinDirection direction = PinDirection::Input;
    CellType cell = CellType::BC_1;
    std::string control_port;
    std::int32_t control_index = -1;
    bool is_control = false;

    friend bool operator==(const BoundaryCell&, const BoundaryCell&) = default;
};

struct BoundaryScan {
    std::string package;
    std::vector<BoundaryCell> cells;

    friend bool operator==(const BoundaryScan&, const BoundaryScan&) = default;
};

struct BsrResult {
    bool ok = false;
    std::vector<std::string> errors;
    BoundaryScan bsr;
};

// Builds the BSR map from the top module and the package map. Every functional
// top port must have one pin, no pin may name an unknown port, a TAP port may
// not own a boundary cell, and output/bidir cells with a control must name an
// input port whose cell can act as a control cell. Cells are ordered by package
// pin: numeric pins ascending numerically, then non-numeric pins lexically.
BsrResult insert_bsr(const db::Design& design, const PackageMap& package);

// Canonical payload and CRC32, used for the BSR map identity and the generated
// vector/BSDL provenance.
std::string bsr_payload(const BoundaryScan& bsr);
std::uint32_t bsr_hash(const BoundaryScan& bsr);
std::string bsr_json(const BoundaryScan& bsr);
std::string bsr_report_json(const BsrResult& result, const PackageMap& package);

}  // namespace gmax::bscan
