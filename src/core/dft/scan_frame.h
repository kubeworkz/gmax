#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/db/ids.h"
#include "core/dft/capture.h"
#include "core/dft/scan_map.h"

namespace gmax::scan {

// WP-104 section 3.3: a pattern is a sequence of frames around one capture
// event, not one combinational frame. This header is the model only. Nothing in
// the shell builds frames yet, so no run's result moves; the frames become an
// input of grading in the next slice.
//
// The model is derived, not stored: a frame is computed from the capture
// procedure, the PPI/PPO view and the mask the procedure declares, so two runs
// with the same design, map and procedure describe the same frames.

enum class FramePhase : std::uint8_t {
    // Shift the PPI values in with the scan enable asserted. One load serves a
    // whole pattern; a sequential procedure reuses captured state instead of
    // reloading between cycles.
    Load,
    // Pulse one group of clocks with the scan enable deasserted and read the
    // combinational logic from PPIs and primary inputs.
    Capture,
    // Shift the captured PPO values out, padded to the longest chain.
    Unload,
    // Strobe the compared values. Kept apart from the unload so a single-capture
    // pattern still has an explicit compare point.
    Compare,
};

std::string_view frame_phase_name(FramePhase phase);

// Sentinels for the fields a frame does not carry: the group index outside a
// capture frame, and the chain and bit position of a primary output. They are
// `db::kInvalidId`, so a caller can test one field without caring which
// sentinel it holds.
inline constexpr std::uint32_t kNoGroup = db::kInvalidId;
inline constexpr std::uint32_t kNoPosition = db::kInvalidId;
// No cycle masks the value: it is observable.
inline constexpr std::uint32_t kNoCycle = db::kInvalidId;

// Where a capture frame's pseudo-primary input comes from (WP-104 section 3.2).
// There is no fourth case and no implicit fresh state: a PPI is loaded by the
// load frame, inherited from the previous cycle's capture, or X.
enum class PpiSeed : std::uint8_t {
    // The load frame drove this value and no earlier cycle has captured its
    // clock, so the cell still holds what the pattern shifted in.
    Loaded,
    // The previous capture frame's state, reused with no reload.
    Captured,
    // X: the mask made this domain's captured state unknown, so nothing legal
    // can seed it. Recorded as unknown rather than substituted with a value.
    Unknown,
};

std::string_view ppi_seed_name(PpiSeed seed);

// One pseudo-primary input of a frame, in view order (chain, then bit).
struct FramePpi {
    db::GateId cell = db::kInvalidId;
    db::NetId q_net = db::kInvalidId;
    PpiSeed seed = PpiSeed::Unknown;

    friend bool operator==(const FramePpi&, const FramePpi&) = default;
};

// One value a frame compares, with the place it is compared.
//
// A capture-frame observation is the D net of a scan cell the group captures: its
// `chain` and `bit` say where the value leaves the chain afterwards, and the
// unload frame repeats the same net at that position. An unload-frame observation
// with an invalid `net` is a padding bit -- a short chain's tail, which compares
// as X and never counts as an observation.
struct FrameObservation {
    db::NetId net = db::kInvalidId;
    std::uint32_t chain = kNoPosition;
    std::uint32_t bit = kNoPosition;
    // The cycle whose declared mask covers this value, or `kNoCycle` when it is
    // observable. On an unload position a set value means the chain compares X
    // there; on a capture observation it records that the domain is masked without
    // removing the observation, so a consumer can grade the D net and mask its
    // compare, or exclude it, but never has to guess which happened.
    std::uint32_t mask_cycle = kNoCycle;

