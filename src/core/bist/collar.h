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
// The wrapper can register the functional port inputs for timing (pipeline
// stages). The BIST controller path stays direct because the WP-513 controller
// has no wait states and expects the combinational memory read contract. The
// SRAM intake and fault models belong to WP-511.

// Largest supported number of functional pipeline stages.
inline constexpr std::uint32_t kMaxWrapperPipelineStages = 4;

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

// One clock cycle of the functional port, used to drive the pipeline-aware
// model. With zero pipeline stages it is the same as the combinational view.
struct FunctionalCycle {
    bool enable = false;
    bool write = false;
    std::uint32_t address = 0;
    std::vector<std::uint8_t> write_data;

    friend bool operator==(const FunctionalCycle&, const FunctionalCycle&) = default;
};

// Behavioural model of the wrapper's data path around one macro array.
class CollarModel {
  public:
    explicit CollarModel(MemoryShape shape, std::uint32_t pipeline_stages = 0);

    void set_bist_enable(bool enabled);
    bool bist_enable() const;
    MemoryShape shape() const;
    std::uint32_t pipeline_stages() const;

    // Functional port. A write is refused when BIST mode is on. A read returns
    // the macro data in functional mode and all zeros in BIST mode.
    //
    // With zero pipeline stages these are combinational. With N > 0 stages,
    // functional_write enters the pipeline (it commits after N calls to
    // functional_cycle), and functional_read returns the data visible at the
    // pipeline output after shifting the supplied address in.
    bool functional_write(std::uint32_t address, const std::vector<std::uint8_t>& data);
    std::vector<std::uint8_t> functional_read(std::uint32_t address);

    // Runs one clock cycle of the functional pipeline and returns the read data
    // visible on func_rdata after it. In BIST mode the pipeline is held clear
    // and the return is all zeros. Out-of-range addresses return all zeros.
    std::vector<std::uint8_t> functional_cycle(const FunctionalCycle& cycle);

    // BIST controller port. A write is refused when functional mode is on. A
    // read returns the macro data in BIST mode and all zeros in functional mode.
    bool bist_write(std::uint32_t address, const std::vector<std::uint8_t>& data);
    std::vector<std::uint8_t> bist_read(std::uint32_t address);

    // Direct view of the shared macro array, for checks and inspection.
    const ArrayMemory& memory() const;

  private:
    MemoryShape shape_;
    ArrayMemory memory_;
    std::uint32_t pipeline_stages_ = 0;
    std::vector<FunctionalRequest> pipeline_;
    bool bist_enable_ = false;
};

// Gate count for one macro's collar wrapper, in two-input gate equivalents.
// The count excludes the BIST controller and the SRAM macro:
//   - bypass mux: (2 + address_bits + data_bits) 2:1 muxes (enable, write,
//     address, write data), 3 gate equivalents each;
//   - read isolation: data_bits AND gates on the functional read data path;
//   - pipeline: pipeline_stages * (2 + address_bits + data_bits) flops, 6 gate
//     equivalents each.
struct CollarGateCount {
    std::uint32_t address_bits = 0;
    std::uint32_t data_bits = 0;
    std::uint32_t pipeline_stages = 0;
    std::uint32_t bypass_mux_bits = 0;
    std::uint32_t bypass_mux_gates = 0;
    std::uint32_t read_isolation_gates = 0;
    std::uint32_t pipeline_flops = 0;
    std::uint32_t pipeline_gates = 0;
    std::uint32_t total_gates = 0;

    friend bool operator==(const CollarGateCount&, const CollarGateCount&) = default;
};

// Returns the gate count for `shape` and `pipeline_stages`. An invalid shape or
// a stage count above kMaxWrapperPipelineStages returns all-zero fields.
CollarGateCount collar_gate_count(MemoryShape shape, std::uint32_t pipeline_stages = 0);

// One deterministic report line for one macro:
//   collar: 2 address bits x 4 data bits, 1 pipeline stage(s): 76 gates
//   (mux 24, read isolation 4, pipeline 48)
std::string collar_gate_report(const CollarGateCount& count);

struct WrapperOptions {
    std::string module_name = "sram_bist_wrapper";
    std::string controller_module = "sram_bist_controller";
    // Functional port pipeline stages, 0..kMaxWrapperPipelineStages. The BIST
    // controller path is not pipelined.
    std::uint32_t pipeline_stages = 0;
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
