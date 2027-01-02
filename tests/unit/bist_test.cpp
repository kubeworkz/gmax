// WP-513: March engine and BIST controller. Covers the built-in sequences,
// programmable sequence parsing and formatting, address/data expansion, the
// CRC-32 signature, clean and faulty memory runs, and the generated controller
// RTL. Framework-free like the other unit tests.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/bist/controller.h"
#include "core/bist/march.h"

namespace bist = gmax::bist;

namespace {

int failures = 0;

void expect(const bool ok, const std::string_view what) {
    if (!ok) {
        std::cerr << "FAIL " << what << std::endl;
        ++failures;
    }
}

bool contains(const std::string& text, const std::string_view needle) {
    return text.find(needle) != std::string::npos;
}

// A memory backend that keeps one bit stuck at `stuck` regardless of writes.
class StuckAtMemory : public bist::MemoryBackend {
  public:
    StuckAtMemory(bist::MemoryShape shape, std::uint32_t address, std::uint32_t bit,
                  std::uint8_t stuck)
        : inner_(shape), address_(address), bit_(bit), stuck_(stuck) {}

    void write(std::uint32_t address, const std::vector<std::uint8_t>& bits) override {
        inner_.write(address, bits);
        if (address == address_) {
            inner_.set_cell(address_, bit_, stuck_);
        }
    }

    void read(std::uint32_t address, std::vector<std::uint8_t>& bits) override {
        inner_.read(address, bits);
        if (address == address_ && bit_ < bits.size()) {
            bits[bit_] = stuck_;
        }
    }

  private:
    bist::ArrayMemory inner_;
    std::uint32_t address_;
    std::uint32_t bit_;
    std::uint8_t stuck_;
};

// A memory backend where one bit ignores every write of 1: it can hold 0 but
// never makes the 0 -> 1 transition.
class NoRiseMemory : public bist::MemoryBackend {
  public:
    NoRiseMemory(bist::MemoryShape shape, std::uint32_t address, std::uint32_t bit)
        : inner_(shape), address_(address), bit_(bit) {}

    void write(std::uint32_t address, const std::vector<std::uint8_t>& bits) override {
        inner_.write(address, bits);
        if (address == address_) {
            inner_.set_cell(address_, bit_, 0);
        }
    }

    void read(std::uint32_t address, std::vector<std::uint8_t>& bits) override {
        inner_.read(address, bits);
        if (address == address_ && bit_ < bits.size()) {
            bits[bit_] = 0;
        }
    }

  private:
    bist::ArrayMemory inner_;
    std::uint32_t address_;
    std::uint32_t bit_;
};

std::vector<std::uint8_t> bits_of_text(const std::string_view text) {
    std::vector<std::uint8_t> bits;
    for (const char c : text) {
        const auto value = static_cast<unsigned char>(c);
        for (int bit = 0; bit < 8; ++bit) {
            bits.push_back(static_cast<std::uint8_t>((value >> bit) & 1u));
        }
    }
    return bits;
}

std::uint32_t crc_of_bits(const std::vector<std::uint8_t>& bits) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const std::uint8_t bit : bits) {
        crc = bist::crc32_bit(crc, bit);
    }
    return crc ^ 0xFFFFFFFFu;
}

void test_shape() {
    bist::MemoryShape shape;
    expect(!shape.valid(), "default shape is invalid");
    expect(shape.words() == 0, "default shape has no words");

    shape = {2, 4};
    expect(shape.valid(), "2x4 shape is valid");
    expect(shape.words() == 4, "2 address bits have 4 words");

    expect(!(bist::MemoryShape{0, 4}).valid(), "zero address bits is invalid");
    expect(!(bist::MemoryShape{25, 4}).valid(), "address bits above 24 is invalid");
    expect(!(bist::MemoryShape{2, 0}).valid(), "zero data bits is invalid");
    expect(!(bist::MemoryShape{2, 257}).valid(), "data bits above 256 is invalid");
    expect((bist::MemoryShape{24, 256}).valid(), "24x256 shape is the upper limit");
}

