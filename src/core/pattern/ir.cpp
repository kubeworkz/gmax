#include "core/pattern/ir.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>

#include "core/db/crc32.h"

namespace gmax::pattern {

namespace {

void append_field(std::string& out, const std::string_view value) {
    out += std::to_string(value.size());
    out.push_back(':');
    out.append(value);
    out.push_back(';');
}

void append_number(std::string& out, const double value) {
    char buffer[64];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (error != std::errc{}) {
        out += "nan;";
        return;
    }
    append_field(out, std::string_view(buffer, static_cast<std::size_t>(end - buffer)));
}

void append_u32(std::string& out, const std::uint32_t value) {
    append_field(out, std::to_string(value));
}

void append_logic4(std::string& out, const sim::Logic4 value) {
    out.push_back(value == sim::Logic4::Zero  ? '0'
                  : value == sim::Logic4::One ? '1'
                  : value == sim::Logic4::Z   ? 'Z'
                                              : 'X');
}

void append_logic4_list(std::string& out, const std::vector<sim::Logic4>& values) {
    append_u32(out, static_cast<std::uint32_t>(values.size()));
    for (const sim::Logic4 value : values) {
        append_logic4(out, value);
    }
    out.push_back(';');
}

void append_bits(std::string& out, const std::vector<std::uint8_t>& values) {
    append_u32(out, static_cast<std::uint32_t>(values.size()));
    for (const std::uint8_t value : values) {
        out.push_back(value != 0 ? '1' : '0');
    }
    out.push_back(';');
}

void append_strings(std::string& out, const std::vector<std::string>& values) {
    append_u32(out, static_cast<std::uint32_t>(values.size()));
    for (const std::string& value : values) {
        append_field(out, value);
    }
    out.push_back(';');
}

std::string json_escape(const std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (const char raw : text) {
        const auto character = static_cast<unsigned char>(raw);
        switch (character) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (character < 0x20) {
                constexpr char kHex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(kHex[(character >> 4) & 0x0Fu]);
                out.push_back(kHex[character & 0x0Fu]);
            } else {
                out.push_back(raw);
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string logic4_token(const sim::Logic4 value) { return std::string(sim::logic4_name(value)); }

std::string hex32(const std::uint32_t value) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(8) << value;
    return out.str();
}

std::string number_text(const double value) {
    char buffer[64];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (error != std::errc{}) {
        return "0";
    }
    return std::string(buffer, static_cast<std::size_t>(end - buffer));
}

}  // namespace

std::string_view signal_direction_name(const SignalDirection direction) {
    switch (direction) {
    case SignalDirection::Input:
        return "in";
    case SignalDirection::Output:
        return "out";
    case SignalDirection::Inout:
        return "inout";
    }
    return "unknown";
}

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
    return "unknown";
}

bool valid_ir(const PatternIr& ir, std::string& reason) {
    const std::size_t width = ir.signals.size();
    for (const IrPattern& item : ir.patterns) {
        for (const Cycle& cycle : item.cycles) {
            if (cycle.drive.size() != width || cycle.expected.size() != width ||
                cycle.compare.size() != width || cycle.mask.size() != width ||
                cycle.high_z.size() != width) {
                reason = "pattern " + std::to_string(item.id) +
                         " has a cycle whose vectors do not match the signal map";
                return false;
            }
        }
        for (const ScanFrame& frame : item.frames) {
            if (frame.values.size() != frame.bits.size() ||
                frame.mask.size() != frame.bits.size()) {
                reason = "pattern " + std::to_string(item.id) +
                         " has a frame whose values do not match its bits";
                return false;
            }
        }
    }
    return true;
}

std::string canonical_payload(const PatternIr& ir) {
    std::string out = "gmax-pattern-ir-1\n";
    append_field(out, ir.pin_map);
    out.push_back('\n');

    append_u32(out, static_cast<std::uint32_t>(ir.signals.size()));
    for (const Signal& signal : ir.signals) {
        append_field(out, signal.name);
        append_field(out, signal_direction_name(signal.direction));
        append_field(out, signal.pin);
        out.push_back('\n');
    }

    append_u32(out, static_cast<std::uint32_t>(ir.timing_sets.size()));
    for (const TimingSet& timing : ir.timing_sets) {
        append_field(out, timing.name);
        append_number(out, timing.period);
        append_number(out, timing.rise);
        append_number(out, timing.fall);
        append_number(out, timing.strobe);
        append_strings(out, timing.clocks);
        out.push_back('\n');
    }

    append_u32(out, static_cast<std::uint32_t>(ir.scan_chains.size()));
    for (const ScanChain& chain : ir.scan_chains) {
        append_field(out, chain.name);
        append_field(out, chain.scan_in);
        append_field(out, chain.scan_out);
        append_strings(out, chain.cells);
        out.push_back('\n');
    }

    append_field(out, ir.capture_hash);
    append_strings(out, ir.masked_domains);
    out.push_back('\n');

    append_u32(out, static_cast<std::uint32_t>(ir.patterns.size()));
    for (const IrPattern& item : ir.patterns) {
        append_u32(out, item.id);
        append_u32(out, item.coverage);
        append_u32(out, static_cast<std::uint32_t>(item.detects.size()));
        for (const FaultRef& fault : item.detects) {
            append_field(out, fault.name);
            append_u32(out, fault.stuck);
        }
        out.push_back('\n');

        append_u32(out, static_cast<std::uint32_t>(item.cycles.size()));
        for (const Cycle& cycle : item.cycles) {
            append_field(out, cycle.timing_set);
            append_u32(out, cycle.group);
            append_logic4_list(out, cycle.drive);
            append_logic4_list(out, cycle.expected);
            append_bits(out, cycle.compare);
            append_bits(out, cycle.mask);
            append_bits(out, cycle.high_z);
            out.push_back('\n');
        }

        append_u32(out, static_cast<std::uint32_t>(item.frames.size()));
        for (const ScanFrame& frame : item.frames) {
            append_field(out, frame_phase_name(frame.phase));
            append_u32(out, frame.cycle);
            append_u32(out, frame.group);
            append_strings(out, frame.pulses);
            append_strings(out, frame.bits);
            append_logic4_list(out, frame.values);
            append_bits(out, frame.mask);
            out.push_back('\n');
        }
    }
    return out;
}

std::uint32_t canonical_hash(const PatternIr& ir) { return db::crc32(canonical_payload(ir)); }

std::string ir_json(const PatternIr& ir) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax-pattern-ir-1\"";
    out << ",\"hash\":\"" << hex32(canonical_hash(ir)) << "\"";
    out << ",\"pin_map\":" << json_escape(ir.pin_map);
    out << ",\"capture\":{\"hash\":\"" << ir.capture_hash << "\",\"masked_domains\":[";
    for (std::size_t index = 0; index < ir.masked_domains.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        out << json_escape(ir.masked_domains[index]);
    }
    out << "]}";

