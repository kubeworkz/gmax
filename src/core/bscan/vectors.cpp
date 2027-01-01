#include "core/bscan/vectors.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/crc32.h"
#include "core/frontend/json.h"

namespace gmax::bscan {
namespace {

using frontend::JsonValue;

std::string hex32(const std::uint32_t value) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string out(8, '0');
    for (int i = 0; i < 8; ++i) {
        out[static_cast<std::size_t>(7 - i)] = kHex[(value >> (i * 4)) & 0x0Fu];
    }
    return out;
}

bool read_nonempty_string(const JsonValue& object, const std::string_view key, std::string& out,
                          std::vector<std::string>& errors, const std::string_view label) {
    const JsonValue* field = object.find(key);
    if (field == nullptr || !field->is_string() || field->text.empty()) {
        errors.push_back(std::string(label) + ": '" + std::string(key) +
                         "' must be a non-empty string");
        return false;
    }
    out = field->text;
    return true;
}

std::string board_payload(const BoardModel& board) {
    std::string out = "gmax-board-1\n";
    out += board.name;
    out.push_back('\n');
    for (const BoardNet& net : board.nets) {
        out += net.name + ":" + net.driver + "->";
        for (const std::string& receiver : net.receivers) {
            out += receiver + ",";
        }
        out.push_back('\n');
    }
    for (const BoardFault& fault : board.faults) {
        out += fault.name + ":" + std::string(board_fault_kind_name(fault.kind)) + ":";
        out += fault.pin;
        for (const std::string& pin : fault.pins) {
            out += "," + pin;
        }
        out.push_back('\n');
    }
    return out;
}

bool drives_pin(const BoundaryCell& cell) {
    return cell.direction == PinDirection::Output || cell.direction == PinDirection::Bidir;
}

bool receives_pin(const BoundaryCell& cell) {
    return cell.direction == PinDirection::Input || cell.direction == PinDirection::Bidir;
}

sim::Logic4 combine(const sim::Logic4 left, const sim::Logic4 right) {
    if (left == sim::Logic4::Z) {
        return right;
    }
    if (right == sim::Logic4::Z) {
        return left;
    }
    if (left == right && (left == sim::Logic4::Zero || left == sim::Logic4::One)) {
        return left;
    }
    return sim::Logic4::X;
}

bool logic_mismatch(const sim::Logic4 actual, const sim::Logic4 expected) {
    return actual != expected;
}

}  // namespace

std::string_view board_fault_kind_name(const BoardFaultKind kind) {
    return kind == BoardFaultKind::Open ? "open" : "short";
}

