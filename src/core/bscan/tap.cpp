#include "core/bscan/tap.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gmax::bscan {
namespace {

bool instruction_selects_boundary(const Instruction instruction) {
    return instruction == Instruction::Extest || instruction == Instruction::SamplePreload ||
           instruction == Instruction::Intest;
}

std::uint32_t opcode_mask(const std::uint32_t length) {
    return length >= 32 ? 0xFFFFFFFFu : ((1u << length) - 1u);
}

}  // namespace

std::string_view tap_state_name(const TapState state) {
    switch (state) {
    case TapState::TestLogicReset:
        return "test-logic-reset";
    case TapState::RunTestIdle:
        return "run-test-idle";
    case TapState::SelectDrScan:
        return "select-dr-scan";
    case TapState::CaptureDr:
        return "capture-dr";
    case TapState::ShiftDr:
        return "shift-dr";
    case TapState::Exit1Dr:
        return "exit1-dr";
    case TapState::PauseDr:
        return "pause-dr";
    case TapState::Exit2Dr:
        return "exit2-dr";
    case TapState::UpdateDr:
        return "update-dr";
    case TapState::SelectIrScan:
        return "select-ir-scan";
    case TapState::CaptureIr:
        return "capture-ir";
    case TapState::ShiftIr:
        return "shift-ir";
    case TapState::Exit1Ir:
        return "exit1-ir";
    case TapState::PauseIr:
        return "pause-ir";
    case TapState::Exit2Ir:
        return "exit2-ir";
    case TapState::UpdateIr:
        return "update-ir";
    }
    return "unknown";
}

TapState tap_next(const TapState state, const bool tms) {
    switch (state) {
    case TapState::TestLogicReset:
        return tms ? TapState::TestLogicReset : TapState::RunTestIdle;
    case TapState::RunTestIdle:
        return tms ? TapState::SelectDrScan : TapState::RunTestIdle;
    case TapState::SelectDrScan:
        return tms ? TapState::SelectIrScan : TapState::CaptureDr;
    case TapState::CaptureDr:
        return tms ? TapState::Exit1Dr : TapState::ShiftDr;
    case TapState::ShiftDr:
        return tms ? TapState::Exit1Dr : TapState::ShiftDr;
    case TapState::Exit1Dr:
        return tms ? TapState::UpdateDr : TapState::PauseDr;
    case TapState::PauseDr:
        return tms ? TapState::Exit2Dr : TapState::PauseDr;
    case TapState::Exit2Dr:
        return tms ? TapState::UpdateDr : TapState::ShiftDr;
    case TapState::UpdateDr:
        return tms ? TapState::SelectDrScan : TapState::RunTestIdle;
    case TapState::SelectIrScan:
        return tms ? TapState::TestLogicReset : TapState::CaptureIr;
    case TapState::CaptureIr:
        return tms ? TapState::Exit1Ir : TapState::ShiftIr;
    case TapState::ShiftIr:
        return tms ? TapState::Exit1Ir : TapState::ShiftIr;
    case TapState::Exit1Ir:
        return tms ? TapState::UpdateIr : TapState::PauseIr;
    case TapState::PauseIr:
        return tms ? TapState::Exit2Ir : TapState::PauseIr;
    case TapState::Exit2Ir:
        return tms ? TapState::UpdateIr : TapState::ShiftIr;
    case TapState::UpdateIr:
        return tms ? TapState::SelectDrScan : TapState::RunTestIdle;
    }
    return TapState::TestLogicReset;
}

bool tap_state_holds_bus(const TapState state) {
    return !(state == TapState::ShiftDr || state == TapState::ShiftIr) &&
           state != TapState::CaptureDr && state != TapState::CaptureIr;
}

std::string_view instruction_name(const Instruction instruction) {
    switch (instruction) {
    case Instruction::Extest:
        return "EXTEST";
    case Instruction::SamplePreload:
        return "SAMPLE/PRELOAD";
    case Instruction::Idcode:
        return "IDCODE";
    case Instruction::Bypass:
        return "BYPASS";
    case Instruction::Intest:
        return "INTEST";
    case Instruction::Clamp:
        return "CLAMP";
    case Instruction::Highz:
        return "HIGHZ";
    }
    return "BYPASS";
}

std::string_view instruction_bsdl_name(const Instruction instruction) {
    switch (instruction) {
    case Instruction::Extest:
        return "EXTEST";
    case Instruction::SamplePreload:
        return "SAMPLE";
    case Instruction::Idcode:
        return "IDCODE";
    case Instruction::Bypass:
        return "BYPASS";
    case Instruction::Intest:
        return "INTEST";
    case Instruction::Clamp:
        return "CLAMP";
    case Instruction::Highz:
        return "HIGHZ";
    }
    return "BYPASS";
}

std::string TapConfig::error() const {
    if (ir_length < 4 || ir_length > 31) {
        return "instruction register length must be 4..31";
    }
    if (has_idcode && idcode == 0) {
        return "IDCODE value must be non-zero";
    }
    return {};
}