void test_built_ins() {
    const bist::MarchSequence mats = bist::mats_plus();
    expect(mats.name == "mats_plus", "MATS+ name");
    expect(mats.elements.size() == 3, "MATS+ has three elements");
    expect(mats.elements[0].direction == bist::MarchDirection::Either, "MATS+ M0 direction");
    expect(mats.elements[0].ops == std::vector<bist::MarchOp>{bist::MarchOp::Write0},
           "MATS+ M0 ops");
    expect(mats.elements[1].direction == bist::MarchDirection::Up, "MATS+ M1 direction");
    expect(mats.elements[1].ops ==
               std::vector<bist::MarchOp>{bist::MarchOp::Read0, bist::MarchOp::Write1},
           "MATS+ M1 ops");
    expect(mats.elements[2].direction == bist::MarchDirection::Down, "MATS+ M2 direction");
    expect(mats.elements[2].ops ==
               std::vector<bist::MarchOp>{bist::MarchOp::Read1, bist::MarchOp::Write0},
           "MATS+ M2 ops");

    const bist::MarchSequence c_minus = bist::march_c_minus();
    expect(c_minus.name == "march_c_minus", "March C- name");
    expect(c_minus.elements.size() == 6, "March C- has six elements");
    expect(c_minus.elements[0].direction == bist::MarchDirection::Either, "March C- M0 direction");
    expect(c_minus.elements[1].ops ==
               std::vector<bist::MarchOp>{bist::MarchOp::Read0, bist::MarchOp::Write1},
           "March C- M1 ops");
    expect(c_minus.elements[2].direction == bist::MarchDirection::Up, "March C- M2 direction");
    expect(c_minus.elements[2].ops ==
               std::vector<bist::MarchOp>{bist::MarchOp::Read1, bist::MarchOp::Write0},
           "March C- M2 ops");
    expect(c_minus.elements[3].direction == bist::MarchDirection::Down, "March C- M3 direction");
    expect(c_minus.elements[3].ops ==
               std::vector<bist::MarchOp>{bist::MarchOp::Read0, bist::MarchOp::Write1},
           "March C- M3 ops");
    expect(c_minus.elements[4].direction == bist::MarchDirection::Down, "March C- M4 direction");
    expect(c_minus.elements[4].ops ==
               std::vector<bist::MarchOp>{bist::MarchOp::Read1, bist::MarchOp::Write0},
           "March C- M4 ops");
    expect(c_minus.elements[5].direction == bist::MarchDirection::Either, "March C- M5 direction");
    expect(c_minus.elements[5].ops == std::vector<bist::MarchOp>{bist::MarchOp::Read0},
           "March C- M5 ops");

    const bist::MemoryShape shape{2, 4};  // 4 words
    expect(bist::operation_count(mats, shape) == 20, "MATS+ is 5n = 20 operations");
    expect(bist::operation_count(c_minus, shape) == 40, "March C- is 10n = 40 operations");
    expect(bist::validate(mats, shape).empty(), "MATS+ validates");
    expect(bist::validate(c_minus, shape).empty(), "March C- validates");
}