BoardReadResult read_board_model(const std::string_view text) {
    BoardReadResult result;
    JsonValue root;
    std::string parse_error;
    if (!frontend::parse_json(text, root, parse_error)) {
        result.errors.push_back("board model is not valid JSON: " + parse_error);
        return result;
    }
    if (!root.is_object()) {
        result.errors.push_back("board model must be a JSON object");
        return result;
    }
    if (!read_nonempty_string(root, "board", result.board.name, result.errors, "board model")) {
        return result;
    }
    const JsonValue* nets = root.find("nets");
    if (nets == nullptr || !nets->is_array() || nets->array.empty()) {
        result.errors.push_back("board model needs a non-empty 'nets' array");
        return result;
    }
    for (std::size_t index = 0; index < nets->array.size(); ++index) {
        const JsonValue& entry = *nets->array[index];
        const std::string label = "net " + std::to_string(index + 1);
        if (!entry.is_object()) {
            result.errors.push_back(label + ": entry must be a JSON object");
            continue;
        }
        BoardNet net;
        if (!read_nonempty_string(entry, "name", net.name, result.errors, label) ||
            !read_nonempty_string(entry, "driver", net.driver, result.errors, label)) {
            continue;
        }
        const JsonValue* receivers = entry.find("receivers");
        if (receivers == nullptr || !receivers->is_array() || receivers->array.empty()) {
            result.errors.push_back(label + ": 'receivers' must be a non-empty array");
            continue;
        }
        bool ok = true;
        for (std::size_t r = 0; r < receivers->array.size(); ++r) {
            const JsonValue& receiver = *receivers->array[r];
            if (!receiver.is_string() || receiver.text.empty()) {
                result.errors.push_back(label + ": receiver must be a non-empty string");
                ok = false;
                continue;
            }
            net.receivers.push_back(receiver.text);
        }
        if (ok) {
            result.board.nets.push_back(std::move(net));
        }
    }
    if (const JsonValue* faults = root.find("faults"); faults != nullptr) {
        if (!faults->is_array()) {
            result.errors.push_back("field 'faults' must be an array");
        } else {
            for (std::size_t index = 0; index < faults->array.size(); ++index) {
                const JsonValue& entry = *faults->array[index];
                const std::string label = "fault " + std::to_string(index + 1);
                if (!entry.is_object()) {
                    result.errors.push_back(label + ": entry must be a JSON object");
                    continue;
                }
                BoardFault fault;
                if (!read_nonempty_string(entry, "name", fault.name, result.errors, label)) {
                    continue;
                }
                const JsonValue* kind = entry.find("kind");
                if (kind == nullptr || !kind->is_string() ||
                    (kind->text != "open" && kind->text != "short")) {
                    result.errors.push_back(label + ": 'kind' must be open or short");
                    continue;
                }
                fault.kind = kind->text == "open" ? BoardFaultKind::Open : BoardFaultKind::Short;
                if (fault.kind == BoardFaultKind::Open) {
                    if (!read_nonempty_string(entry, "pin", fault.pin, result.errors, label)) {
                        continue;
                    }
                } else {
                    const JsonValue* pins = entry.find("pins");
                    if (pins == nullptr || !pins->is_array() || pins->array.size() != 2) {
                        result.errors.push_back(label + ": short fault needs two 'pins'");
                        continue;
                    }
                    bool ok = true;
                    for (const auto& pin : pins->array) {
                        if (!pin->is_string() || pin->text.empty()) {
                            result.errors.push_back(label + ": pin must be a non-empty string");
                            ok = false;
                            continue;
                        }
                        fault.pins.push_back(pin->text);
                    }
                    if (!ok) {
                        continue;
                    }
                }
                result.board.faults.push_back(std::move(fault));
            }
        }
    }
    result.ok = result.errors.empty();
    if (!result.ok) {
        result.board = BoardModel{};
    }
    return result;
}

BoardReadResult read_board_model_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        BoardReadResult result;
        result.errors.push_back("cannot open board model '" + path + "'");
        return result;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    BoardReadResult result = read_board_model(buffer.str());
    if (!result.ok) {
        for (std::string& error : result.errors) {
            error = path + ": " + error;
        }
    }
    return result;
}

