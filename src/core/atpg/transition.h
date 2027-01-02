#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/db/constraints.h"
#include "core/db/flat.h"
#include "core/sim/fault.h"
#include "core/sim/logic.h"

namespace gmax::atpg {

// WP-302/WP-301: transition-delay fault model and two-timeframe ATPG.
//
// A transition fault is attached to a net and is either slow-to-rise (the net
// launches 0 and fails to reach 1 by the capture edge) or slow-to-fall (the
// net launches 1 and fails to reach 0). The fault list has the same sites as
// the stuck-at list and two entries per site, slow-to-rise first.
enum class TransitionKind : std::uint8_t {
    SlowToRise,
    SlowToFall,
};

std::string_view transition_kind_name(TransitionKind kind);

struct TransitionFault {
    db::NetId net = db::kInvalidId;
    TransitionKind kind = TransitionKind::SlowToRise;

    friend bool operator==(const TransitionFault&, const TransitionFault&) = default;
};

// Two transition faults per stuck-at site, slow-to-rise then slow-to-fall, in
// ascending net order.
std::vector<TransitionFault> transition_faults(const db::FlatNetlist& netlist);

// Launch/capture clocking. LOC launches from the functional capture path and
// LOS launches from the scan load path; both use a launch edge and a capture
// edge one period apart. The names are recorded on the generated pattern.
enum class LaunchMode : std::uint8_t {
    Loc,
    Los,
};

std::string_view launch_mode_name(LaunchMode mode);

struct LaunchCapture {
    LaunchMode mode = LaunchMode::Loc;
    std::string launch_clock;
    std::string capture_clock;
    double period = 0.0;
    double launch_edge = 0.0;
    double capture_edge = 0.0;

    friend bool operator==(const LaunchCapture&, const LaunchCapture&) = default;
};

// Builds a launch/capture procedure. The launch edge is zero and the capture
// edge is one period later. An empty launch clock defaults to `clk`; an empty
// capture clock defaults to the launch clock for LOC and `clk_capture` for LOS,
// so LOS never silently reuses the launch clock name.
LaunchCapture make_launch_capture(LaunchMode mode, std::string launch_clock,
                                  std::string capture_clock, double period);

enum class TransitionStatus : std::uint8_t {
    Detected,
    Untestable,
    Aborted,
};

std::string_view transition_status_name(TransitionStatus status);

struct TransitionResult {
    TransitionStatus status = TransitionStatus::Aborted;
    // Net values with the evaluate() convention: one Logic4 per net, primary
    // inputs and seedable ScanCell PPIs seeded, all other nets X. These are the
    // good-machine launch and capture frames of the chosen satisfying model.
    std::vector<sim::Logic4> launch_values;
    std::vector<sim::Logic4> capture_values;
    std::size_t conflicts = 0;
    std::string detail;
};

// Runs two-frame SAT ATPG for one transition fault. Frame 0 is the launch
// vector, frame 1 the capture vector; launch and capture primary-input/PPI
// values are independent free variables. The good launch circuit must place
// the launch value on the fault net, the good capture circuit must place the
// opposite value there, and the faulty capture copy holds the launch value on
// the fault net. At least one observable must differ between the good and
// faulty capture frames. An UNSAT formula is Untestable; a timeout, unsupported
// stateful gate, exhausted conflict budget or failed good-machine replay is
// Aborted. Constraints are unit clauses on both frames.
TransitionResult run_transition(const db::FlatNetlist& netlist, const TransitionFault& fault,
                                std::span<const db::NetId> observables,
                                LaunchCapture procedure = {}, std::size_t max_conflicts = 1000000,
                                std::uint64_t max_time_ms = 0,
                                std::span<const db::CaseAssignment> constraints = {},
                                std::span<const db::NetId> ppi_nets = {});

}  // namespace gmax::atpg