    out << ",\"signals\":[";
    for (std::size_t index = 0; index < ir.signals.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const Signal& signal = ir.signals[index];
        out << "{\"name\":" << json_escape(signal.name)
            << ",\"direction\":" << json_escape(signal_direction_name(signal.direction))
            << ",\"pin\":" << json_escape(signal.pin) << '}';
    }
    out << ']';

    out << ",\"timing_sets\":[";
    for (std::size_t index = 0; index < ir.timing_sets.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const TimingSet& timing = ir.timing_sets[index];
        out << "{\"name\":" << json_escape(timing.name)
            << ",\"period\":" << number_text(timing.period)
            << ",\"rise\":" << number_text(timing.rise) << ",\"fall\":" << number_text(timing.fall)
            << ",\"strobe\":" << number_text(timing.strobe) << ",\"clocks\":[";
        for (std::size_t clock = 0; clock < timing.clocks.size(); ++clock) {
            if (clock != 0) {
                out << ',';
            }
            out << json_escape(timing.clocks[clock]);
        }
        out << "]}";
    }
    out << ']';

    out << ",\"scan_chains\":[";
    for (std::size_t index = 0; index < ir.scan_chains.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const ScanChain& chain = ir.scan_chains[index];
        out << "{\"name\":" << json_escape(chain.name)
            << ",\"scan_in\":" << json_escape(chain.scan_in)
            << ",\"scan_out\":" << json_escape(chain.scan_out) << ",\"cells\":[";
        for (std::size_t cell = 0; cell < chain.cells.size(); ++cell) {
            if (cell != 0) {
                out << ',';
            }
            out << json_escape(chain.cells[cell]);
        }
        out << "]}";
    }
    out << ']';

