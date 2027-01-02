#include "core/pattern/tester.h"

#include <cstddef>
#include <sstream>
#include <string>
#include <utility>

#include "core/sim/logic.h"

namespace gmax::pattern {
namespace {

char logic_token(const sim::Logic4 value) {
    switch (value) {
    case sim::Logic4::Zero:
        return '0';
    case sim::Logic4::One:
        return '1';
    case sim::Logic4::Z:
        return 'Z';
    default:
        return 'X';
    }
}

std::string join_names(const std::vector<std::string>& names) {
    std::string out;
    for (std::size_t index = 0; index < names.size(); ++index) {
        if (index != 0) {
            out.push_back(',');
        }
        out += names[index].empty() ? std::string("-") : names[index];
    }
    return out;
}

std::string join_values(const std::vector<sim::Logic4>& values,
                        const std::vector<std::uint8_t>& mask) {
    std::string out;
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (index != 0) {
            out.push_back(',');
        }
        const bool masked = index < mask.size() && mask[index] != 0;
        out.push_back(masked ? 'X' : logic_token(values[index]));
    }
    return out;
}

std::string join_mask(const std::vector<std::uint8_t>& mask) {
    std::string out;
    for (std::size_t index = 0; index < mask.size(); ++index) {
        if (index != 0) {
            out.push_back(',');
        }
        out.push_back(mask[index] != 0 ? '1' : '0');
    }
    return out;
}

std::string join_bits(const std::vector<std::string>& bits) {
    std::string out;
    for (std::size_t index = 0; index < bits.size(); ++index) {
        if (index != 0) {
            out.push_back(',');
        }
        out += bits[index].empty() ? std::string("-") : bits[index];
    }
    return out;
}

std::string direction_name(const SignalDirection direction) {
    switch (direction) {
    case SignalDirection::Input:
        return "In";
    case SignalDirection::Output:
        return "Out";
    case SignalDirection::Inout:
        return "InOut";
    }
    return "In";
}

}  // namespace

std::string write_tester_cycles(const PatternIr& ir, const TesterOptions& options) {
    const std::string header = options.header.empty() ? "gmax-tester-1" : options.header;
    const std::string unit = options.time_unit.empty() ? "ns" : options.time_unit;
    std::ostringstream out;
    out << header << "\n";
    out << "pin_map:\n";
    for (const Signal& signal : ir.signals) {
        out << "pin " << signal.name << ' ' << direction_name(signal.direction) << ' ' << signal.pin
            << "\n";
    }
    out << "timing:\n";
    for (const TimingSet& timing : ir.timing_sets) {
        out << "timing " << timing.name << " period=" << timing.period << unit
            << " rise=" << timing.rise << unit << " fall=" << timing.fall << unit
            << " strobe=" << timing.strobe << unit << " clocks=" << join_names(timing.clocks)
            << "\n";
    }
    out << "cycles:\n";
    for (const IrPattern& item : ir.patterns) {
        for (std::size_t cycle_index = 0; cycle_index < item.cycles.size(); ++cycle_index) {
            const Cycle& cycle = item.cycles[cycle_index];
            out << "cycle " << item.id << ' ' << cycle_index << ' '
                << (cycle.timing_set.empty() ? std::string("-") : cycle.timing_set) << ' '
                << cycle.group;
            for (std::size_t index = 0; index < ir.signals.size(); ++index) {
                const Signal& signal = ir.signals[index];
                const sim::Logic4 drive =
                    index < cycle.drive.size() ? cycle.drive[index] : sim::Logic4::X;
                const sim::Logic4 expected =
                    index < cycle.expected.size() ? cycle.expected[index] : sim::Logic4::X;
                const bool cmp = index < cycle.compare.size() && cycle.compare[index] != 0;
                const bool mask = index < cycle.mask.size() && cycle.mask[index] != 0;
                const bool hz = index < cycle.high_z.size() && cycle.high_z[index] != 0;
                out << " | " << signal.name << ' ' << direction_name(signal.direction)
                    << " drive=" << logic_token(drive)
                    << " expect=" << (cmp ? (mask ? 'X' : logic_token(expected)) : '-')
                    << " cmp=" << (cmp ? '1' : '0') << " mask=" << (mask ? '1' : '0')
                    << " hz=" << (hz ? '1' : '0');
            }
            out << "\n";
        }
    }
    out << "frames:\n";
    for (const IrPattern& item : ir.patterns) {
        for (const ScanFrame& frame : item.frames) {
            out << "frame " << item.id << ' ' << frame_phase_name(frame.phase)
                << " cycle=" << frame.cycle << " group=" << frame.group
                << " pulses=" << join_names(frame.pulses) << " bits=" << join_bits(frame.bits)
                << " values=" << join_values(frame.values, frame.mask)
                << " mask=" << join_mask(frame.mask) << "\n";
        }
    }
    return out.str();
}

}  // namespace gmax::pattern
