#include "core/pattern/ir_build.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/design.h"
#include "core/db/flat.h"
#include "core/db/ids.h"
#include "core/db/string_table.h"

namespace gmax::pattern {

namespace {

std::string net_name(const db::DesignDb& database, const db::NetId net) {
    const db::FlatNetlist& flat = database.flat();
    if (net == db::kInvalidId || net >= flat.net_count()) {
        return {};
    }
    const db::StringId name = flat.name_id[net];
    if (name >= database.strings().size()) {
        return {};
    }
    return std::string(database.strings().at(name));
}

const PatternObservation* find_observation(const Pattern& item, const std::string_view name) {
    for (const PatternObservation& observation : item.observations) {
        if (observation.name == name) {
            return &observation;
        }
    }
    return nullptr;
}

sim::Logic4 find_drive(const Pattern& item, const std::string_view name) {
    for (const PatternDrive& drive : item.drive) {
        if (drive.name == name) {
            return drive.value;
        }
    }
    return sim::Logic4::X;
}

FramePhase ir_phase(const scan::FramePhase phase) {
    switch (phase) {
    case scan::FramePhase::Load:
        return FramePhase::Load;
    case scan::FramePhase::Capture:
        return FramePhase::Capture;
    case scan::FramePhase::Unload:
        return FramePhase::Unload;
    case scan::FramePhase::Compare:
        return FramePhase::Compare;
    }
    return FramePhase::Compare;
}

Cycle make_cycle(const Pattern& item, const std::vector<Signal>& signals,
                 const std::string& timing_set) {
    Cycle cycle;
    cycle.timing_set = timing_set;
    cycle.group = item.group;
    const std::size_t width = signals.size();
    cycle.drive.assign(width, sim::Logic4::X);
    cycle.expected.assign(width, sim::Logic4::X);
    cycle.compare.assign(width, 0);
    cycle.mask.assign(width, 0);
    cycle.high_z.assign(width, 0);
    for (std::size_t index = 0; index < width; ++index) {
        const Signal& signal = signals[index];
        if (signal.direction == SignalDirection::Input) {
            cycle.drive[index] = find_drive(item, signal.name);
            continue;
        }
        const PatternObservation* observation = find_observation(item, signal.name);
        if (observation == nullptr) {
            continue;
        }
        cycle.compare[index] = 1;
        if (observation->masked_cycle != kNoMaskCycle) {
            cycle.mask[index] = 1;
            cycle.expected[index] = sim::Logic4::X;
        } else {
            cycle.expected[index] = observation->expected;
        }
    }
    for (std::size_t index = 0; index < width; ++index) {
        if (cycle.drive[index] == sim::Logic4::Z || cycle.expected[index] == sim::Logic4::Z) {
            cycle.high_z[index] = 1;
        }
    }
    return cycle;
}

ScanFrame make_frame(const db::DesignDb& database, const Pattern& item,
                     const scan::ScanFrame& source) {
    ScanFrame frame;
    frame.phase = ir_phase(source.phase);
    frame.cycle = source.cycle;
    frame.group = source.group == scan::kNoGroup ? kNoFrameGroup : source.group;
    frame.pulses = source.pulses;
    const auto add_bit = [&frame](std::string name, const sim::Logic4 value, const bool masked) {
        frame.bits.push_back(std::move(name));
        frame.values.push_back(value);
        frame.mask.push_back(masked ? 1 : 0);
    };
    if (source.phase == scan::FramePhase::Load) {
        for (const scan::FramePpi& ppi : source.ppis) {
            const std::string name = net_name(database, ppi.q_net);
            // The load bit is the PPI value the search seeded; a pattern that
            // left the PPI unassigned, and a frame whose seed is Unknown, stay X.
            sim::Logic4 value = sim::Logic4::X;
            for (const PatternPpi& seed : item.ppi) {
                if (seed.name == name) {
                    value = seed.value;
                    break;
                }
            }
            const bool masked = ppi.seed == scan::PpiSeed::Unknown;
            add_bit(name, masked ? sim::Logic4::X : value, masked);
        }
    } else if (source.phase == scan::FramePhase::Capture) {
        for (const scan::FrameObservation& observation : source.observations) {
            const std::string name = net_name(database, observation.net);
            const PatternObservation* recorded = find_observation(item, name);
            const bool frame_masked = observation.mask_cycle != scan::kNoCycle;
            if (recorded == nullptr) {
                add_bit(name, sim::Logic4::X, frame_masked);
                continue;
            }
            const bool masked = frame_masked || recorded->masked_cycle != kNoMaskCycle;
            add_bit(name, masked ? sim::Logic4::X : recorded->expected, masked);
        }
    } else if (source.phase == scan::FramePhase::Unload) {
        for (const scan::FrameObservation& observation : source.observations) {
            if (observation.net == db::kInvalidId) {
                // A short chain's padding position compares as X and is never an
                // observation; the empty name marks it.
                add_bit({}, sim::Logic4::X, true);
                continue;
            }
            const std::string name = net_name(database, observation.net);
            const PatternObservation* recorded = find_observation(item, name);
            const bool frame_masked = observation.mask_cycle != scan::kNoCycle;
            if (recorded == nullptr) {
                add_bit(name, sim::Logic4::X, frame_masked);
                continue;
            }
            const bool masked = frame_masked || recorded->masked_cycle != kNoMaskCycle;
            add_bit(name, masked ? sim::Logic4::X : recorded->expected, masked);
        }
    }
    return frame;
}

}  // namespace

PatternIr build_pattern_ir(const db::DesignDb& database, const dft::CaptureProcedure& procedure,
                           const scan::ChainMap& chain_map,
                           const std::vector<scan::ScanFrame>& frames, const PatternSet& set,
                           const std::span<const sim::Fault> collapsed_faults) {
    PatternIr ir;
    ir.capture_hash = set.capture_hash;
    ir.masked_domains = set.masked_domains;

    if (const db::Module* top = db::find_module(database.design(), database.design().top)) {
        for (const std::string& name : top->inputs) {
            ir.signals.push_back({name, SignalDirection::Input, name});
        }
        for (const std::string& name : top->outputs) {
            ir.signals.push_back({name, SignalDirection::Output, name});
        }
    }

    for (std::size_t chain_index = 0; chain_index < chain_map.chains.size(); ++chain_index) {
        const scan::ScanChain& source = chain_map.chains[chain_index];
        ScanChain chain;
        // A derived chain has no physical name; the IR names it by position so
        // the STIL ScanChain identifier is stable and never empty.
        chain.name = source.name.empty() ? "chain" + std::to_string(chain_index) : source.name;
        chain.scan_in = source.scan_in;
        chain.scan_out = source.scan_out;
        for (const db::GateId gate : source.cells) {
            if (gate < database.flat().gate_count()) {
                chain.cells.push_back(net_name(database, database.flat().out_net[gate]));
            } else {
                chain.cells.emplace_back();
            }
        }
        ir.scan_chains.push_back(std::move(chain));
    }

    for (std::size_t c = 0; c < procedure.cycles.size(); ++c) {
        const dft::CaptureCycle& cycle = procedure.cycles[c];
        for (std::size_t g = 0; g < cycle.groups.size(); ++g) {
            const dft::CaptureGroup& group = cycle.groups[g];
            TimingSet timing;
            timing.name = "wft_" + std::to_string(c) + "_" + std::to_string(g);
            timing.period = group.timing.period;
            timing.rise = group.timing.rise;
            timing.fall = group.timing.fall;
            timing.strobe = group.timing.edge;
            timing.clocks = group.timing.clocks;
            ir.timing_sets.push_back(std::move(timing));
        }
    }

    ir.patterns.reserve(set.patterns.size());
    for (const Pattern& source : set.patterns) {
        IrPattern item;
        item.id = source.id;
        // Annotations cover every fault the pattern proves, not only its
        // representative; an uncompacted pattern has only its own id in covers.
        const std::vector<std::uint32_t> covers =
            source.covers.empty() ? std::vector<std::uint32_t>{source.id} : source.covers;
        item.detects.reserve(covers.size());
        for (const std::uint32_t id : covers) {
            if (id < collapsed_faults.size()) {
                const sim::Fault& fault = collapsed_faults[id];
                item.detects.push_back(
                    {net_name(database, fault.net),
                     static_cast<std::uint8_t>(fault.stuck == sim::StuckValue::One ? 1 : 0)});
            } else if (id == source.id) {
                item.detects.push_back(
                    {source.fault_name, static_cast<std::uint8_t>(
                                            source.fault.stuck == sim::StuckValue::One ? 1 : 0)});
            }
        }
        item.coverage = static_cast<std::uint32_t>(item.detects.size());

        std::string timing_set;
        if (source.cycle < procedure.cycles.size() &&
            source.group < procedure.cycles[source.cycle].groups.size()) {
            timing_set = "wft_" + std::to_string(source.cycle) + "_" + std::to_string(source.group);
        } else if (!ir.timing_sets.empty()) {
            timing_set = ir.timing_sets.front().name;
        }
        item.cycles.push_back(make_cycle(source, ir.signals, timing_set));

        item.frames.reserve(frames.size());
        for (const scan::ScanFrame& frame : frames) {
            item.frames.push_back(make_frame(database, source, frame));
        }
        ir.patterns.push_back(std::move(item));
    }
    return ir;
}

}  // namespace gmax::pattern