BoardSimulation simulate_board(const BoundaryScan& bsr, const BoardModel& board,
                               const std::vector<sim::Logic4>& pin_drive, const BoardFault* fault) {
    BoardSimulation result;
    if (pin_drive.size() != bsr.cells.size()) {
        result.errors.push_back("pin drive vector does not match the BSR length");
        return result;
    }
    // Validate the board model against the BSR and index pins and nets.
    std::map<std::string, std::size_t> pin_to_cell;
    for (const BoundaryCell& cell : bsr.cells) {
        pin_to_cell[cell.pin] = cell.index;
    }
    std::map<std::string, std::size_t> pin_to_net;
    std::map<std::string, std::size_t> receiver_to_net;
    std::map<std::string, std::size_t> net_by_name;
    for (std::size_t n = 0; n < board.nets.size(); ++n) {
        const BoardNet& net = board.nets[n];
        if (!net_by_name.emplace(net.name, n).second) {
            result.errors.push_back("duplicate board net '" + net.name + "'");
        }
        const auto driver = pin_to_cell.find(net.driver);
        if (driver == pin_to_cell.end()) {
            result.errors.push_back("net '" + net.name + "' driver pin '" + net.driver +
                                    "' is not in the package");
            continue;
        }
        const BoundaryCell& driver_cell = bsr.cells[driver->second];
        if (!drives_pin(driver_cell)) {
            result.errors.push_back("net '" + net.name + "' driver pin '" + net.driver +
                                    "' is not an output or bidir pin");
        }
        if (!pin_to_net.emplace(net.driver, n).second) {
            result.errors.push_back("pin '" + net.driver + "' is in more than one board net");
        }
        for (const std::string& receiver : net.receivers) {
            const auto target = pin_to_cell.find(receiver);
            if (target == pin_to_cell.end()) {
                result.errors.push_back("net '" + net.name + "' receiver pin '" + receiver +
                                        "' is not in the package");
                continue;
            }
            if (!receives_pin(bsr.cells[target->second])) {
                result.errors.push_back("net '" + net.name + "' receiver pin '" + receiver +
                                        "' is not an input or bidir pin");
            }
            if (!pin_to_net.emplace(receiver, n).second) {
                result.errors.push_back("pin '" + receiver + "' is in more than one board net");
            }
            if (!receiver_to_net.emplace(receiver, n).second) {
                result.errors.push_back("receiver pin '" + receiver + "' appears twice");
            }
        }
    }
    if (fault != nullptr) {
        if (fault->kind == BoardFaultKind::Open) {
            if (receiver_to_net.count(fault->pin) == 0) {
                result.errors.push_back("open fault '" + fault->name + "' pin '" + fault->pin +
                                        "' is not a receiver in the board model");
            }
        } else {
            if (fault->pins.size() != 2 || pin_to_net.count(fault->pins[0]) == 0 ||
                pin_to_net.count(fault->pins[1]) == 0 ||
                pin_to_net[fault->pins[0]] == pin_to_net[fault->pins[1]]) {
                result.errors.push_back("short fault '" + fault->name +
                                        "' must join two pins on different board nets");
            }
        }
    }
    if (!result.errors.empty()) {
        return result;
    }

    // Fault-free net values come from each net's driver.
    std::vector<sim::Logic4> net_values(board.nets.size(), sim::Logic4::X);
    for (std::size_t n = 0; n < board.nets.size(); ++n) {
        const std::uint32_t cell = pin_to_cell[board.nets[n].driver];
        const sim::Logic4 value = pin_drive[cell];
        net_values[n] =
            (value == sim::Logic4::Zero || value == sim::Logic4::One) ? value : sim::Logic4::X;
    }
    if (fault != nullptr && fault->kind == BoardFaultKind::Short) {
        const std::size_t left = pin_to_net[fault->pins[0]];
        const std::size_t right = pin_to_net[fault->pins[1]];
        const sim::Logic4 combined = combine(net_values[left], net_values[right]);
        net_values[left] = combined;
        net_values[right] = combined;
    }
    result.captured.assign(bsr.cells.size(), sim::Logic4::X);
    for (const BoundaryCell& cell : bsr.cells) {
        const auto net = pin_to_net.find(cell.pin);
        if (net == pin_to_net.end()) {
            continue;
        }
        result.captured[cell.index] = net_values[net->second];
    }
    if (fault != nullptr && fault->kind == BoardFaultKind::Open) {
        result.captured[pin_to_cell[fault->pin]] = sim::Logic4::Zero;
    }
    result.ok = true;
    return result;
}

