#include "core/bscan/insert.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/bscan/drc.h"
#include "core/db/design.h"

namespace gmax::bscan {
namespace {

std::string net_name(const db::FlatNetlist& flat, const db::StringTable& strings,
                     const db::NetId net) {
    if (net == db::kInvalidId || net >= flat.net_count()) {
        return std::string();
    }
    const std::uint32_t name = flat.name_id[net];
    return name < strings.size() ? std::string(strings.at(name)) : std::string();
}

std::string sanitize_identifier(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_') {
            out.push_back(c);
        } else {
            out.push_back('_');
        }
    }
    if (out.empty()) {
        out = "cell";
    }
    if (out.front() >= '0' && out.front() <= '9') {
        out.insert(out.begin(), 'n');
    }
    return out;
}

std::string pad_id(const std::uint32_t value) {
    std::string text = std::to_string(value);
    while (text.size() < 6) {
        text.insert(text.begin(), '0');
    }
    return text;
}

db::Design materialize_design(const db::DesignDb& input) {
    const db::Design& original = input.design();
    const db::FlatNetlist& flat = input.flat();
    const db::StringTable& strings = input.strings();
    const db::Module* top = db::find_module(original, original.top);
    if (top != nullptr && original.instances.empty() && top->gates.size() == flat.gate_count()) {
        return original;
    }

    db::Design design;
    design.top = original.top;
    db::Module module;
    module.name = original.top;
    if (top != nullptr) {
        module.inputs = top->inputs;
        module.outputs = top->outputs;
    }
    for (db::GateId id = 0; id < flat.gate_count(); ++id) {
        db::Gate gate;
        gate.type = flat.type[id];
        gate.lib_cell = flat.lib_cell[id];
        gate.clock_edge = flat.clock_edge[id];
        for (std::uint32_t i = flat.fanin_begin[id]; i < flat.fanin_begin[id + 1]; ++i) {
            gate.fanins.push_back(net_name(flat, strings, flat.fanins[i]));
        }
        if (flat.out_net[id] != db::kInvalidId) {
            gate.out = net_name(flat, strings, flat.out_net[id]);
        }
        gate.name =
            "g" + pad_id(id) + "_" + (gate.out.empty() ? "n" : sanitize_identifier(gate.out));
        gate.enable = flat.enable[id] == db::kInvalidId ? std::string()
                                                        : net_name(flat, strings, flat.enable[id]);
        gate.async_clear = flat.async_clear[id] == db::kInvalidId
                               ? std::string()
                               : net_name(flat, strings, flat.async_clear[id]);
        gate.async_preset = flat.async_preset[id] == db::kInvalidId
                                ? std::string()
                                : net_name(flat, strings, flat.async_preset[id]);
        module.gates.push_back(std::move(gate));
    }
    design.modules.push_back(std::move(module));
    return design;
}

std::string unique_name(const std::string& base, std::set<std::string>& used) {
    std::string candidate = base;
    std::uint32_t suffix = 0;
    while (!used.insert(candidate).second) {
        ++suffix;
        candidate = base + "_" + std::to_string(suffix);
    }
    return candidate;
}

// WP-502: inserts the TAP controller and instruction register as primitive gates
// on the existing tck/tms/tdi/tdo and optional trst_n ports. The 16-state FSM is
// four state flops with next-state mux trees generated from tap_next(); the
// instruction register is an ir_length-bit shift register plus an update
// register; instruction decode gates drive the boundary-register test-mode nets
// bscan_capture, bscan_shift and bscan_update. tdo is driven by the TAP mux.
class TapBuilder {
  public:
    TapBuilder(db::Module& top, std::set<std::string>& used_gates, std::set<std::string>& used_nets,
               const TapConfig& tap, std::vector<std::string> bsr_capture_nets,
               std::vector<std::string> bsr_shift_in_nets)
        : top_(top), used_gates_(used_gates), used_nets_(used_nets), tap_(tap),
          bsr_capture_nets_(std::move(bsr_capture_nets)),
          bsr_shift_in_nets_(std::move(bsr_shift_in_nets)) {}

