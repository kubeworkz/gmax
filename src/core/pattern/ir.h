#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/sim/logic.h"

namespace gmax::pattern {

// WP-106: ADR-010's canonical pattern IR. It holds architecture 12.1's six parts:
// the signal map, timing sets, cycles, scan frames, expected values with per-cycle
// masks and the pattern annotations. No writer-specific field lives here; STIL is
// a thin writer and reader over this type.
//
// All vectors inside a cycle are aligned to `PatternIr::signals` (design order),
// and all vectors inside a scan frame are aligned to that frame's `bits` list.
// The types are normalized by construction, so structural equality is the
// defaulted operator== over each field.

enum class SignalDirection : std::uint8_t { Input, Output, Inout };

std::string_view signal_direction_name(SignalDirection direction);

// The physical pin mapping is explicit and versioned (architecture 12.4). The
// `logical-1` map assigns each logical signal to a pin with the same name; a
// later pin map changes `pin` and the version together.
inline constexpr std::string_view kPinMapVersion = "logical-1";

struct Signal {
    std::string name;  // logical name
    SignalDirection direction = SignalDirection::Input;
    std::string pin;  // physical pin; "logical-1" uses the logical name

    friend bool operator==(const Signal&, const Signal&) = default;
};

// One timing set is one waveform table. Times are in the writer's time unit;
// `clocks` are the clock pulses the capture group declares, bytewise sorted (the
// capture procedure already sorts them).
struct TimingSet {
    std::string name;
    double period = 0.0;
    double rise = 0.0;  // drive edge
    double fall = 0.0;
    double strobe = 0.0;  // capture strobe edge inside the cycle
    std::vector<std::string> clocks;

    friend bool operator==(const TimingSet&, const TimingSet&) = default;
};

// One scan chain: the pins and the cells in bit order (bit 0 nearest scan-out,
// matching scan::ScanChain). The cells are named by the net that drives them,
// which is how the scan map names them.
struct ScanChain {
    std::string name;
    std::string scan_in;
    std::string scan_out;
    std::vector<std::string> cells;

    friend bool operator==(const ScanChain&, const ScanChain&) = default;
};

// No group outside a capture frame. `db::kInvalidId` is not used here because
// the pattern module does not depend on the database headers.
inline constexpr std::uint32_t kNoFrameGroup = 0xFFFFFFFFu;

// One tester cycle. `drive` and `expected` are Logic4 with X as a don't-care and
// Z as high-impedance; X is never a substituted 0 or 1 (architecture 12.4).
// `compare` marks an output point compared at the strobe, `mask` marks a
// comparison the mask turns into X, and `high_z` flags a preserved or masked
// high-impedance point.
struct Cycle {
    std::string timing_set;
    // Group index inside the capture cycle, or `kNoFrameGroup` when the cycle
    // has no group.
    std::uint32_t group = kNoFrameGroup;
    std::vector<sim::Logic4> drive;
    std::vector<sim::Logic4> expected;
    std::vector<std::uint8_t> compare;
    std::vector<std::uint8_t> mask;
    std::vector<std::uint8_t> high_z;

    friend bool operator==(const Cycle&, const Cycle&) = default;
};

enum class FramePhase : std::uint8_t { Load, Capture, Unload, Compare };

std::string_view frame_phase_name(FramePhase phase);

// One scan frame of a pattern. `bits` is the chain order then bit order (each
// chain padded to the longest, as scan::ScanFrame lists it): load frames list
// the PPI nets shifted in, unload frames the PPO nets shifted out, and capture
// frames the observed D nets. An empty name in an unload frame is a padding
// bit. `values` and `mask` are aligned to `bits`; a value the record cannot
// supply is X, never an invented 0 or 1.
struct ScanFrame {
    FramePhase phase = FramePhase::Load;
    std::uint32_t cycle = 0;
    std::uint32_t group = kNoFrameGroup;
    std::vector<std::string> pulses;
    std::vector<std::string> bits;
    std::vector<sim::Logic4> values;
    std::vector<std::uint8_t> mask;

    friend bool operator==(const ScanFrame&, const ScanFrame&) = default;
};

// One detected fault, as the annotations name it.
struct FaultRef {
    std::string name;
    std::uint8_t stuck = 0;  // 0 for stuck-at-0, 1 for stuck-at-1

    friend bool operator==(const FaultRef&, const FaultRef&) = default;
};

// One pattern: annotations, its cycles and its frame sequence.
struct IrPattern {
    std::uint32_t id = 0;
    // Coverage contribution: the number of faults this pattern detects, and the
    // detected faults themselves (ADR-010 rule 2).
    std::vector<FaultRef> detects;
    std::uint32_t coverage = 0;
    std::vector<Cycle> cycles;
    std::vector<ScanFrame> frames;

    friend bool operator==(const IrPattern&, const IrPattern&) = default;
};

struct PatternIr {
    // Version of the physical pin map; signals name their pins under this map
    // (architecture 12.4).
    std::string pin_map = std::string(kPinMapVersion);
    std::vector<Signal> signals;
    std::vector<TimingSet> timing_sets;
    std::vector<ScanChain> scan_chains;
    // The capture identity the patterns were computed under: the procedure hash
    // and the masked domains (ADR-013 section 2), matching the run's report.
    std::string capture_hash;
    std::vector<std::string> masked_domains;
    std::vector<IrPattern> patterns;

    friend bool operator==(const PatternIr&, const PatternIr&) = default;
};

// True when every cycle's vectors and every frame's values align with their
// signal and bit lists. An IR that fails this is not canonical and is refused
// before it is hashed or written.
bool valid_ir(const PatternIr& ir, std::string& reason);

// The canonical payload the pattern hash is computed over: every normalized
// field in the fixed order of ADR-010 rule 4 (signal map, timing sets, scan
// chains, capture identity, patterns with cycles and frames). Length-prefixed
// names keep the encoding unambiguous.
std::string canonical_payload(const PatternIr& ir);

// CRC32 of the canonical payload, eight hex digits like the run's other hashes.
std::uint32_t canonical_hash(const PatternIr& ir);

// Stable JSON for the reader's command surface and tests: the whole IR plus its
// canonical hash. Hand-built with fixed key order, like the other reports.
std::string ir_json(const PatternIr& ir);

}  // namespace gmax::pattern
