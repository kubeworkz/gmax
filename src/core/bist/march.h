#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gmax::bist {

// WP-513: the March engine. It holds the canonical description of a March test
// (direction, read/write operations), the two built-in sequences the plan names
// (MATS+ and March C-), a text form for programmable sequences, and the address,
// data and signature model the BIST controller implements in hardware.
//
// Memory fault models and the SRAM intake belong to WP-511; the collar and
// wrapper belong to WP-512. This module deliberately knows only geometry, an
// abstract memory backend and the March operations.

struct MemoryShape {
    std::uint32_t address_bits = 0;
    std::uint32_t data_bits = 0;

    // 1 << address_bits, or 0 when the shape is invalid or address_bits > 30.
    std::uint64_t words() const;
    // address_bits in 1..24 and data_bits in 1..256. A 24-bit depth is the
    // largest macro the plan's memory budget allows to be simulated in-process.
    bool valid() const;
};

enum class MarchOp : std::uint8_t { Write0, Write1, Read0, Read1 };

std::string_view march_op_name(MarchOp op);

// Either means any address order that visits every word once. Expansion and the
// generated controller use ascending order for it.
enum class MarchDirection : std::uint8_t { Up, Down, Either };

std::string_view march_direction_name(MarchDirection direction);

struct MarchElement {
    MarchDirection direction = MarchDirection::Up;
    std::vector<MarchOp> ops;

    friend bool operator==(const MarchElement&, const MarchElement&) = default;
};

struct MarchSequence {
    std::string name;
    std::vector<MarchElement> elements;

    friend bool operator==(const MarchSequence&, const MarchSequence&) = default;
};

// MATS+: { either(w0); up(r0, w1); down(r1, w0) } -- 5n operations.
MarchSequence mats_plus();
// March C-: { either(w0); up(r0, w1); up(r1, w0); down(r0, w1); down(r1, w0);
// either(r0) } -- 10n operations.
MarchSequence march_c_minus();

// Programmable sequence text form:
//
//   # comments start with '#'
//   march my_sequence
//   either: w0
//   up: r0 w1
//   down: r1 w0
//
// The `march <name>` header is the first content line; each following line is a
// direction (`up`, `down`, `either`) followed by a colon and one or more
// operations (`w0`, `w1`, `r0`, `r1`). Errors carry the 1-based line number.
struct SequenceParseResult {
    bool ok = false;
    MarchSequence sequence;
    std::vector<std::string> errors;
};

SequenceParseResult parse_sequence(std::string_view text);
std::string format_sequence(const MarchSequence& sequence);

// Shape and sequence checks shared by the simulator and the controller
// generator. Returns one error message per reason the pair is refused.
std::vector<std::string> validate(const MarchSequence& sequence, MemoryShape shape);

// Number of operations one run issues: sum over elements of ops * words. Zero
// for an invalid shape or sequence.
std::uint64_t operation_count(const MarchSequence& sequence, MemoryShape shape);

// One address/operation pair after element and address expansion. Provided for
// callers that need the vector stream (tests, report tools) rather than a run.
struct MarchOperation {
    std::uint32_t address = 0;
    MarchOp op = MarchOp::Read0;

    friend bool operator==(const MarchOperation&, const MarchOperation&) = default;
};

// Expands the whole sequence. The result can be large (10 * 2^24 entries for
// March C- on a 24-bit macro), so callers that only need to run the test use
// run_march, which streams the same expansion.
std::vector<MarchOperation> expand_sequence(const MarchSequence& sequence, MemoryShape shape);

// Memory backend for one run. `bits` has data_bits entries, each 0 or 1, bit 0
// first. Read returns the current data; Write replaces it.
class MemoryBackend {
  public:
    virtual ~MemoryBackend() = default;
    virtual void write(std::uint32_t address, const std::vector<std::uint8_t>& bits) = 0;
    virtual void read(std::uint32_t address, std::vector<std::uint8_t>& bits) = 0;
};

// Plain storage for one macro, initialized to all `initial` (0 or 1).
class ArrayMemory : public MemoryBackend {
  public:
    ArrayMemory(MemoryShape shape, std::uint8_t initial = 0);

    void write(std::uint32_t address, const std::vector<std::uint8_t>& bits) override;
    void read(std::uint32_t address, std::vector<std::uint8_t>& bits) override;
    std::uint8_t cell(std::uint32_t address, std::uint32_t bit) const;
    void set_cell(std::uint32_t address, std::uint32_t bit, std::uint8_t value);

  private:
    MemoryShape shape_;
    std::vector<std::uint8_t> cells_;
};

// The BIST signature is CRC-32/ISO-HDLC applied bit-serially to the read data in
// execution order: each read word contributes data_bits bits from bit 0 to
// data_bits-1. Initial value 0xFFFFFFFF, final XOR 0xFFFFFFFF. The generated
// controller computes the same value.
std::uint32_t crc32_bit(std::uint32_t crc, std::uint8_t bit);
std::uint32_t crc32_word(std::uint32_t crc, const std::vector<std::uint8_t>& bits);

struct MarchResult {
    bool ok = false;
    // Set when validate() or the memory backend size refused the run.
    std::string error;
    // True when no read operation returned a value other than its expected
    // background (all zeros for r0, all ones for r1).
    bool passed = true;
    std::uint64_t operations = 0;
    std::uint64_t read_operations = 0;
    // Number of read operations that mismatched, not the number of bad bits.
    std::uint64_t mismatches = 0;
    bool has_first_mismatch = false;
    std::uint32_t first_mismatch_address = 0;
    MarchOp first_mismatch_op = MarchOp::Read0;
    // CRC-32/ISO-HDLC over the read data stream, including the final XOR.
    std::uint32_t signature = 0;
};

// Runs the sequence over the backend. The signature is updated from the data the
// backend returns, so a failing read still contributes to the signature as the
// controller's MISR does.
MarchResult run_march(const MarchSequence& sequence, MemoryShape shape, MemoryBackend& memory);

}  // namespace gmax::bist