void test_parse_and_format() {
    const bist::MarchSequence mats = bist::mats_plus();
    const std::string mats_text = bist::format_sequence(mats);
    expect(mats_text == "march mats_plus\n"
                        "either: w0\n"
                        "up: r0 w1\n"
                        "down: r1 w0\n",
           "MATS+ formats to the canonical text");
    const bist::SequenceParseResult mats_parsed = bist::parse_sequence(mats_text);
    expect(mats_parsed.ok, "MATS+ text parses");
    expect(mats_parsed.sequence == mats, "MATS+ format/parse round trip");
    expect(bist::format_sequence(mats_parsed.sequence) == mats_text,
           "MATS+ formatted text is stable");

    const bist::MarchSequence built = bist::march_c_minus();
    const bist::SequenceParseResult built_parsed =
        bist::parse_sequence(bist::format_sequence(built));
    expect(built_parsed.ok && built_parsed.sequence == built, "March C- format/parse round trip");

    const std::string program = "# programmable sequence with a trailing comment\n"
                                "march custom.one\n"
                                "up: w0   # start low\n"
                                "either: r0 w1\n"
                                "down: r1 w0\n";
    const bist::SequenceParseResult parsed = bist::parse_sequence(program);
    expect(parsed.ok, "programmable sequence parses");
    if (parsed.ok) {
        expect(parsed.sequence.name == "custom.one", "programmable name");
        expect(parsed.sequence.elements.size() == 3, "programmable element count");
        expect(parsed.sequence.elements[0].direction == bist::MarchDirection::Up,
               "programmable first direction");
        expect(parsed.sequence.elements[1].direction == bist::MarchDirection::Either,
               "programmable second direction");
        expect(parsed.sequence.elements[2].direction == bist::MarchDirection::Down,
               "programmable third direction");
        expect(parsed.sequence.elements[2].ops.size() == 2, "programmable ops count");
        expect(bist::format_sequence(parsed.sequence) == "march custom.one\n"
                                                         "up: w0\n"
                                                         "either: r0 w1\n"
                                                         "down: r1 w0\n",
               "programmable canonical text");
    }

    const auto expect_error = [](const std::string_view text, const std::string_view needle,
                                 const std::string_view what) {
        const bist::SequenceParseResult bad = bist::parse_sequence(text);
        expect(!bad.ok, std::string(what) + " is refused");
        expect(bad.sequence.name.empty() && bad.sequence.elements.empty(),
               std::string(what) + " leaves no partial sequence");
        bool found = false;
        for (const std::string& error : bad.errors) {
            if (contains(error, needle)) {
                found = true;
            }
        }
        expect(found, std::string(what) + " reports '" + std::string(needle) + "'");
    };
    expect_error("up: w0\n", "before the 'march <name>' header", "element before header");
    expect_error("march\n", "line 1", "missing sequence name");
    expect_error("march bad name\nup: w0\n", "line 1", "name with a space");
    expect_error("march bad+name\nup: w0\n", "invalid sequence name", "name with '+'");
    expect_error("march x\nup: w0\nmarch y\n", "duplicate", "duplicate header");
    expect_error("march x\nsideways: r0\n", "unknown element direction", "unknown direction");
    expect_error("march x\nup:\n", "no operations", "element with no operations");
    expect_error("march x\nup: r0 r2\n", "unknown operation", "unknown operation");
    expect_error("march x\n", "no elements", "header only");
    expect_error("", "missing 'march <name>' header", "empty document");

    // An element with a bad op is refused as a whole; the line number is kept.
    const bist::SequenceParseResult line_error =
        bist::parse_sequence("march x\nup: r0\n\ndown: w0 z9\n");
    expect(!line_error.ok, "bad line is refused");
    bool line_four = false;
    for (const std::string& error : line_error.errors) {
        if (error.rfind("line 4:", 0) == 0) {
            line_four = true;
        }
    }
    expect(line_four, "parse error carries the 1-based line number");
}

void test_expansion() {
    const bist::SequenceParseResult parsed = bist::parse_sequence("march walk\n"
                                                                  "up: r0\n"
                                                                  "down: r1 w0\n"
                                                                  "either: w1\n");
    expect(parsed.ok, "expansion sequence parses");
    if (!parsed.ok) {
        return;
    }
    const bist::MemoryShape shape{2, 4};  // addresses 0..3
    const std::vector<bist::MarchOperation> expanded =
        bist::expand_sequence(parsed.sequence, shape);
    expect(expanded.size() == bist::operation_count(parsed.sequence, shape),
           "expansion size matches operation_count");
    expect(expanded.size() == 16, "custom sequence expands to 16 operations");
    if (expanded.size() != 16) {
        return;
    }
    const std::vector<bist::MarchOperation> expected = {
        {0, bist::MarchOp::Read0},  {1, bist::MarchOp::Read0},  {2, bist::MarchOp::Read0},
        {3, bist::MarchOp::Read0},  {3, bist::MarchOp::Read1},  {3, bist::MarchOp::Write0},
        {2, bist::MarchOp::Read1},  {2, bist::MarchOp::Write0}, {1, bist::MarchOp::Read1},
        {1, bist::MarchOp::Write0}, {0, bist::MarchOp::Read1},  {0, bist::MarchOp::Write0},
        {0, bist::MarchOp::Write1}, {1, bist::MarchOp::Write1}, {2, bist::MarchOp::Write1},
        {3, bist::MarchOp::Write1},
    };
    expect(expanded == expected, "expansion order matches up/down/either");

    expect(bist::expand_sequence(parsed.sequence, bist::MemoryShape{0, 4}).empty(),
           "invalid shape expands to nothing");
    expect(bist::operation_count(parsed.sequence, bist::MemoryShape{0, 4}) == 0,
           "invalid shape has zero operations");
}

