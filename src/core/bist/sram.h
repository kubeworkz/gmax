#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/bist/march.h"
#include "core/db/db.h"
#include "core/db/memory.h"

namespace gmax::bist {

// WP-511: SRAM intake and memory fault models for one macro. The intake reads
// a per-macro JSON metadata document (name, geometry and pin names) and builds
// an `SramMacro`. `SramMemory` is the behavioural model behind that macro: it
// implements the WP-513 `MemoryBackend` interface and can inject the memory
// fault classes the plan names: stuck-at, transition, coupling and word-line.

// Pin names of one macro, used by later collar and netlist work. Defaults match
// the common `clk`, `en`, `we`, `addr`, `wdata`, `rdata` port set.
struct MacroPins {
    std::string clock = "clk";
    std::string enable = "en";
    std::string write_enable = "we";
    std::string address = "addr";
    std::string write_data = "wdata";
    std::string read_data = "rdata";

    friend bool operator==(const MacroPins&, const MacroPins&) = default;
};

// Per-macro metadata read by the intake.
struct SramMacro {
    std::string name;
    MemoryShape shape;
    MacroPins pins;

    friend bool operator==(const SramMacro& left, const SramMacro& right) {
        return left.name == right.name && left.shape.address_bits == right.shape.address_bits &&
               left.shape.data_bits == right.shape.data_bits && left.pins == right.pins;
    }
};

struct MacroIntakeResult {
    bool ok = false;
    SramMacro macro;
    std::vector<std::string> errors;
};

// Parses one macro metadata document:
//
//   {
//     "name": "sram_a",
//     "address_bits": 4,
//     "data_bits": 8,
//     "pins": {"clock": "clk", "enable": "en", "write_enable": "we",
//              "address": "addr", "write_data": "wdata", "read_data": "rdata"}
//   }
//
// `name`, `address_bits` and `data_bits` are required. `pins` is optional; an
// omitted pin keeps its default name, given pins must be non-empty identifiers.
// address_bits is 1..24 and data_bits is 1..256. Any error leaves `macro` empty
// and `ok` false.
MacroIntakeResult parse_macro(std::string_view text);
MacroIntakeResult read_macro_file(const std::string& path);

enum class FaultKind : std::uint8_t { StuckAt, Transition, Coupling, WordLine };
std::string_view fault_kind_name(FaultKind kind);

enum class CouplingEffect : std::uint8_t { Inversion, StuckAt0, StuckAt1 };
std::string_view coupling_effect_name(CouplingEffect effect);

enum class WordLineMode : std::uint8_t { StuckOpen, StuckHigh };
std::string_view word_line_mode_name(WordLineMode mode);

// One injected memory fault.
//
//   StuckAt    cell at (address, bit) reads and stores stuck_value.
//   Transition cell at (address, bit) fails a transition into stuck_value: a
//              write that changes the cell to stuck_value keeps the old value.
//   Coupling   a transition of the aggressor cell (aggressor_address,
//              aggressor_bit) applies `coupling` to the victim cell
//              (address, bit).
//   WordLine   the whole word at `address` is stuck open (writes ignored, reads
//              zero) or stuck high (every write to another word is also written
//              to this word).
struct MemoryFault {
    FaultKind kind = FaultKind::StuckAt;
    std::uint32_t address = 0;
    std::uint32_t bit = 0;
    // StuckAt value, or the blocked transition value for Transition (0 or 1).
    std::uint8_t stuck_value = 0;
    // Coupling aggressor cell.
    std::uint32_t aggressor_address = 0;
    std::uint32_t aggressor_bit = 0;
    CouplingEffect coupling = CouplingEffect::Inversion;
    WordLineMode word_line = WordLineMode::StuckOpen;

    friend bool operator==(const MemoryFault&, const MemoryFault&) = default;
};

MemoryFault stuck_at_fault(std::uint32_t address, std::uint32_t bit, std::uint8_t value);
MemoryFault transition_fault(std::uint32_t address, std::uint32_t bit, std::uint8_t blocked_value);
MemoryFault coupling_fault(std::uint32_t aggressor_address, std::uint32_t aggressor_bit,
                           std::uint32_t victim_address, std::uint32_t victim_bit,
                           CouplingEffect effect = CouplingEffect::Inversion);
MemoryFault word_line_fault(std::uint32_t address, WordLineMode mode);

// Behavioural memory model for one macro with optional injected faults.
//
// Write priority:
//   1. A word-line stuck-open address ignores the write completely.
//   2. Per cell, a stuck-at fault forces the stored value; otherwise a
//      transition fault keeps the old value when the write would enter its
//      blocked value.
//   3. Coupling effects on the written address are applied after the cell
//      values are stored, in fault order.
//   4. Each word-line stuck-high word also receives the same write, unless it
//      is the written address or itself stuck open.
// Reads return the stored values with stuck-at values forced and stuck-open
// words zeroed.
class SramMemory : public MemoryBackend {
  public:
    explicit SramMemory(SramMacro macro);
    explicit SramMemory(MemoryShape shape);

    const SramMacro& macro() const;
    MemoryShape shape() const;
    void add_fault(const MemoryFault& fault);
    const std::vector<MemoryFault>& faults() const;
    void clear_faults();

    void write(std::uint32_t address, const std::vector<std::uint8_t>& bits) override;
    void read(std::uint32_t address, std::vector<std::uint8_t>& bits) override;

  private:
    bool has_word_line(std::uint32_t address, WordLineMode mode) const;
    std::vector<std::uint8_t> next_cells(std::uint32_t address,
                                         const std::vector<std::uint8_t>& old,
                                         const std::vector<std::uint8_t>& bits) const;

    SramMacro macro_;
    ArrayMemory memory_;
    std::vector<MemoryFault> faults_;
};

// WP-511 design-database attachment. Converts intake metadata to and from the
// persisted database form. `attach_memory` checks that the macro module and its
// pins exist, insists on at least one instance and one BLACKBOX output gate for
// the read-data pin, replaces the macro module's BLACKBOX gates with MEMORY,
// stores the metadata and reflattens the database. A refused attach leaves the
// database unchanged.
db::MemoryMacro to_db_memory(const SramMacro& macro);
SramMacro from_db_memory(const db::MemoryMacro& memory);

struct MemoryAttachResult {
    bool ok = false;
    // Instances of the macro module found in the design.
    std::size_t instances = 0;
    // BLACKBOX gates converted to MEMORY in the flat netlist (per module gate
    // times the instance count).
    std::size_t gates = 0;
    std::vector<std::string> errors;
};

MemoryAttachResult attach_memory(db::DesignDb& database, const SramMacro& macro);

// Builds the behavioural model for the attached macro `macro_name` from its
// stored design-database metadata. Returns nullopt when the macro is not
// attached. The model starts with no injected faults; callers add faults to the
// returned `SramMemory`.
std::optional<SramMemory> memory_model(const db::DesignDb& database, std::string_view macro_name);

}  // namespace gmax::bist
