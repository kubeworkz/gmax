// WP-106 libFuzzer target for the Verilog reader: gmax reads gate-level Verilog
// through the pinned Yosys executable and then imports its write_json netlist
// here. The Yosys process itself is not fuzzed in-process; this target covers
// the importer that turns the Verilog reader's output into a design.

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/frontend/yosys.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, const std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    const gmax::frontend::ImportResult result = gmax::frontend::import_yosys_json(text, "top");
    (void)result;
    return 0;
}