    friend bool operator==(const FrameObservation&, const FrameObservation&) = default;
};

struct ScanFrame {
    FramePhase phase = FramePhase::Load;
    // The procedure cycle this frame serves. A load frame serves the first cycle
    // and the unload and compare frames serve the last one, because only the final
    // capture is read out.
    std::uint32_t cycle = 0;
    // Index of the group inside `cycle` for a capture frame; `kNoGroup`
    // otherwise. Groups follow edge order, so this is not the order a profile
    // wrote them in.
    std::uint32_t group = kNoGroup;
    // The clocks this frame pulses, copied from the group's timing set. Empty for
    // every phase that pulses no clock.
    std::vector<std::string> pulses;
    // PPI seeding in view order. Populated on the load and capture frames only;
    // an unload or compare frame reads captured values, not PPIs.
    std::vector<FramePpi> ppis;
    // Capture frame: the D nets this group captures, in view order. Unload frame:
    // the shift positions with their padding, in chain and bit order. Empty on
    // load and compare frames, which compare nothing.
    std::vector<FrameObservation> observations;

    friend bool operator==(const ScanFrame&, const ScanFrame&) = default;
};

// One clock the procedure names, resolved to the net the design's state elements
// sample. A procedure is name-based, because a timing set is; a frame has to know
// which cells a group's edge captures, and a cell only knows its clock net, so the
// resolution happens once here instead of in every frame. A name the caller cannot
// resolve is left out, and its cells are then captured by no frame.
struct FrameClock {
    std::string name;
    db::NetId net = db::kInvalidId;

    friend bool operator==(const FrameClock&, const FrameClock&) = default;
};

// The frames one procedure describes, in time order. `derived` on the view is not
// the frames' provenance: a derived map still yields a real frame sequence,
// because the frames describe what the map says, not whether it was stitched.
//
// The sequence is: one load frame for the first cycle, then one capture frame per
// group of every cycle in edge order, then the final cycle's unload and compare
// frames. A sequential procedure therefore has one load and several captures, with
// cycle `c+1` seeded `Captured` from cycle `c`; only the final capture is unloaded.
// A masked domain declared on cycle `c` makes its cells `Unknown` from cycle `c+1`
// on, and marks its capture-frame observations with that cycle. An empty procedure
// describes no frame at all.
std::vector<ScanFrame> build_frames(const dft::CaptureProcedure& procedure, const ScanView& view,
                                    std::span<const FrameClock> clocks);

// What a graded run may observe (WP-104 section 4), derived from frames rather
// than assumed. Both lists are a function of the procedure and the map, never of
// the pattern, so two runs with the same inputs observe the same points.
//
// The mask is carried, never subtracted: a masked PPO stays in `capture` with its
// `mask_cycle` set. Dropping it here would decide silently and irreversibly that
// the capture-frame value is unusable, and the design note still asks where the
// mask lands (section 10); a consumer that excludes masked entries can do so from
// the data, and a consumer that grades the D net keeps it. Collapse and grading in
// the next slice read this one list, so the mask has to reach them.
struct FrameObservables {
    // Primary outputs and every mapped PPO, by net id, which is netlist order --
    // not chain order -- so the list does not move when a map reorders chains.
    // Duplicates are merged: a net that is both a primary output and a PPO is one
    // entry, and it is observable because a primary output is strobed in the
    // capture frame rather than shifted out, so no chain position masks it.
    //
    // For a PPO entry `chain` and `bit` are the position the value leaves the chain
    // at; for a primary output they are `kNoPosition`. `mask_cycle` is the cycle
    // whose declared mask covers the entry's domain, or `kNoCycle` when the value
    // is observable; a set value means the consumer must treat that value as X or
    // exclude it, and the recorded cycle says why.
    std::vector<FrameObservation> capture;
    // The unload shift, chain order then bit order within each chain, each chain
    // padded to the longest one. A padding position has an invalid net and compares
    // as X; it is never an observation. A masked position keeps its net and sets
    // `mask_cycle`, because the chain compares it as X but the bit position is still
    // where the value would have left.
    std::vector<FrameObservation> unload;
};

// Derives the observation lists from `frames`. `primary_outputs` is the netlist's
// primary-output list, supplied by the caller because it is a property of the
// design rather than of the map.
FrameObservables frame_observables(std::span<const ScanFrame> frames,
                                   std::span<const db::NetId> primary_outputs);

}  // namespace gmax::scan