    out << ",\"patterns\":[";
    for (std::size_t index = 0; index < ir.patterns.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const IrPattern& item = ir.patterns[index];
        out << "{\"id\":" << item.id << ",\"coverage\":" << item.coverage << ",\"detects\":[";
        for (std::size_t fault = 0; fault < item.detects.size(); ++fault) {
            if (fault != 0) {
                out << ',';
            }
            out << "{\"name\":" << json_escape(item.detects[fault].name)
                << ",\"stuck\":" << static_cast<unsigned>(item.detects[fault].stuck) << '}';
        }
        out << "],\"cycles\":[";
        for (std::size_t cycle_index = 0; cycle_index < item.cycles.size(); ++cycle_index) {
            if (cycle_index != 0) {
                out << ',';
            }
            const Cycle& cycle = item.cycles[cycle_index];
            out << "{\"timing_set\":" << json_escape(cycle.timing_set) << ",\"group\":";
            if (cycle.group == kNoFrameGroup) {
                out << "null";
            } else {
                out << cycle.group;
            }
            out << ",\"drive\":[";
            for (std::size_t point = 0; point < cycle.drive.size(); ++point) {
                if (point != 0) {
                    out << ',';
                }
                out << '"' << logic4_token(cycle.drive[point]) << '"';
            }
            out << "],\"expected\":[";
            for (std::size_t point = 0; point < cycle.expected.size(); ++point) {
                if (point != 0) {
                    out << ',';
                }
                out << '"' << logic4_token(cycle.expected[point]) << '"';
            }
            out << "],\"compare\":[";
            for (std::size_t point = 0; point < cycle.compare.size(); ++point) {
                if (point != 0) {
                    out << ',';
                }
                out << (cycle.compare[point] != 0 ? "true" : "false");
            }
            out << "],\"mask\":[";
            for (std::size_t point = 0; point < cycle.mask.size(); ++point) {
                if (point != 0) {
                    out << ',';
                }
                out << (cycle.mask[point] != 0 ? "true" : "false");
            }
            out << "],\"high_z\":[";
            for (std::size_t point = 0; point < cycle.high_z.size(); ++point) {
                if (point != 0) {
                    out << ',';
                }
                out << (cycle.high_z[point] != 0 ? "true" : "false");
            }
            out << "]}";
        }
        out << "],\"frames\":[";
        for (std::size_t frame_index = 0; frame_index < item.frames.size(); ++frame_index) {
            if (frame_index != 0) {
                out << ',';
            }
            const ScanFrame& frame = item.frames[frame_index];
            out << "{\"phase\":" << json_escape(frame_phase_name(frame.phase))
                << ",\"cycle\":" << frame.cycle << ",\"group\":";
            if (frame.group == kNoFrameGroup) {
                out << "null";
            } else {
                out << frame.group;
            }
            out << ",\"pulses\":[";
            for (std::size_t pulse = 0; pulse < frame.pulses.size(); ++pulse) {
                if (pulse != 0) {
                    out << ',';
                }
                out << json_escape(frame.pulses[pulse]);
            }
            out << "],\"bits\":[";
            for (std::size_t bit = 0; bit < frame.bits.size(); ++bit) {
                if (bit != 0) {
                    out << ',';
                }
                out << json_escape(frame.bits[bit]);
            }
            out << "],\"values\":[";
            for (std::size_t bit = 0; bit < frame.values.size(); ++bit) {
                if (bit != 0) {
                    out << ',';
                }
                out << '"' << logic4_token(frame.values[bit]) << '"';
            }
            out << "],\"mask\":[";
            for (std::size_t bit = 0; bit < frame.mask.size(); ++bit) {
                if (bit != 0) {
                    out << ',';
                }
                out << (frame.mask[bit] != 0 ? "true" : "false");
            }
            out << "]}";
        }
        out << "]}";
    }
    out << "]}";
    return out.str();
}

}  // namespace gmax::pattern