    bool build(std::vector<std::string>& errors) {
        for (const std::string_view name : {kTapTck, kTapTms, kTapTdi}) {
            if (std::find(top_.inputs.begin(), top_.inputs.end(), name) == top_.inputs.end()) {
                errors.push_back("TAP netlist insertion needs top input '" + std::string(name) +
                                 "'");
                return false;
            }
        }
        if (std::find(top_.outputs.begin(), top_.outputs.end(), kTapTdo) == top_.outputs.end()) {
            errors.push_back("TAP netlist insertion needs top output 'tdo'");
            return false;
        }
        tie0_ = add_gate(db::GateType::Tie0, "bscan_tap_tie0", {}, "bscan_tap_tie0");
        tie1_ = add_gate(db::GateType::Tie1, "bscan_tap_tie1", {}, "bscan_tap_tie1");
        const bool has_trst =
            std::find(top_.inputs.begin(), top_.inputs.end(), kTapTrstN) != top_.inputs.end();
        if (has_trst) {
            reset_ = add_gate(db::GateType::Not, "bscan_tap_reset", {std::string(kTapTrstN)},
                              "bscan_tap_reset");
        } else {
            reset_ = add_gate(db::GateType::Tie0, "bscan_tap_reset_tie", {}, "bscan_tap_reset");
        }
        for (int bit = 0; bit < 4; ++bit) {
            state_[bit] = reserve_net("bscan_tap_state_" + std::to_string(bit));
        }
        for (int bit = 0; bit < 4; ++bit) {
            std::array<bool, 5> assigned{};
            std::function<std::string(int)> build_bit = [&](const int pos) -> std::string {
                if (pos == 5) {
                    unsigned index = 0;
                    for (int j = 0; j < 5; ++j) {
                        if (assigned[static_cast<std::size_t>(j)]) {
                            index |= 1u << j;
                        }
                    }
                    const TapState current = static_cast<TapState>(index & 0xFu);
                    const TapState next = tap_next(current, assigned[4]);
                    const bool value = ((static_cast<unsigned>(next) >> bit) & 1u) != 0;
                    return value ? tie1_ : tie0_;
                }
                assigned[static_cast<std::size_t>(pos)] = true;
                const std::string high = build_bit(pos + 1);
                assigned[static_cast<std::size_t>(pos)] = false;
                const std::string low = build_bit(pos + 1);
                const std::string select =
                    pos < 4 ? state_[static_cast<std::size_t>(pos)] : std::string(kTapTms);
                return mux(high, low, select, "bscan_tap_next_" + std::to_string(bit));
            };
            const std::string next = build_bit(0);
            state_next_[static_cast<std::size_t>(bit)] = next;
            add_dff("bscan_tap_state_ff_" + std::to_string(bit), next, reset_,
                    state_[static_cast<std::size_t>(bit)]);
        }
        for (int bit = 0; bit < 4; ++bit) {
            const std::string base = "bscan_tap_state_n" + std::to_string(bit);
            state_inv_[static_cast<std::size_t>(bit)] =
                add_gate(db::GateType::Not, base, {state_[static_cast<std::size_t>(bit)]}, base);
            const std::string next_base = "bscan_tap_next_n" + std::to_string(bit);
            state_next_inv_[static_cast<std::size_t>(bit)] =
                add_gate(db::GateType::Not, next_base, {state_next_[static_cast<std::size_t>(bit)]},
                         next_base);
        }
        const std::string cap_dr = decode_state(TapState::CaptureDr);
        const std::string shift_dr = decode_state(TapState::ShiftDr);
        const std::string update_dr = decode_state(TapState::UpdateDr);
        const std::string shift_ir = decode_state(TapState::ShiftIr);
        const std::string next_cap_dr = decode_next_state(TapState::CaptureDr);
        const std::string next_cap_ir = decode_next_state(TapState::CaptureIr);
        const std::string next_update_ir = decode_next_state(TapState::UpdateIr);

        const std::size_t length = tap_.ir_length;
        std::vector<std::string> ir_shift(length);
        std::vector<std::string> ir_update(length);
        std::vector<std::string> ir_update_inv(length);
        for (std::size_t bit = 0; bit < length; ++bit) {
            ir_shift[bit] = reserve_net("bscan_ir_shift_" + std::to_string(bit));
            ir_update[bit] = reserve_net("bscan_ir_update_" + std::to_string(bit));
        }
        const std::string ir_capture_state =
            add_gate(db::GateType::Buf, "bscan_ir_capture", {next_cap_ir}, "bscan_ir_capture");
        const std::string ir_shift_state =
            add_gate(db::GateType::Buf, "bscan_ir_shift", {shift_ir}, "bscan_ir_shift");
        const std::string ir_update_state =
            add_gate(db::GateType::Buf, "bscan_ir_update", {next_update_ir}, "bscan_ir_update");
        for (std::size_t bit = 0; bit < length; ++bit) {
            const std::string shift_value =
                bit + 1 == length ? std::string(kTapTdi) : ir_shift[bit + 1];
            const std::string hold_shift = mux(shift_value, ir_shift[bit], ir_shift_state,
                                               "bscan_ir_shift_mux_" + std::to_string(bit));
            const std::string capture_bit = bit == 0 ? tie1_ : tie0_;
            const std::string next = mux(capture_bit, hold_shift, ir_capture_state,
                                         "bscan_ir_shift_next_" + std::to_string(bit));
            add_dff("bscan_ir_shift_ff_" + std::to_string(bit), next, reset_, ir_shift[bit]);
        }
        const std::uint32_t reset_opcode = (tap_.has_idcode ? tap_opcode(tap_, Instruction::Idcode)
                                                            : tap_opcode(tap_, Instruction::Bypass))
                                               .value_or(0u);
        for (std::size_t bit = 0; bit < length; ++bit) {
            const std::string next = mux(ir_shift[bit], ir_update[bit], ir_update_state,
                                         "bscan_ir_update_mux_" + std::to_string(bit));
            add_dff("bscan_ir_update_ff_" + std::to_string(bit), next, reset_, ir_update[bit],
                    ((reset_opcode >> bit) & 1u) != 0);
        }
        for (std::size_t bit = 0; bit < length; ++bit) {
            const std::string base = "bscan_ir_update_n_" + std::to_string(bit);
            ir_update_inv[bit] = add_gate(db::GateType::Not, base, {ir_update[bit]}, base);
        }
        const auto decode_instruction = [&](const Instruction instruction,
                                            const std::string& base) -> std::string {
            const std::optional<std::uint32_t> code = tap_opcode(tap_, instruction);
            if (!code.has_value()) {
                return tie0_;
            }
            std::vector<std::string> literals;
            literals.reserve(length);
            for (std::size_t bit = 0; bit < length; ++bit) {
                const bool value = ((*code >> bit) & 1u) != 0;
                literals.push_back(value ? ir_update[bit] : ir_update_inv[bit]);
            }
            return and_tree(std::move(literals), base);
        };
        std::vector<std::string> boundary_instructions;
        boundary_instructions.push_back(
            decode_instruction(Instruction::Extest, "bscan_ir_decode_extest"));
        boundary_instructions.push_back(
            decode_instruction(Instruction::SamplePreload, "bscan_ir_decode_sample"));
        if (tap_.has_intest) {
            boundary_instructions.push_back(
                decode_instruction(Instruction::Intest, "bscan_ir_decode_intest"));
        }
        const std::string select_boundary =
            or_tree(std::move(boundary_instructions), "bscan_select_boundary");

        add_to_net(db::GateType::And2, "bscan_capture_gate", {cap_dr, select_boundary},
                   "bscan_capture");
        const std::string shift_boundary = add_to_net(db::GateType::And2, "bscan_shift_gate",
                                                      {shift_dr, select_boundary}, "bscan_shift");
        add_to_net(db::GateType::And2, "bscan_update_gate", {update_dr, select_boundary},
                   "bscan_update");

        const std::string boundary_capture =
            and2(next_cap_dr, select_boundary, "bscan_bsr_capture");
        for (std::size_t index = 0; index < bsr_capture_nets_.size(); ++index) {
            const std::string out =
                index == 0 ? std::string("bscan_bsr_shift_out") : bsr_shift_in_nets_[index - 1];
            const std::string hold = mux(bsr_shift_in_nets_[index], out, shift_boundary,
                                         "bscan_bsr_shift_mux_" + std::to_string(index));
            const std::string next = mux(bsr_capture_nets_[index], hold, boundary_capture,
                                         "bscan_bsr_next_" + std::to_string(index));
            add_dff("bscan_bsr_shift_ff_" + std::to_string(index), next, reset_, out);
        }

        const std::string bypass_q = reserve_net("bscan_bypass_q");
        const std::string bypass_hold =
            mux(std::string(kTapTdi), bypass_q, shift_dr, "bscan_bypass_shift");
        const std::string bypass_next = mux(tie0_, bypass_hold, next_cap_dr, "bscan_bypass_next");
        add_dff("bscan_bypass_ff", bypass_next, reset_, bypass_q);
        std::string dr_nonboundary = bypass_q;
        if (tap_.has_idcode) {
            const std::string select_idcode =
                decode_instruction(Instruction::Idcode, "bscan_select_idcode");
            std::vector<std::string> idcode_shift(32);
            for (std::size_t bit = 0; bit < 32; ++bit) {
                idcode_shift[bit] = reserve_net("bscan_idcode_shift_" + std::to_string(bit));
            }
            const std::string idcode_capture =
                and2(next_cap_dr, select_idcode, "bscan_idcode_capture");
            for (std::size_t bit = 0; bit < 32; ++bit) {
                const std::string bit_value = ((tap_.idcode >> bit) & 1u) != 0 ? tie1_ : tie0_;
                const std::string shift_value =
                    bit == 31 ? std::string(kTapTdi) : idcode_shift[bit + 1];
                const std::string hold = mux(shift_value, idcode_shift[bit], shift_dr,
                                             "bscan_idcode_shift_mux_" + std::to_string(bit));
                const std::string next = mux(bit_value, hold, idcode_capture,
                                             "bscan_idcode_next_" + std::to_string(bit));
                add_dff("bscan_idcode_ff_" + std::to_string(bit), next, reset_, idcode_shift[bit]);
            }
            dr_nonboundary = mux(idcode_shift[0], bypass_q, select_idcode, "bscan_dr_nonboundary");
        }
        const std::string dr_value =
            mux("bscan_bsr_shift_out", dr_nonboundary, select_boundary, "bscan_dr_value");
        add_to_net(db::GateType::Mux2, "bscan_tap_tdo_mux", {ir_shift[0], dr_value, ir_shift_state},
                   std::string(kTapTdo));
        return true;
    }