void test_signature_helpers() {
    // CRC-32/ISO-HDLC check value for the ASCII string "123456789".
    const std::vector<std::uint8_t> bits = bits_of_text("123456789");
    expect(crc_of_bits(bits) == 0xCBF43926u, "bit-serial CRC-32 check value");
    std::uint32_t crc = 0xFFFFFFFFu;
    crc = bist::crc32_word(crc, bits);
    expect((crc ^ 0xFFFFFFFFu) == 0xCBF43926u, "crc32_word matches bit-serial check value");
    expect(bist::crc32_bit(0xFFFFFFFEu, 0) == 0x7FFFFFFFu, "crc32_bit zero feedback");
    expect(bist::crc32_bit(0u, 1) == 0xEDB88320u, "crc32_bit one feedback");
    expect(bist::crc32_bit(1u, 0) == 0xEDB88320u, "crc32_bit crc feedback");
}

void test_clean_runs() {
    const bist::MemoryShape shape{2, 4};  // 4 words, 4 data bits
    const bist::MarchSequence mats = bist::mats_plus();
    bist::ArrayMemory memory(shape);
    bist::MarchResult result = bist::run_march(mats, shape, memory);
    expect(result.ok, "MATS+ run is ok");
    expect(result.passed, "MATS+ passes on clean memory");
    expect(result.mismatches == 0 && !result.has_first_mismatch, "MATS+ has no mismatch");
    expect(result.operations == 20, "MATS+ runs 20 operations");
    expect(result.read_operations == 8, "MATS+ reads 8 times (two reads per word)");
    std::vector<std::uint8_t> expected_reads;
    for (int i = 0; i < 4 * 4; ++i) {
        expected_reads.push_back(0);
    }
    for (int i = 0; i < 4 * 4; ++i) {
        expected_reads.push_back(1);
    }
    expect(result.signature == crc_of_bits(expected_reads),
           "MATS+ signature matches the expected read stream");
    bool zero = true;
    for (std::uint32_t address = 0; address < 4; ++address) {
        for (std::uint32_t bit = 0; bit < 4; ++bit) {
            if (memory.cell(address, bit) != 0) {
                zero = false;
            }
        }
    }
    expect(zero, "MATS+ leaves every cell at 0");

    const bist::MarchSequence c_minus = bist::march_c_minus();
    bist::ArrayMemory c_memory(shape);
    const bist::MarchResult c_result = bist::run_march(c_minus, shape, c_memory);
    expect(c_result.ok && c_result.passed, "March C- passes on clean memory");
    expect(c_result.operations == 40, "March C- runs 40 operations");
    expect(c_result.read_operations == 20, "March C- reads 20 times (five reads per word)");
    expect(c_result.signature != result.signature,
           "March C- and MATS+ produce different signatures");
    bool c_zero = true;
    for (std::uint32_t address = 0; address < 4; ++address) {
        for (std::uint32_t bit = 0; bit < 4; ++bit) {
            if (c_memory.cell(address, bit) != 0) {
                c_zero = false;
            }
        }
    }
    expect(c_zero, "March C- leaves every cell at 0");
}

void test_fault_detection() {
    const bist::MemoryShape shape{2, 4};  // 4 words, 4 data bits

    // Stuck-at-1 at address 2, bit 1. Both sequences start with w0 and their
    // first read element is r0 ascending, so both report address 2 with Read0.
    for (const auto& item : std::vector<std::pair<std::string, bist::MarchSequence>>{
             {"MATS+", bist::mats_plus()}, {"March C-", bist::march_c_minus()}}) {
        bist::ArrayMemory clean_memory(shape);
        const bist::MarchResult clean = bist::run_march(item.second, shape, clean_memory);
        StuckAtMemory stuck(shape, 2, 1, 1);
        const bist::MarchResult faulty = bist::run_march(item.second, shape, stuck);
        expect(faulty.ok && !faulty.passed, item.first + " detects stuck-at-1");
        expect(faulty.mismatches > 0, item.first + " reports stuck-at-1 mismatches");
        expect(faulty.has_first_mismatch && faulty.first_mismatch_address == 2 &&
                   faulty.first_mismatch_op == bist::MarchOp::Read0,
               item.first + " reports the stuck-at-1 site");
        expect(faulty.signature != clean.signature, item.first + " stuck-at-1 moves the signature");
    }

    // A cell that cannot make the 0 -> 1 transition fails the r1 read.
    for (const auto& item : std::vector<std::pair<std::string, bist::MarchSequence>>{
             {"MATS+", bist::mats_plus()}, {"March C-", bist::march_c_minus()}}) {
        NoRiseMemory no_rise(shape, 1, 2);
        const bist::MarchResult faulty = bist::run_march(item.second, shape, no_rise);
        expect(faulty.ok && !faulty.passed, item.first + " detects a stuck-at-0 transition fault");
        expect(faulty.has_first_mismatch && faulty.first_mismatch_address == 1,
               item.first + " reports the transition fault address");
        expect(faulty.first_mismatch_op == bist::MarchOp::Read1,
               item.first + " reports the transition fault on Read1");
    }

    // Invalid inputs are refused without touching the backend.
    bist::ArrayMemory memory(shape);
    const bist::MarchSequence empty;
    const bist::MarchResult refused = bist::run_march(empty, shape, memory);
    expect(!refused.ok && !refused.error.empty(), "empty sequence is refused");
    expect(refused.operations == 0 && refused.signature == 0, "refused run reports nothing");
    const bist::MarchResult bad_shape =
        bist::run_march(bist::mats_plus(), bist::MemoryShape{0, 4}, memory);
    expect(!bad_shape.ok && !bad_shape.error.empty(), "invalid shape is refused");
}

