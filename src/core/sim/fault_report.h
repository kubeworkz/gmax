#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/db/flat.h"
#include "core/db/string_table.h"
#include "core/pattern/ir.h"
#include "core/pattern/pattern.h"
#include "core/sim/fault.h"

namespace gmax::sim {

// Independent fault simulation over a recorded pattern set. The simulator
// ignores the ATPG coverage annotations (`covers`) and grades every collapsed
// fault against every recorded pattern with the scalar fault simulator.

struct PatternFaultResult {
    std::uint32_t index = 0;
    db::NetId net = db::kInvalidId;
    bool stuck_one = false;
    bool detected = false;
    std::uint32_t first_pattern = db::kInvalidId;
    std::string status;
    // Empty for stuck-at faults; "slow-to-rise" or "slow-to-fall" for
    // transition faults.
    std::string kind;
};

struct UncoveredFault {
    std::uint32_t index = 0;
    db::NetId net = db::kInvalidId;
    std::string name;
    bool stuck_one = false;
    std::string reason;
    std::string kind;
};

struct FaultSimulationReport {
    std::string design;
    std::string fault_model = "stuck-at";
    std::size_t pattern_count = 0;
    std::size_t total_faults = 0;
    std::size_t detected_faults = 0;
    std::size_t undetected_faults = 0;
    std::size_t masked_faults = 0;
    std::vector<PatternFaultResult> faults;
    std::vector<UncoveredFault> uncovered;
};

// For each pattern in order, seeds the primary inputs and PPI values the
// pattern records, evaluates the good machine, and runs simulate_scalar on the
// faults not yet detected with the pattern's unmasked observation nets. A
// pattern's masked observations are excluded from the comparison set. The
// first pattern index that detects a fault is recorded (zero based).
//
// `collapsed_faults` is the collapsed fault list the pattern ids index. When
// `reasons` is non-empty it gives one reason per collapsed fault for an
// uncovered fault (for example "untestable", "aborted" or "masked"); otherwise
// the reason is "not detected".
FaultSimulationReport simulate_patterns(const db::FlatNetlist& netlist,
                                        const db::StringTable& strings,
                                        std::span<const db::NetId> observables,
                                        const pattern::PatternSet& patterns,
                                        std::span<const Fault> collapsed_faults,
                                        std::span<const std::string> reasons = {});

// One transition-delay fault for independent pattern simulation: slow-to-rise
// expects a good launch 0 and capture 1 and holds 0 when faulty; slow-to-fall
// expects launch 1 and capture 0 and holds 1 when faulty.
struct TransitionFaultSpec {
    db::NetId net = db::kInvalidId;
    bool slow_to_fall = false;
};

// Independent two-frame simulation over the exported transition pattern IR. It
// ignores the ATPG fault annotations and evaluates each pattern's launch and
// capture cycles itself. A fault is detected only when the launch cycle places
// the fault's launch value on its net, the capture cycle places the opposite
// value there, and forcing the faulty capture machine to the launch value makes
// a known difference at an observable. Each fault records its transition kind
// so uncovered_faults_text prints slow-to-rise and slow-to-fall distinctly.
FaultSimulationReport simulate_transition_patterns(const db::FlatNetlist& netlist,
                                                   const db::StringTable& strings,
                                                   std::span<const db::NetId> observables,
                                                   const pattern::PatternIr& patterns,
                                                   std::span<const TransitionFaultSpec> faults,
                                                   std::span<const std::string> reasons = {});

// Deterministic JSON report, schema gmax-faultsim-1.
std::string fault_simulation_json(const FaultSimulationReport& report);

// One line per uncovered fault: "<index> <net> <name> <sa0|sa1> <reason>".
std::string uncovered_faults_text(const FaultSimulationReport& report);

}  // namespace gmax::sim