BscanVectorResult generate_bscan_vectors(const BoundaryScan& bsr, const BoardModel& board,
                                         const TapConfig& tap) {
    BscanVectorResult result;
    if (const std::string error = tap.error(); !error.empty()) {
        result.errors.push_back(error);
        return result;
    }
    if (bsr.cells.empty()) {
        result.errors.push_back("boundary scan register is empty");
        return result;
    }
    std::map<std::string, int> pin_to_cell;
    for (const BoundaryCell& cell : bsr.cells) {
        pin_to_cell[cell.pin] = static_cast<int>(cell.index);
    }
    std::vector<bool> is_driver(bsr.cells.size(), false);
    std::vector<bool> is_receiver(bsr.cells.size(), false);
    std::vector<std::size_t> driver_cell(board.nets.size(), 0);
    for (std::size_t n = 0; n < board.nets.size(); ++n) {
        const BoardNet& net = board.nets[n];
        const auto driver = pin_to_cell.find(net.driver);
        if (driver == pin_to_cell.end() || !drives_pin(bsr.cells[driver->second])) {
            result.errors.push_back("net '" + net.name + "' driver '" + net.driver +
                                    "' is not a drivable package pin");
            continue;
        }
        driver_cell[n] = static_cast<std::size_t>(driver->second);
        is_driver[driver->second] = true;
        for (const std::string& receiver : net.receivers) {
            const auto target = pin_to_cell.find(receiver);
            if (target == pin_to_cell.end() || !receives_pin(bsr.cells[target->second])) {
                result.errors.push_back("net '" + net.name + "' receiver '" + receiver +
                                        "' is not a receivable package pin");
                continue;
            }
            is_receiver[target->second] = true;
        }
    }
    if (!result.errors.empty()) {
        return result;
    }

    pattern::PatternIr& ir = result.ir;
    ir.pin_map = "logical-1";
    for (const BoundaryCell& cell : bsr.cells) {
        pattern::Signal signal;
        signal.name = cell.port;
        signal.direction =
            cell.direction == PinDirection::Input
                ? pattern::SignalDirection::Input
                : (cell.direction == PinDirection::Output ? pattern::SignalDirection::Output
                                                          : pattern::SignalDirection::Inout);
        signal.pin = cell.pin;
        ir.signals.push_back(std::move(signal));
    }
    pattern::TimingSet timing;
    timing.name = "bscan";
    timing.period = 100.0;
    timing.rise = 0.0;
    timing.fall = 50.0;
    timing.strobe = 75.0;
    ir.timing_sets.push_back(timing);
    ir.capture_hash = hex32(db::crc32(bsr_payload(bsr) + board_payload(board)));

    const std::size_t width = bsr.cells.size();

    auto make_cycle = [&](const std::vector<sim::Logic4>& net_values, const bool compare_receivers,
                          const std::vector<sim::Logic4>& expected_capture) {
        pattern::Cycle cycle;
        cycle.timing_set = "bscan";
        cycle.group = pattern::kNoFrameGroup;
        cycle.drive.assign(width, sim::Logic4::X);
        cycle.expected.assign(width, sim::Logic4::X);
        cycle.compare.assign(width, 0);
        cycle.mask.assign(width, 0);
        cycle.high_z.assign(width, 0);
        for (std::size_t n = 0; n < board.nets.size(); ++n) {
            cycle.drive[driver_cell[n]] = net_values[n];
        }
        if (compare_receivers) {
            for (std::size_t index = 0; index < width; ++index) {
                if (!is_receiver[index]) {
                    continue;
                }
                cycle.expected[index] = expected_capture[index];
                cycle.compare[index] = 1;
            }
        }
        return cycle;
    };

    std::uint32_t next_id = 0;
    auto add_pattern = [&](const bool extest, const std::vector<bool>& net_bits,
                           const bool compare_receivers) {
        pattern::IrPattern item;
        item.id = next_id++;
        std::vector<sim::Logic4> net_values(board.nets.size(), sim::Logic4::Zero);
        for (std::size_t n = 0; n < board.nets.size(); ++n) {
            net_values[n] = net_bits[n] ? sim::Logic4::One : sim::Logic4::Zero;
        }
        std::vector<sim::Logic4> pin_drive(width, sim::Logic4::X);
        for (std::size_t n = 0; n < board.nets.size(); ++n) {
            pin_drive[driver_cell[n]] = net_values[n];
        }
        const BoardSimulation good = simulate_board(bsr, board, pin_drive, nullptr);
        if (!good.ok) {
            result.errors = good.errors;
            return false;
        }
        item.cycles.push_back(make_cycle(net_values, compare_receivers, good.captured));
        if (extest) {
            for (const BoardFault& fault : board.faults) {
                const BoardSimulation bad = simulate_board(bsr, board, pin_drive, &fault);
                if (!bad.ok) {
                    result.errors = bad.errors;
                    return false;
                }
                bool detected = false;
                for (std::size_t index = 0; index < width; ++index) {
                    if (!is_receiver[index]) {
                        continue;
                    }
                    if (logic_mismatch(bad.captured[index], good.captured[index])) {
                        detected = true;
                        break;
                    }
                }
                if (detected) {
                    item.detects.push_back(pattern::FaultRef{fault.name, 0});
                }
            }
            item.coverage = static_cast<std::uint32_t>(item.detects.size());
        }
        result.ir.patterns.push_back(std::move(item));
        return true;
    };

    // EXTEST walking-1 and walking-0 over the board nets.
    for (std::size_t n = 0; n < board.nets.size(); ++n) {
        std::vector<bool> bits(board.nets.size(), false);
        bits[n] = true;
        if (!add_pattern(true, bits, true)) {
            return result;
        }
        result.extest_patterns += 1;
    }
    for (std::size_t n = 0; n < board.nets.size(); ++n) {
        std::vector<bool> bits(board.nets.size(), true);
        bits[n] = false;
        if (!add_pattern(true, bits, true)) {
            return result;
        }
        result.extest_patterns += 1;
    }
    // SAMPLE/PRELOAD: one vector with all drivers preloaded to 0 and the
    // receiver pins sampled.
    {
        std::vector<bool> bits(board.nets.size(), false);
        if (!add_pattern(false, bits, true)) {
            return result;
        }
        result.sample_patterns = 1;
    }
    std::string reason;
    if (!pattern::valid_ir(result.ir, reason)) {
        std::string detail = reason + " (signals " + std::to_string(result.ir.signals.size());
        if (!result.ir.patterns.empty() && !result.ir.patterns.front().cycles.empty()) {
            const pattern::Cycle& cycle = result.ir.patterns.front().cycles.front();
            detail += ", drive " + std::to_string(cycle.drive.size()) + ", expected " +
                      std::to_string(cycle.expected.size()) + ", compare " +
                      std::to_string(cycle.compare.size()) + ", mask " +
                      std::to_string(cycle.mask.size()) + ", high_z " +
                      std::to_string(cycle.high_z.size());
        }
        detail += ")";
        result.errors.push_back("generated boundary-scan IR is invalid: " + detail);
        return result;
    }
    // Every injected fault must be detected by at least one EXTEST vector; the
    // reported count is unique faults, not detections summed over patterns.
    result.detected_faults = 0;
    for (const BoardFault& fault : board.faults) {
        bool detected = false;
        for (const pattern::IrPattern& item : result.ir.patterns) {
            for (const pattern::FaultRef& ref : item.detects) {
                if (ref.name == fault.name) {
                    detected = true;
                }
            }
        }
        if (detected) {
            ++result.detected_faults;
        } else {
            result.errors.push_back("board fault '" + fault.name +
                                    "' is not detected by the generated EXTEST vectors");
        }
    }
    result.ok = result.errors.empty();
    return result;
}

