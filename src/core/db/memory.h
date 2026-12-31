#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace gmax::db {

// WP-511: persisted per-macro SRAM metadata attached to the design database.
// The same fields as the SRAM intake (`bist::SramMacro`) live here so the
// database does not depend on the BIST package. A macro name matches the
// design module whose BLACKBOX gates were replaced by behavioural MEMORY gates.
struct MemoryPins {
    std::string clock = "clk";
    std::string enable = "en";
    std::string write_enable = "we";
    std::string address = "addr";
    std::string write_data = "wdata";
    std::string read_data = "rdata";

    friend bool operator==(const MemoryPins&, const MemoryPins&) = default;
};

struct MemoryMacro {
    std::string name;
    std::uint32_t address_bits = 0;
    std::uint32_t data_bits = 0;
    MemoryPins pins;

    friend bool operator==(const MemoryMacro&, const MemoryMacro&) = default;
};

// Basic persisted-metadata validity. The intake checks identifier spelling;
// the database form checks the shape bounds and non-empty names.
inline bool valid_memory_macro(const MemoryMacro& macro) {
    return !macro.name.empty() && macro.address_bits >= 1 && macro.address_bits <= 24 &&
           macro.data_bits >= 1 && macro.data_bits <= 256 && !macro.pins.clock.empty() &&
           !macro.pins.enable.empty() && !macro.pins.write_enable.empty() &&
           !macro.pins.address.empty() && !macro.pins.write_data.empty() &&
           !macro.pins.read_data.empty();
}

}  // namespace gmax::db
