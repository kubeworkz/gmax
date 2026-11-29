#include "core/dft/scan_frame.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace gmax::scan {

namespace {

bool names_net(const std::vector<db::NetId>& nets, const db::NetId net) {
    return std::find(nets.begin(), nets.end(), net) != nets.end();
}

// The nets one group's clocks resolve to, sorted and unique so a membership test
// never depends on the order a profile wrote the timing set in.
std::vector<db::NetId> group_clock_nets(const dft::CaptureGroup& group,
                                        const std::span<const FrameClock> clocks) {
    std::vector<db::NetId> nets;
    for (const std::string& clock_name : group.timing.clocks) {
        for (const FrameClock& clock : clocks) {
            if (clock.name == clock_name && clock.net != db::kInvalidId) {
                nets.push_back(clock.net);
            }
        }
    }
    std::sort(nets.begin(), nets.end());
    nets.erase(std::unique(nets.begin(), nets.end()), nets.end());
    return nets;
}

// The nets a whole cycle pulses, which is what an earlier cycle has captured.
std::vector<db::NetId> cycle_clock_nets(const dft::CaptureCycle& cycle,
                                        const std::span<const FrameClock> clocks) {
    std::vector<db::NetId> nets;
    for (const dft::CaptureGroup& group : cycle.groups) {
        const std::vector<db::NetId> group_nets = group_clock_nets(group, clocks);
        nets.insert(nets.end(), group_nets.begin(), group_nets.end());
    }
    std::sort(nets.begin(), nets.end());
    nets.erase(std::unique(nets.begin(), nets.end()), nets.end());
    return nets;
}

// The earliest cycle whose declared mask makes each view cell's captured state X.
// Only the first masking cycle matters: a state that is unknown stays unknown
// until something loads it again, and only the load frame does that.
std::vector<std::uint32_t> masked_cycles(const dft::CaptureProcedure& procedure,
                                         const ScanView& view,
                                         const std::span<const FrameClock> clocks) {
    std::vector<std::uint32_t> masked(view.cells.size(), kNoCycle);
    for (std::size_t c = 0; c < procedure.cycles.size(); ++c) {
        const std::uint32_t cycle = static_cast<std::uint32_t>(c);
        for (const auto& entry : procedure.cycles[c].intermediate) {
            if (entry.second != dft::CaptureIntermediateState::Masked) {
                continue;
            }
            for (const FrameClock& clock : clocks) {
                if (clock.name != entry.first) {
                    continue;
                }
                for (std::size_t i = 0; i < view.cells.size(); ++i) {
                    if (view.cells[i].clock_net != clock.net) {
                        continue;
                    }
                    if (masked[i] == kNoCycle || cycle < masked[i]) {
                        masked[i] = cycle;
                    }
                }
            }
        }
    }
    return masked;
}

// A frame's observations all share the mask the procedure declares for the cells'
// domain, when that mask is at or before `up_to`: the value being captured is X
// from then on, so it is recorded as X instead of dropped or invented.
FrameObservation observation_of(const ScanCellView& cell, const std::uint32_t mask,
                                const std::uint32_t up_to) {
    FrameObservation observation;
    observation.net = cell.d_net;
    observation.chain = cell.chain;
    observation.bit = cell.bit;
    if (mask != kNoCycle && mask <= up_to) {
        observation.mask_cycle = mask;
    }
    return observation;
}

}  // namespace

std::string_view frame_phase_name(const FramePhase phase) {
    switch (phase) {
    case FramePhase::Load:
        return "load";
    case FramePhase::Capture:
        return "capture";
    case FramePhase::Unload:
        return "unload";
    case FramePhase::Compare:
        return "compare";
    }
    return "load";
}

std::string_view ppi_seed_name(const PpiSeed seed) {
    switch (seed) {
    case PpiSeed::Loaded:
        return "loaded";
    case PpiSeed::Captured:
        return "captured";
    case PpiSeed::Unknown:
        return "unknown";
    }
    return "unknown";
}

