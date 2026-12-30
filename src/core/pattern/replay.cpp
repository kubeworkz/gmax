#include "core/pattern/replay.h"

#include <cstddef>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/db/ids.h"
#include "core/sim/fault.h"
#include "core/sim/logic.h"

namespace gmax::pattern {
namespace {

using db::NetId;
using db::StringTable;

NetId net_named(const db::FlatNetlist& netlist, const StringTable& strings,
                const std::string& name) {
    for (NetId net = 0; net < netlist.net_count(); ++net) {
        if (strings.at(netlist.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

ReplayResult invalid(std::string detail) { return {ReplayStatus::Invalid, std::move(detail)}; }

}  // namespace

ReplayResult replay_pattern(const db::FlatNetlist& netlist, const StringTable& strings,
                            const Pattern& pattern) {
    if (pattern.fault.net >= netlist.net_count()) {
        return invalid("the pattern's fault net is outside the netlist");
    }

    std::vector<sim::Logic4> values(netlist.net_count(), sim::Logic4::X);
    for (const PatternDrive& drive : pattern.drive) {
        const NetId net = net_named(netlist, strings, drive.name);
        if (net == db::kInvalidId) {
            return invalid("the drive names '" + drive.name + "', which the design does not have");
        }
        if (drive.value == sim::Logic4::Z) {
            return invalid("the drive gives '" + drive.name + "' the unsupported value Z");
        }
        if (drive.value != sim::Logic4::X) {
            values[net] = drive.value;
        }
    }
    // The PPI seeds are the load frame's bits: they replace the unknown state a
    // state element's Q otherwise holds before the good machine is evaluated.
    for (const PatternPpi& seed : pattern.ppi) {
        const NetId net = net_named(netlist, strings, seed.name);
        if (net == db::kInvalidId) {
            return invalid("the PPI seed names '" + seed.name +
                           "', which the design does not have");
        }
        if (seed.value == sim::Logic4::Z) {
            return invalid("the PPI seed gives '" + seed.name + "' the unsupported value Z");
        }
        if (seed.value != sim::Logic4::X) {
            values[net] = seed.value;
        }
    }

    std::vector<NetId> observables;
    std::vector<std::size_t> compared;
    for (std::size_t index = 0; index < pattern.observations.size(); ++index) {
        const PatternObservation& observation = pattern.observations[index];
        if (observation.masked_cycle != kNoMaskCycle) {
            continue;
        }
        const NetId net = net_named(netlist, strings, observation.name);
        if (net == db::kInvalidId) {
            return invalid("the observation names '" + observation.name +
                           "', which the design does not have");
        }
        observables.push_back(net);
        compared.push_back(index);
    }
    if (observables.empty()) {
        return invalid("the pattern leaves no unmasked observation to compare");
    }

    const db::Status evaluated = sim::evaluate(netlist, values);
    if (!evaluated.ok()) {
        return invalid("the design does not evaluate: " + evaluated.message());
    }

    // Any unmasked observation the drive leaves unknown is a comparison the
    // pattern cannot make. That is exactly the value a state seed supplies, so the
    // status names it rather than calling the pattern undetected -- including when
    // the fault itself sits on primary-input logic and only the observation is
    // behind a state element.
    for (std::size_t position = 0; position < compared.size(); ++position) {
        const PatternObservation& observation = pattern.observations[compared[position]];
        if (!sim::logic4_known(values[observables[position]])) {
            return {ReplayStatus::NeedsStateSeeding,
                    "the drive leaves observation '" + observation.name +
                        "' unknown; this pattern needs a state seed"};
        }
    }

    sim::Fault fault;
    fault.net = pattern.fault.net;
    fault.stuck = pattern.fault.stuck;
    sim::FaultResult outcome;
    const db::Status simulated =
        sim::simulate_scalar(netlist, values, observables, std::span<const sim::Fault>(&fault, 1),
                             std::span<sim::FaultResult>(&outcome, 1));
    if (!simulated.ok()) {
        return invalid("the fault does not simulate: " + simulated.message());
    }

    if (outcome.state != sim::FaultState::Detected) {
        return {ReplayStatus::Undetected,
                "the drive does not distinguish the fault at any unmasked observation"};
    }

    // Detection is not enough: an unmasked observation the record compares must
    // agree with the good machine, or the pattern and the design have drifted.
    for (std::size_t index = 0; index < observables.size(); ++index) {
        const PatternObservation& observation = pattern.observations[compared[index]];
        if (!sim::logic4_known(observation.expected)) {
            return {ReplayStatus::Undetected,
                    "unmasked observation '" + observation.name + "' has no expected value"};
        }
        if (values[observables[index]] != observation.expected) {
            return {ReplayStatus::Undetected, "expected value at '" + observation.name +
                                                  "' does not match the driven good machine"};
        }
    }
    return {ReplayStatus::Detected, {}};
}

}  // namespace gmax::pattern
