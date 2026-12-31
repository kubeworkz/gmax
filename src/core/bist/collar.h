#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/bist/march.h"

namespace gmax::bist {

// WP-512: collar and wrapper model for one SRAM macro. The wrapper holds the
// generated BIST controller and muxes its memory port onto the macro interface.
// When BIST mode is off, the functional port passes straight through
// (functional bypass). When BIST mode is on, the controller owns the macro port
// and the functional port is isolated.
//
// This is the first WP-512 slice: address/data/control muxing, functional-mode
// bypass, clock/reset pass-through and the BIST-mode pin model for one macro.
// The SRAM intake and fault models belong to WP-511; pipeline stages and the
// collar gate-count report are not part of this slice.

struct FunctionalRequest {
    bool enable = false;
    bool write = false;
    std::uint32_t address = 0;
    std::vector<std::uint8_t> write_data;

    friend bool operator==(const FunctionalRequest&, const FunctionalRequest&) = default;
};

struct BistRequest {
    bool enable = false;
    bool write = false;
    std::uint32_t address = 0;
    std::vector<std::uint8_t> write_data;

    friend bool operator==(const BistRequest&, const BistRequest&) = default;
};

struct MacroRequest {
    bool enable = false;
    bool write = false;
    std::uint32_t address = 0;
    std::vector<std::uint8_t> write_data;

    friend bool operator==(const MacroRequest&, const MacroRequest&) = default;
};

// Combinational mux from the functional port and the BIST controller port to
// the macro port. `bist_enable` selects the controller; when it is false the
// functional request passes through unchanged.
MacroRequest mux_macro_request(bool bist_enable, const FunctionalRequest& functional,
                               const BistRequest& bist);

// Behavioural model of the wrapper's data path around one macro array.
class CollarModel {
  public:
    explicit CollarModel(MemoryShape shape);

    void set_bist_enable(bool enabled);
    bool bist_enable() const;
    MemoryShape shape() const;

    // Functional port. A write is refused when BIST mode is on. A read returns
    // the macro data in functional mode and all zeros in BIST mode.
    bool functional_write(std::uint32_t address, const std::vector<std::uint8_t>& data);
    std::vector<std::uint8_t> functional_read(std::uint32_t address);

    // BIST controller port. A write is refused when functional mode is on. A
    // read returns the macro data in BIST mode and all zeros in functional mode.
    bool bist_write(std::uint32_t address, const std::vector<std::uint8_t>& data);
    std::vector<std::uint8_t> bist_read(std::uint32_t address);

    // Direct view of the shared macro array, for checks and inspection.
    const ArrayMemory& memory() const;

  private:
    MemoryShape shape_;
    ArrayMemory memory_;
    bool bist_enable_ = false;
};

struct WrapperOptions {
    std::string module_name = "sram_bist_wrapper";
    std::string controller_module = "sram_bist_controller";
};

struct WrapperRtl {
    bool ok = false;
    std::string text;
    std::vector<std::string> errors;
};

// Generates the Verilog-2001 wrapper module that instantiates the generated
// BIST controller and muxes its macro port against the functional port.
// `controller_module` must match the module name passed to generate_controller.
// The result carries one error per refused input; `text` is empty when refused.
WrapperRtl generate_wrapper(MemoryShape shape, const WrapperOptions& options = {});

}  // namespace gmax::bist