  private:
    std::string reserve_net(const std::string& base) { return unique_name(base, used_nets_); }

    std::string add_gate(const db::GateType type, const std::string& gate_base,
                         std::vector<std::string> fanins, const std::string& out_base) {
        db::Gate gate;
        gate.type = type;
        gate.name = unique_name(gate_base, used_gates_);
        gate.fanins = std::move(fanins);
        gate.out = unique_name(out_base, used_nets_);
        const std::string out = gate.out;
        top_.gates.push_back(std::move(gate));
        return out;
    }

    std::string add_to_net(const db::GateType type, const std::string& gate_base,
                           std::vector<std::string> fanins, const std::string& exact_out) {
        db::Gate gate;
        gate.type = type;
        gate.name = unique_name(gate_base, used_gates_);
        gate.fanins = std::move(fanins);
        gate.out = exact_out;
        top_.gates.push_back(std::move(gate));
        return exact_out;
    }

    std::string mux(const std::string& high, const std::string& low, const std::string& select,
                    const std::string& base) {
        return add_gate(db::GateType::Mux2, base, {high, low, select}, base);
    }

    std::string and2(const std::string& left, const std::string& right, const std::string& base) {
        return add_gate(db::GateType::And2, base, {left, right}, base);
    }

    std::string and_tree(std::vector<std::string> inputs, const std::string& base) {
        while (inputs.size() > 1) {
            std::vector<std::string> next;
            for (std::size_t i = 0; i < inputs.size(); i += 2) {
                if (i + 1 < inputs.size()) {
                    next.push_back(and2(inputs[i], inputs[i + 1], base));
                } else {
                    next.push_back(inputs[i]);
                }
            }
            inputs = std::move(next);
        }
        return inputs.empty() ? tie1_ : inputs[0];
    }