void test_controller() {
    const bist::MemoryShape shape{2, 4};
    const bist::ControllerRtl mats = bist::generate_controller(bist::mats_plus(), shape);
    expect(mats.ok, "MATS+ controller generates");
    expect(!mats.text.empty(), "MATS+ controller has text");
    for (const std::string_view needle :
         {"module sram_bist_controller #(", "parameter integer ADDR_W = 2,",
          "parameter integer DATA_W = 4", "localparam integer ELEM_COUNT = 3;",
          "// Sequence: mats_plus", "20 operations per run", "function [31:0] crc32_bit;",
          "function [31:0] crc32_word;", "32'hEDB88320",
          "(mem_rdata & data_mask) !== expected_data", "reg phase;",
          "mem_en = busy && (phase == 1'b0);", "signature <= ~sig_next;", "endmodule"}) {
        expect(contains(mats.text, needle),
               std::string("MATS+ RTL contains '") + std::string(needle) + "'");
    }
    const bist::ControllerRtl mats_again = bist::generate_controller(bist::mats_plus(), shape);
    expect(mats_again.text == mats.text, "controller RTL is deterministic");

    bist::ControllerOptions options;
    options.module_name = "sram_bist_ctrl";
    const bist::ControllerRtl c_minus =
        bist::generate_controller(bist::march_c_minus(), shape, options);
    expect(c_minus.ok, "March C- controller generates");
    for (const std::string_view needle :
         {"module sram_bist_ctrl #(", "localparam integer ELEM_COUNT = 6;",
          "// Sequence: march_c_minus", "40 operations per run"}) {
        expect(contains(c_minus.text, needle),
               std::string("March C- RTL contains '") + std::string(needle) + "'");
    }

    // Single-element, single-op sequence is the narrowest register case.
    const bist::SequenceParseResult tiny = bist::parse_sequence("march tiny\nup: w0\n");
    expect(tiny.ok, "tiny sequence parses");
    const bist::ControllerRtl tiny_rtl = bist::generate_controller(tiny.sequence, shape);
    expect(tiny_rtl.ok, "tiny controller generates");
    expect(contains(tiny_rtl.text, "ELEM_W = 1") && contains(tiny_rtl.text, "STEP_W = 1"),
           "tiny controller uses 1-bit elem and step");

    bist::ControllerOptions bad_options;
    bad_options.module_name = "9bad";
    const bist::ControllerRtl bad_name =
        bist::generate_controller(bist::mats_plus(), shape, bad_options);
    expect(!bad_name.ok && !bad_name.errors.empty() && bad_name.text.empty(),
           "controller refuses an invalid module name");

    const bist::ControllerRtl bad_shape =
        bist::generate_controller(bist::mats_plus(), bist::MemoryShape{0, 4});
    expect(!bad_shape.ok && !bad_shape.errors.empty() && bad_shape.text.empty(),
           "controller refuses an invalid shape");
    const bist::ControllerRtl bad_sequence =
        bist::generate_controller(bist::MarchSequence{}, shape);
    expect(!bad_sequence.ok && !bad_sequence.errors.empty() && bad_sequence.text.empty(),
           "controller refuses an empty sequence");
}

}  // namespace

int main() {
    test_shape();
    test_built_ins();
    test_parse_and_format();
    test_expansion();
    test_signature_helpers();
    test_clean_runs();
    test_fault_detection();
    test_controller();
    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "bist: all checks passed" << std::endl;
    return 0;
}