std::optional<std::uint32_t> tap_opcode(const TapConfig& config, const Instruction instruction) {
    if (!config.error().empty()) {
        return std::nullopt;
    }
    switch (instruction) {
    case Instruction::Extest:
        return 0u;
    case Instruction::SamplePreload:
        return 1u;
    case Instruction::Idcode:
        return config.has_idcode ? std::optional<std::uint32_t>(2u) : std::nullopt;
    case Instruction::Intest:
        return config.has_intest ? std::optional<std::uint32_t>(3u) : std::nullopt;
    case Instruction::Clamp:
        return config.has_clamp ? std::optional<std::uint32_t>(4u) : std::nullopt;
    case Instruction::Highz:
        return config.has_highz ? std::optional<std::uint32_t>(5u) : std::nullopt;
    case Instruction::Bypass:
        return opcode_mask(config.ir_length);
    }
    return std::nullopt;
}

std::optional<Instruction> tap_decode(const TapConfig& config, const std::uint32_t opcode) {
    for (const Instruction instruction :
         {Instruction::Extest, Instruction::SamplePreload, Instruction::Idcode, Instruction::Intest,
          Instruction::Clamp, Instruction::Highz, Instruction::Bypass}) {
        const std::optional<std::uint32_t> code = tap_opcode(config, instruction);
        if (code.has_value() && *code == (opcode & opcode_mask(config.ir_length))) {
            return instruction;
        }
    }
    return std::nullopt;
}

std::string tap_opcode_bits(const std::uint32_t opcode, const std::uint32_t length) {
    std::string bits(length, '0');
    for (std::uint32_t bit = 0; bit < length && bit < 32; ++bit) {
        if (((opcode >> bit) & 1u) != 0) {
            bits[length - 1 - bit] = '1';
        }
    }
    return bits;
}

std::string tap_capture_value(const TapConfig& config) {
    // IEEE 1149.1 capture-IR pattern: the two least significant bits are 01.
    return tap_opcode_bits(config.ir_length >= 2 ? 1u : 0u, config.ir_length);
}

TapModel::TapModel(TapConfig config, std::vector<CellType> cells)
    : config_(config), cells_(std::move(cells)) {
    bsr_shift_.assign(cells_.size(), false);
    bsr_update_.assign(cells_.size(), false);
    capture_values_.assign(cells_.size(), false);
    bypass_shift_.assign(1, false);
    instruction_ = config_.has_idcode ? Instruction::Idcode : Instruction::Bypass;
}

void TapModel::reset() {
    state_ = TapState::TestLogicReset;
    instruction_ = config_.has_idcode ? Instruction::Idcode : Instruction::Bypass;
    ir_shift_ = 0;
    idcode_shift_ = 0;
    bsr_shift_.assign(cells_.size(), false);
    bsr_update_.assign(cells_.size(), false);
    capture_values_.assign(cells_.size(), false);
    bypass_shift_.assign(1, false);
}

bool TapModel::set_capture_values(const std::vector<bool>& values) {
    if (values.size() > cells_.size()) {
        return false;
    }
    capture_values_ = values;
    capture_values_.resize(cells_.size(), false);
    return true;
}

bool TapModel::boundary_update_bit(const std::size_t index) const {
    return index < bsr_update_.size() ? bsr_update_[index] : false;
}

std::uint32_t TapModel::data_length() const {
    if (instruction_selects_boundary(instruction_)) {
        return static_cast<std::uint32_t>(cells_.size());
    }
    if (instruction_ == Instruction::Idcode) {
        return 32;
    }
    return 1;
}

void TapModel::enter_state(const TapState next) {
    state_ = next;
    if (next == TapState::CaptureIr) {
        ir_shift_ = 1u;  // bit 0 = 1, bit 1 = 0, the rest 0
    } else if (next == TapState::UpdateIr) {
        const std::uint32_t opcode = ir_shift_ & opcode_mask(config_.ir_length);
        const std::optional<Instruction> decoded = tap_decode(config_, opcode);
        instruction_ = decoded.has_value() ? *decoded : Instruction::Bypass;
    } else if (next == TapState::CaptureDr) {
        if (instruction_selects_boundary(instruction_)) {
            bsr_shift_ = capture_values_;
            bsr_shift_.resize(cells_.size(), false);
        } else if (instruction_ == Instruction::Idcode) {
            idcode_shift_ = config_.idcode;
        } else {
            bypass_shift_.assign(1, false);
        }
    } else if (next == TapState::UpdateDr) {
        if (instruction_selects_boundary(instruction_)) {
            bsr_update_ = bsr_shift_;
        }
    }
}

bool TapModel::step(const bool tms, const bool tdi) {
    bool tdo = false;
    if (state_ == TapState::ShiftDr) {
        if (instruction_selects_boundary(instruction_)) {
            if (!bsr_shift_.empty()) {
                tdo = bsr_shift_[0];
                for (std::size_t index = 0; index + 1 < bsr_shift_.size(); ++index) {
                    bsr_shift_[index] = bsr_shift_[index + 1];
                }
                bsr_shift_.back() = tdi;
            }
        } else if (instruction_ == Instruction::Idcode) {
            tdo = (idcode_shift_ & 1u) != 0;
            idcode_shift_ = (idcode_shift_ >> 1) | (tdi ? 0x80000000u : 0u);
        } else {
            tdo = bypass_shift_[0];
            bypass_shift_[0] = tdi;
        }
    } else if (state_ == TapState::ShiftIr) {
        tdo = (ir_shift_ & 1u) != 0;
        ir_shift_ >>= 1;
        if (tdi) {
            ir_shift_ |= 1u << (config_.ir_length - 1);
        }
    }
    const TapState next = tap_next(state_, tms);
    enter_state(next);
    return tdo;
}

}  // namespace gmax::bscan