std::vector<ScanFrame> build_frames(const dft::CaptureProcedure& procedure, const ScanView& view,
                                    const std::span<const FrameClock> clocks) {
    std::vector<ScanFrame> frames;
    if (procedure.cycles.empty()) {
        return frames;
    }

    std::vector<std::vector<db::NetId>> cycle_nets;
    cycle_nets.reserve(procedure.cycles.size());
    for (const dft::CaptureCycle& cycle : procedure.cycles) {
        cycle_nets.push_back(cycle_clock_nets(cycle, clocks));
    }
    const std::vector<std::uint32_t> masked = masked_cycles(procedure, view, clocks);

    // One load serves the whole pattern: it shifts the first cycle's PPIs in, and
    // every later cycle either captures new state or inherits it. Padding bits
    // belong to the shift, not to a cell, so the load frame lists cells only.
    ScanFrame load;
    load.phase = FramePhase::Load;
    load.cycle = 0;
    for (const ScanCellView& cell : view.cells) {
        load.ppis.push_back(FramePpi{cell.cell, cell.q_net, PpiSeed::Loaded});
    }
    frames.push_back(std::move(load));

    for (std::size_t c = 0; c < procedure.cycles.size(); ++c) {
        const dft::CaptureCycle& cycle = procedure.cycles[c];
        const std::uint32_t cycle_index = static_cast<std::uint32_t>(c);

        // Every group's capture reads the state the last earlier cycle left, so
        // the seeding is a property of the cycle and one list serves all its
        // groups. A cell whose clock no earlier cycle pulsed still holds what the
        // load frame shifted in.
        std::vector<FramePpi> ppis;
        ppis.reserve(view.cells.size());
        for (std::size_t i = 0; i < view.cells.size(); ++i) {
            const ScanCellView& cell = view.cells[i];
            std::uint32_t captured_by = kNoCycle;
            for (std::size_t earlier = 0; earlier < c; ++earlier) {
                if (names_net(cycle_nets[earlier], cell.clock_net)) {
                    captured_by = static_cast<std::uint32_t>(earlier);
                }
            }
            PpiSeed seed = PpiSeed::Loaded;
            if (captured_by != kNoCycle) {
                const bool unknown = masked[i] != kNoCycle && masked[i] <= captured_by;
                seed = unknown ? PpiSeed::Unknown : PpiSeed::Captured;
            }
            ppis.push_back(FramePpi{cell.cell, cell.q_net, seed});
        }

        // Capture frames follow the procedure's edges, not the order the profile
        // wrote the groups in (design note section 3.3).
        std::vector<std::size_t> order(cycle.groups.size());
        for (std::size_t g = 0; g < order.size(); ++g) {
            order[g] = g;
        }
        std::stable_sort(order.begin(), order.end(),
                         [&cycle](const std::size_t a, const std::size_t b) {
                             return cycle.groups[a].timing.edge < cycle.groups[b].timing.edge;
                         });

        for (const std::size_t g : order) {
            const dft::CaptureGroup& group = cycle.groups[g];
            const std::vector<db::NetId> group_nets = group_clock_nets(group, clocks);

            ScanFrame frame;
            frame.phase = FramePhase::Capture;
            frame.cycle = cycle_index;
            frame.group = static_cast<std::uint32_t>(g);
            frame.pulses = group.timing.clocks;
            frame.ppis = ppis;
            for (std::size_t i = 0; i < view.cells.size(); ++i) {
                if (names_net(group_nets, view.cells[i].clock_net)) {
                    frame.observations.push_back(
                        observation_of(view.cells[i], masked[i], cycle_index));
                }
            }
            frames.push_back(std::move(frame));
        }
    }

    // Only the final capture is read out: an earlier cycle's state is reused as
    // the next cycle's PPIs instead of being shifted to the observation pin. The
    // shift is chain order then bit order, each chain padded to the longest one,
    // because the tester shifts every chain through the same number of positions.
    const std::uint32_t final_cycle = static_cast<std::uint32_t>(procedure.cycles.size() - 1);
    std::uint32_t chain_count = 0;
    std::uint32_t longest = 0;
    for (const ScanCellView& cell : view.cells) {
        chain_count = std::max(chain_count, cell.chain + 1);
        longest = std::max(longest, cell.bit + 1);
    }

    ScanFrame unload;
    unload.phase = FramePhase::Unload;
    unload.cycle = final_cycle;
    for (std::uint32_t chain = 0; chain < chain_count; ++chain) {
        for (std::uint32_t bit = 0; bit < longest; ++bit) {
            FrameObservation position;
            position.chain = chain;
            position.bit = bit;
            for (std::size_t i = 0; i < view.cells.size(); ++i) {
                if (view.cells[i].chain != chain || view.cells[i].bit != bit) {
                    continue;
                }
                position = observation_of(view.cells[i], masked[i], final_cycle);
                break;
            }
            unload.observations.push_back(position);
        }
    }
    frames.push_back(std::move(unload));

    ScanFrame compare;
    compare.phase = FramePhase::Compare;
    compare.cycle = final_cycle;
    frames.push_back(std::move(compare));

    return frames;
}

FrameObservables frame_observables(const std::span<const ScanFrame> frames,
                                   const std::span<const db::NetId> primary_outputs) {
    FrameObservables observables;

    // One entry per net, keeping the first occurrence's position and mask. A net
    // observed twice is masked only when every occurrence is: a primary output is
    // strobed in the capture frame rather than shifted out, so it is never masked
    // by a chain position.
    const auto add = [&observables](const FrameObservation& observation) {
        for (FrameObservation& existing : observables.capture) {
            if (existing.net != observation.net) {
                continue;
            }
            if (observation.mask_cycle == kNoCycle) {
                existing.mask_cycle = kNoCycle;
            }
            return;
        }
        observables.capture.push_back(observation);
    };

    for (const ScanFrame& frame : frames) {
        if (frame.phase == FramePhase::Capture) {
            for (const FrameObservation& observation : frame.observations) {
                add(observation);
            }
        } else if (frame.phase == FramePhase::Unload) {
            observables.unload = frame.observations;
        }
    }
    for (const db::NetId net : primary_outputs) {
        if (net == db::kInvalidId) {
            continue;
        }
        FrameObservation strobe;
        strobe.net = net;
        add(strobe);
    }
    // Net ids ascend in netlist order, so sorting by id is sorting by netlist
    // order without asking the caller for the netlist.
    std::sort(observables.capture.begin(), observables.capture.end(),
              [](const FrameObservation& a, const FrameObservation& b) { return a.net < b.net; });
    return observables;
}

}  // namespace gmax::scan