std::string write_bscan_wgl(const pattern::PatternIr& ir, const std::string& module_name) {
    std::ostringstream out;
    out << "WGL\n";
    out << "// Generated by gmax; boundary-scan WGL subset over the canonical pattern IR.\n";
    out << "// pin-map " << ir.pin_map << " hash " << hex32(pattern::canonical_hash(ir)) << "\n";
    out << "module " << (module_name.empty() ? "bscan" : module_name) << ";\n";
    out << "signals ";
    for (std::size_t index = 0; index < ir.signals.size(); ++index) {
        if (index != 0) {
            out << ", ";
        }
        out << ir.signals[index].name;
    }
    out << ";\n";
    out << "waveform bscan {\n";
    if (!ir.timing_sets.empty()) {
        const pattern::TimingSet& timing = ir.timing_sets.front();
        out << "  period " << timing.period << "ns;\n";
        out << "  strobe " << timing.strobe << "ns;\n";
    }
    out << "}\n";
    for (const pattern::IrPattern& item : ir.patterns) {
        out << "pattern p" << item.id << " {\n";
        for (const pattern::Cycle& cycle : item.cycles) {
            out << "  V {";
            bool first = true;
            for (std::size_t index = 0; index < ir.signals.size(); ++index) {
                if (cycle.drive[index] == sim::Logic4::X) {
                    continue;
                }
                if (!first) {
                    out << "; ";
                }
                first = false;
                out << " " << ir.signals[index].name << " = "
                    << (cycle.drive[index] == sim::Logic4::One
                            ? "1"
                            : (cycle.drive[index] == sim::Logic4::Zero
                                   ? "0"
                                   : (cycle.drive[index] == sim::Logic4::Z ? "Z" : "X")));
            }
            out << " }\n";
            out << "  C {";
            first = true;
            for (std::size_t index = 0; index < ir.signals.size(); ++index) {
                if (cycle.compare[index] == 0) {
                    continue;
                }
                if (!first) {
                    out << "; ";
                }
                first = false;
                out << " " << ir.signals[index].name << " = "
                    << (cycle.expected[index] == sim::Logic4::One ? "1" : "0");
            }
            out << " }\n";
        }
        out << "}\n";
    }
    return out.str();
}

}  // namespace gmax::bscan