    std::string or_tree(std::vector<std::string> inputs, const std::string& base) {
        while (inputs.size() > 1) {
            std::vector<std::string> next;
            for (std::size_t i = 0; i < inputs.size(); i += 2) {
                if (i + 1 < inputs.size()) {
                    next.push_back(
                        add_gate(db::GateType::Or2, base, {inputs[i], inputs[i + 1]}, base));
                } else {
                    next.push_back(inputs[i]);
                }
            }
            inputs = std::move(next);
        }
        return inputs.empty() ? tie0_ : inputs[0];
    }

    std::string decode_state(const TapState state) {
        const std::string base =
            "bscan_tap_is_" + sanitize_identifier(std::string(tap_state_name(state)));
        std::vector<std::string> literals;
        for (int bit = 0; bit < 4; ++bit) {
            const bool value = ((static_cast<unsigned>(state) >> bit) & 1u) != 0;
            literals.push_back(value ? state_[static_cast<std::size_t>(bit)]
                                     : state_inv_[static_cast<std::size_t>(bit)]);
        }
        return and_tree(std::move(literals), base);
    }

    std::string decode_next_state(const TapState state) {
        const std::string base =
            "bscan_tap_next_is_" + sanitize_identifier(std::string(tap_state_name(state)));
        std::vector<std::string> literals;
        for (int bit = 0; bit < 4; ++bit) {
            const bool value = ((static_cast<unsigned>(state) >> bit) & 1u) != 0;
            literals.push_back(value ? state_next_[static_cast<std::size_t>(bit)]
                                     : state_next_inv_[static_cast<std::size_t>(bit)]);
        }
        return and_tree(std::move(literals), base);
    }

