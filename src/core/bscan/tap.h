#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/bscan/cells.h"

namespace gmax::bscan {

// WP-502: the IEEE 1149.1 TAP controller, instruction register and data
// registers. The TAP has the 16-state controller, a configurable instruction
// register, EXTEST/SAMPLE/PRELOAD/IDCODE/BYPASS and the optional INTEST, CLAMP
// and HIGHZ instructions. The test-mode pins are the fixed top-level ports
// tck, tms, tdi, tdo and optional trst_n.

enum class TapState : std::uint8_t {
    TestLogicReset,
    RunTestIdle,
    SelectDrScan,
    CaptureDr,
    ShiftDr,
    Exit1Dr,
    PauseDr,
    Exit2Dr,
    UpdateDr,
    SelectIrScan,
    CaptureIr,
    ShiftIr,
    Exit1Ir,
    PauseIr,
    Exit2Ir,
    UpdateIr,
};

std::string_view tap_state_name(TapState state);
TapState tap_next(TapState state, bool tms);
bool tap_state_holds_bus(TapState state);

enum class Instruction : std::uint8_t {
    Extest,
    SamplePreload,
    Idcode,
    Bypass,
    Intest,
    Clamp,
    Highz,
};

std::string_view instruction_name(Instruction instruction);
std::string_view instruction_bsdl_name(Instruction instruction);

struct TapConfig {
    std::uint32_t ir_length = 4;
    std::uint32_t idcode = 0x1B9362CFu;
    bool has_idcode = true;
    bool has_intest = false;
    bool has_clamp = false;
    bool has_highz = false;

    std::string error() const;
};

std::optional<std::uint32_t> tap_opcode(const TapConfig& config, Instruction instruction);
std::optional<Instruction> tap_decode(const TapConfig& config, std::uint32_t opcode);
std::string tap_opcode_bits(std::uint32_t opcode, std::uint32_t length);
std::string tap_capture_value(const TapConfig& config);

// The TAP simulation model. A caller sets the parallel capture values before a
// capture edge (one bit per boundary cell, in BSR order) and observes the
// shifted TDO bit and the boundary update latch after an Update-DR. Cell 0 is
// nearest TDO: the shift register shifts right and TDI enters at the highest
// cell, so the first bit shifted out is cell 0.
class TapModel {
  public:
    TapModel(TapConfig config, std::vector<CellType> cells);

    TapConfig config() const { return config_; }
    void reset();
    // Sets the parallel values sampled on the next Capture-DR in the boundary
    // register. A vector shorter than the boundary register is padded with 0;
    // a longer vector is refused (the model keeps no unspecified bits).
    bool set_capture_values(const std::vector<bool>& values);
    // One rising TCK edge with the given TMS and TDI. Returns the TDO bit
    // sampled on the falling edge of the same TCK cycle.
    bool step(bool tms, bool tdi);

    TapState state() const { return state_; }
    Instruction instruction() const { return instruction_; }
    std::uint32_t ir_shift() const { return ir_shift_; }
    std::uint32_t idcode() const { return config_.idcode; }
    const std::vector<bool>& boundary_shift() const { return bsr_shift_; }
    const std::vector<bool>& boundary_update() const { return bsr_update_; }
    bool boundary_update_bit(std::size_t index) const;

  private:
    void enter_state(TapState next);
    std::uint32_t data_length() const;

    TapConfig config_;
    std::vector<CellType> cells_;
    std::vector<bool> capture_values_;
    std::vector<bool> bsr_shift_;
    std::vector<bool> bsr_update_;
    std::vector<bool> bypass_shift_;
    std::uint32_t idcode_shift_ = 0;
    std::uint32_t ir_shift_ = 0;
    TapState state_ = TapState::TestLogicReset;
    Instruction instruction_ = Instruction::Bypass;
};

}  // namespace gmax::bscan
