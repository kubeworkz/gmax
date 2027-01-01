#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/bscan/cells.h"
#include "core/bscan/tap.h"
#include "core/pattern/ir.h"
#include "core/sim/logic.h"

namespace gmax::bscan {

// WP-504 and WP-506: EXTEST interconnect and SAMPLE/PRELOAD vectors over the
// existing pattern IR, a deterministic WGL subset, and a board simulator that
// checks every injected open and short against the generated vectors.

struct BoardNet {
    std::string name;
    std::string driver;
    std::vector<std::string> receivers;
};

enum class BoardFaultKind : std::uint8_t { Open, Short };

std::string_view board_fault_kind_name(BoardFaultKind kind);

struct BoardFault {
    std::string name;
    BoardFaultKind kind = BoardFaultKind::Open;
    std::string pin;                // open: the disconnected receiver pin
    std::vector<std::string> pins;  // short: two pins on different nets
};

struct BoardModel {
    std::string name;
    std::vector<BoardNet> nets;
    std::vector<BoardFault> faults;
};

struct BoardReadResult {
    bool ok = false;
    BoardModel board;
    std::vector<std::string> errors;
};

// Board model document:
//   {
//     "board": "demo",
//     "nets": [
//       {"name": "n1", "driver": "1", "receivers": ["2"]},
//       {"name": "n2", "driver": "3", "receivers": ["4"]}
//     ],
//     "faults": [
//       {"name": "open_rx", "kind": "open", "pin": "2"},
//       {"name": "short_1_3", "kind": "short", "pins": ["1", "3"]}
//     ]
//   }
BoardReadResult read_board_model(std::string_view text);
BoardReadResult read_board_model_file(const std::string& path);

struct BoardSimulation {
    bool ok = false;
    std::vector<std::string> errors;
    // Captured pin value aligned to the BSR cell order.
    std::vector<sim::Logic4> captured;
};

// Simulates one vector over the board model. `pin_drive` is aligned to the BSR
// cell order; a driver pin must hold 0 or 1, a receiver pin may be X. An open
// receiver sees the pull-down value 0; a short between two nets with different
// driven values produces X on both nets.
BoardSimulation simulate_board(const BoundaryScan& bsr, const BoardModel& board,
                               const std::vector<sim::Logic4>& pin_drive,
                               const BoardFault* fault = nullptr);

struct BscanVectorResult {
    bool ok = false;
    std::vector<std::string> errors;
    pattern::PatternIr ir;
    std::size_t extest_patterns = 0;
    std::size_t sample_patterns = 0;
    std::size_t detected_faults = 0;
};

BscanVectorResult generate_bscan_vectors(const BoundaryScan& bsr, const BoardModel& board,
                                         const TapConfig& tap);

// Deterministic WGL subset for boundary-scan vectors. The full WGL writer is
// WP-215; this subset carries the same signal map, drive and compare vectors.
std::string write_bscan_wgl(const pattern::PatternIr& ir, const std::string& module_name);

}  // namespace gmax::bscan