    void add_dff(const std::string& gate_base, const std::string& data, const std::string& reset,
                 const std::string& exact_out, const bool reset_one = false) {
        db::Gate gate;
        gate.type = db::GateType::Dff;
        gate.name = unique_name(gate_base, used_gates_);
        gate.fanins = {data, std::string(kTapTck), reset};
        if (reset_one) {
            gate.async_preset = reset;
        } else {
            gate.async_clear = reset;
        }
        gate.out = exact_out;
        top_.gates.push_back(std::move(gate));
    }

    db::Module& top_;
    std::set<std::string>& used_gates_;
    std::set<std::string>& used_nets_;
    const TapConfig& tap_;
    std::vector<std::string> bsr_capture_nets_;
    std::vector<std::string> bsr_shift_in_nets_;
    std::string tie0_;
    std::string tie1_;
    std::string reset_;
    std::array<std::string, 4> state_;
    std::array<std::string, 4> state_inv_;
    std::array<std::string, 4> state_next_;
    std::array<std::string, 4> state_next_inv_;
};

std::string json_escape(const std::string_view text) {
    std::string out;
    out.push_back('"');
    for (const char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
        }
        if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c < 0x20) {
            constexpr char kHex[] = "0123456789abcdef";
            out += "\\u00";
            out.push_back(kHex[(c >> 4) & 0x0Fu]);
            out.push_back(kHex[c & 0x0Fu]);
        } else {
            out.push_back(raw);
        }
    }
    out.push_back('"');
    return out;
}

std::string hex32(const std::uint32_t value) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string out(8, '0');
    for (int i = 0; i < 8; ++i) {
        out[static_cast<std::size_t>(7 - i)] = kHex[(value >> (i * 4)) & 0x0Fu];
    }
    return out;
}

}  // namespace

NetlistInsertResult insert_bsr_netlist(const db::DesignDb& input, const PackageMap& package,
                                       const BsrInsertOptions& options) {
    NetlistInsertResult result;
    if (const std::string error = options.tap.error(); !error.empty()) {
        result.errors.push_back(error);
        return result;
    }

    // A design that already carries boundary cells is not inserted a second
    // time: the cell gates and BSR records would be duplicated.
    for (const db::Module& module : input.design().modules) {
        for (const db::Gate& gate : module.gates) {
            if (gate.type == db::GateType::BoundaryCell) {
                result.errors.push_back("design already contains boundary cell gate '" + gate.name +
                                        "'");
                return result;
            }
        }
    }

    const BsrResult bsr = insert_bsr(input.design(), package);
    if (!bsr.ok) {
        result.errors = bsr.errors;
        return result;
    }
    const Report drc = run_drc(input.design(), package, options.tap, {});
    if (!drc.clean) {
        for (const drc::Finding& finding : drc.findings) {
            if (!finding.waived && finding.severity == drc::Severity::Error) {
                result.errors.push_back(finding.rule + ' ' + finding.subject + ": " +
                                        finding.message);
            }
        }
        if (result.errors.empty()) {
            result.errors.push_back("boundary-scan DRC is not clean");
        }
        return result;
    }

    result.database = input;
    result.database.design() = materialize_design(input);
    result.database.boundary() = db::BoundaryNetlist{};
    const std::string top_name = result.database.design().top;
    db::Module* top = nullptr;
    for (db::Module& module : result.database.design().modules) {
        if (module.name == top_name) {
            top = &module;
            break;
        }
    }
    if (top == nullptr) {
        result.errors.push_back("top module '" + top_name + "' is not defined");
        return result;
    }

    std::set<std::string> used_nets(top->inputs.begin(), top->inputs.end());
    used_nets.insert(top->outputs.begin(), top->outputs.end());
    std::set<std::string> used_gates;
    for (const db::Gate& gate : top->gates) {
        used_gates.insert(gate.name);
        for (const std::string& fanin : gate.fanins) {
            used_nets.insert(fanin);
        }
        if (!gate.out.empty()) {
            used_nets.insert(gate.out);
        }
    }

    const std::string capture_net = "bscan_capture";
    const std::string shift_net = "bscan_shift";
    const std::string update_net = "bscan_update";
    for (const std::string& name : {capture_net, shift_net, update_net}) {
        if (used_nets.count(name) != 0) {
            result.errors.push_back("test-mode net '" + name + "' already exists");
            return result;
        }
        used_nets.insert(name);
    }
    if (used_nets.count("bscan_bsr_shift_out") != 0) {
        result.errors.push_back("shift-chain net 'bscan_bsr_shift_out' already exists");
        return result;
    }
    used_nets.insert("bscan_bsr_shift_out");

    const std::vector<BoundaryCell>& cells = bsr.bsr.cells;
    const std::size_t count = cells.size();
    std::vector<std::string> core(count);
    std::vector<std::string> gate_names(count);
    std::vector<std::string> shift_in(count);
    for (std::size_t index = 0; index < count; ++index) {
        const BoundaryCell& cell = cells[index];
        core[index] = unique_name(cell.port + "_core", used_nets);
        gate_names[index] = unique_name("bcell_" + sanitize_identifier(cell.port), used_gates);
        if (index + 1 == count) {
            shift_in[index] = std::string(kTapTdi);
            continue;
        }
        shift_in[index] = "bscan_shift_in_" + std::to_string(index + 1);
        if (used_nets.count(shift_in[index]) != 0) {
            result.errors.push_back("shift-chain net '" + shift_in[index] + "' already exists");
            return result;
        }
        used_nets.insert(shift_in[index]);
    }

    std::map<std::string, std::string> input_rename;
    std::map<std::string, std::string> output_rename;
    std::vector<std::string> output_core(count);
    std::vector<bool> has_output(count, false);
    for (std::size_t index = 0; index < count; ++index) {
        const BoundaryCell& cell = cells[index];
        if (cell.direction == PinDirection::Input) {
            input_rename[cell.port] = core[index];
        } else {
            output_rename[cell.port] = core[index];
            has_output[index] = true;
        }
    }

    // Every output/bidir pad must have one driver in the flattened design.
    for (std::size_t index = 0; index < count; ++index) {
        if (!has_output[index]) {
            continue;
        }
        const BoundaryCell& cell = cells[index];
        const db::Gate* driver = nullptr;
        for (const db::Gate& gate : top->gates) {
            if (gate.out == cell.port) {
                if (driver != nullptr) {
                    result.errors.push_back("output port '" + cell.port +
                                            "' has more than one driver");
                    break;
                }
                driver = &gate;
            }
        }
        if (driver == nullptr && result.errors.empty()) {
            result.errors.push_back("output port '" + cell.port + "' has no driver");
        }
    }
    if (!result.errors.empty()) {
        return result;
    }

    const auto rename_net = [&](const std::string& name) -> std::string {
        if (const auto it = input_rename.find(name); it != input_rename.end()) {
            return it->second;
        }
        const auto out_it = output_rename.find(name);
        return out_it == output_rename.end() ? name : out_it->second;
    };
    for (db::Gate& gate : top->gates) {
        if (const auto it = output_rename.find(gate.out); it != output_rename.end()) {
            gate.out = it->second;
        }
        for (std::string& fanin : gate.fanins) {
            fanin = rename_net(fanin);
        }
    }

    // WP-502: the TAP takes over the tdo pad. Keep the original functional tdo
    // driver on a core net so the TAP mux has the only tdo driver.
    std::string tdo_core;
    for (db::Gate& gate : top->gates) {
        if (gate.out == std::string(kTapTdo)) {
            if (tdo_core.empty()) {
                tdo_core = unique_name("tdo_core", used_nets);
            }
            gate.out = tdo_core;
        }
    }
    if (!tdo_core.empty()) {
        for (db::Gate& gate : top->gates) {
            for (std::string& fanin : gate.fanins) {
                if (fanin == std::string(kTapTdo)) {
                    fanin = tdo_core;
                }
            }
        }
    }

    db::BoundaryNetlist boundary;
    boundary.package = package.package;
    std::vector<std::string> bsr_capture_nets(count);
    for (std::size_t index = 0; index < count; ++index) {
        const BoundaryCell& cell = cells[index];
        db::Gate gate;
        gate.type = db::GateType::BoundaryCell;
        gate.name = gate_names[index];
        if (cell.direction == PinDirection::Input) {
            gate.fanins = {cell.port, capture_net, shift_net, update_net, shift_in[index]};
            gate.out = core[index];
            bsr_capture_nets[index] = cell.port;
        } else {
            gate.fanins = {core[index], capture_net, shift_net, update_net, shift_in[index]};
            gate.out = cell.port;
            bsr_capture_nets[index] = core[index];
        }
        if (cell.control_index >= 0 && static_cast<std::size_t>(cell.control_index) < count) {
            gate.fanins.push_back(core[static_cast<std::size_t>(cell.control_index)]);
        }
        top->gates.push_back(std::move(gate));

        db::BoundaryCellRecord record;
        record.index = cell.index;
        record.gate = gate_names[index];
        record.pin = cell.pin;
        record.port = cell.port;
        record.direction = std::string(pin_direction_name(cell.direction));
        record.cell_type = std::string(cell_type_name(cell.cell));
        record.control_port = cell.control_port;
        record.control_index = cell.control_index;
        record.is_control = cell.is_control;
        boundary.cells.push_back(std::move(record));
    }
    result.database.boundary() = std::move(boundary);

    TapBuilder tap_builder(*top, used_gates, used_nets, options.tap, std::move(bsr_capture_nets),
                           std::move(shift_in));
    if (!tap_builder.build(result.errors)) {
        return result;
    }

    const db::Status flattened = result.database.flatten();
    if (!flattened.ok()) {
        result.errors.push_back("cannot flatten the boundary-inserted design: " +
                                flattened.message());
        return result;
    }
    result.bsr = bsr.bsr;
    result.bsr_hash = bsr_hash(bsr.bsr);
    result.cells = count;
    result.tap_inserted = true;
    result.ir_length = options.tap.ir_length;
    result.ok = true;
    return result;
}

std::string insert_report_json(const NetlistInsertResult& result, const PackageMap& package) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax-bscan-insert-1\"";
    out << ",\"ok\":" << (result.ok ? "true" : "false");
    out << ",\"package\":" << json_escape(package.package);
    out << ",\"boundary_length\":" << result.cells;
    out << ",\"hash\":" << json_escape(hex32(result.bsr_hash));
    out << ",\"tap\":" << (result.tap_inserted ? "true" : "false");
    out << ",\"ir_length\":" << result.ir_length;
    out << ",\"cells\":[";
    const std::vector<db::BoundaryCellRecord>& records = result.database.boundary().cells;
    for (std::size_t index = 0; index < records.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const db::BoundaryCellRecord& cell = records[index];
        out << "{\"index\":" << cell.index;
        out << ",\"gate\":" << json_escape(cell.gate);
        out << ",\"pin\":" << json_escape(cell.pin);
        out << ",\"port\":" << json_escape(cell.port);
        out << ",\"direction\":" << json_escape(cell.direction);
        out << ",\"cell\":" << json_escape(cell.cell_type);
        out << ",\"control\":" << json_escape(cell.control_port);
        out << ",\"control_index\":" << cell.control_index;
        out << ",\"is_control\":" << (cell.is_control ? "true" : "false");
        out << '}';
    }
    out << "],\"errors\":[";
    for (std::size_t index = 0; index < result.errors.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        out << json_escape(result.errors[index]);
    }
    out << "]}";
    return out.str();
}

}  // namespace gmax::bscan
