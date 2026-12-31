// WP-511: SRAM intake and memory fault models for one macro. Covers the JSON
// macro metadata intake, the per-macro model, stuck-at, transition, coupling and
// word-line fault injection, and detection of each class by the March engine.
// Framework-free like the other unit tests.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "core/bist/march.h"
#include "core/bist/sram.h"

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

bool has_error(const bist::MacroIntakeResult& result, const std::string_view needle) {
    for (const std::string& error : result.errors) {
        if (contains(error, needle)) {
            return true;
        }
    }
    return false;
}

bist::MemoryShape small_shape() { return bist::MemoryShape{2, 4}; }  // 4 words, 4 bits

void test_intake() {
    const std::string full = "{\n"
                             "  \"name\": \"sram_a\",\n"
                             "  \"address_bits\": 2,\n"
                             "  \"data_bits\": 4,\n"
                             "  \"pins\": {\n"
                             "    \"clock\": \"clk_i\",\n"
                             "    \"enable\": \"en_i\",\n"
                             "    \"write_enable\": \"we_i\",\n"
                             "    \"address\": \"addr_i\",\n"
                             "    \"write_data\": \"wdata_i\",\n"
                             "    \"read_data\": \"rdata_i\"\n"
                             "  }\n"
                             "}\n";
    const bist::MacroIntakeResult parsed = bist::parse_macro(full);
    expect(parsed.ok && parsed.errors.empty(), "full macro document parses");
    if (parsed.ok) {
        expect(parsed.macro.name == "sram_a", "macro name");
        expect(parsed.macro.shape.address_bits == 2 && parsed.macro.shape.data_bits == 4,
               "macro shape");
        expect(parsed.macro.pins.clock == "clk_i" && parsed.macro.pins.enable == "en_i" &&
                   parsed.macro.pins.write_enable == "we_i" &&
                   parsed.macro.pins.address == "addr_i" &&
                   parsed.macro.pins.write_data == "wdata_i" &&
                   parsed.macro.pins.read_data == "rdata_i",
               "macro pin names");
    }

    const bist::MacroIntakeResult defaults =
        bist::parse_macro("{\"name\":\"sram_b\",\"address_bits\":3,\"data_bits\":8}");
    expect(defaults.ok, "document without pins parses");
    if (defaults.ok) {
        expect(defaults.macro.pins == bist::MacroPins{}, "omitted pins keep the defaults");
    }

    const bist::MacroIntakeResult partial =
        bist::parse_macro("{\"name\":\"sram_c\",\"address_bits\":1,\"data_bits\":1,"
                          "\"pins\":{\"clock\":\"ck\"}}");
    expect(partial.ok, "document with one pin parses");
    if (partial.ok) {
        expect(partial.macro.pins.clock == "ck" && partial.macro.pins.enable == "en",
               "given pin overrides only that pin");
    }

    const auto expect_error = [](const std::string& text, const std::string_view needle,
                                 const std::string_view what) {
        const bist::MacroIntakeResult bad = bist::parse_macro(text);
        expect(!bad.ok, std::string(what) + " is refused");
        expect(bad.macro.name.empty() && bad.macro.shape.address_bits == 0 &&
                   bad.macro.shape.data_bits == 0,
               std::string(what) + " leaves an empty macro");
        expect(has_error(bad, needle),
               std::string(what) + " reports '" + std::string(needle) + "'");
    };
    expect_error("{", "invalid JSON", "broken JSON");
    expect_error("[]", "JSON object", "array document");
    expect_error("{\"address_bits\":2,\"data_bits\":4}", "missing required field 'name'",
                 "missing name");
    expect_error("{\"name\":\"\",\"address_bits\":2,\"data_bits\":4}",
                 "field 'name' must be a non-empty identifier", "empty name");
    expect_error("{\"name\":\"bad-name\",\"address_bits\":2,\"data_bits\":4}",
                 "field 'name' must be a non-empty identifier", "bad name");
    expect_error("{\"name\":\"x\",\"data_bits\":4}", "missing required field 'address_bits'",
                 "missing address_bits");
    expect_error("{\"name\":\"x\",\"address_bits\":2}", "missing required field 'data_bits'",
                 "missing data_bits");
    expect_error("{\"name\":\"x\",\"address_bits\":0,\"data_bits\":4}",
                 "field 'address_bits' must be in 1..24", "zero address_bits");
    expect_error("{\"name\":\"x\",\"address_bits\":25,\"data_bits\":4}",
                 "field 'address_bits' must be in 1..24", "address_bits above 24");
    expect_error("{\"name\":\"x\",\"address_bits\":2,\"data_bits\":0}",
                 "field 'data_bits' must be in 1..256", "zero data_bits");
    expect_error("{\"name\":\"x\",\"address_bits\":2,\"data_bits\":257}",
                 "field 'data_bits' must be in 1..256", "data_bits above 256");
    expect_error("{\"name\":\"x\",\"address_bits\":2.5,\"data_bits\":4}",
                 "field 'address_bits' must be an integer", "non-integer address_bits");
    expect_error("{\"name\":\"x\",\"address_bits\":\"2\",\"data_bits\":4}",
                 "field 'address_bits' must be an integer", "string address_bits");
    expect_error("{\"name\":\"x\",\"address_bits\":2,\"data_bits\":4,\"pins\":[]}",
                 "field 'pins' must be a JSON object", "non-object pins");
    expect_error(
        "{\"name\":\"x\",\"address_bits\":2,\"data_bits\":4,\"pins\":{\"clock\":\"bad-name\"}}",
        "pin 'clock' must be a non-empty identifier", "bad pin name");
    expect_error("{\"name\":\"x\",\"address_bits\":2,\"data_bits\":4,\"pins\":{\"clock\":\"\"}}",
                 "pin 'clock' must be a non-empty identifier", "empty pin name");
    expect_error("{\"name\":\"x\",\"address_bits\":2,\"data_bits\":4,\"pins\":{\"cs\":\"cs_i\"}}",
                 "unknown pin 'cs'", "unknown pin");

    const bist::MacroIntakeResult missing_file = bist::read_macro_file("no-such-macro-file.json");
    expect(!missing_file.ok && has_error(missing_file, "cannot read macro file"),
           "missing macro file is refused");
}

void test_clean_memory() {
    bist::SramMemory memory(small_shape());
    expect(memory.shape().valid(), "memory keeps its shape");
    expect(memory.faults().empty(), "memory starts without faults");

    memory.write(2, {1, 0, 1, 1});
    std::vector<std::uint8_t> bits;
    memory.read(2, bits);
    expect(bits == std::vector<std::uint8_t>{1, 0, 1, 1}, "clean write and read");
    memory.read(0, bits);
    expect(bits == std::vector<std::uint8_t>{0, 0, 0, 0}, "untouched word reads zero");

    memory.write(4, {1, 1, 1, 1});
    memory.read(4, bits);
    expect(bits == std::vector<std::uint8_t>{0, 0, 0, 0}, "write past the macro is ignored");
}

void test_stuck_at() {
    bist::SramMemory memory(small_shape());
    memory.add_fault(bist::stuck_at_fault(1, 2, 0));
    expect(memory.faults().size() == 1, "stuck-at fault is recorded");

    // The cell stores and reads the stuck value even when the write disagrees.
    memory.write(1, {1, 1, 1, 1});
    std::vector<std::uint8_t> bits;
    memory.read(1, bits);
    expect(bits == std::vector<std::uint8_t>{1, 1, 0, 1}, "stuck-at-0 wins over a write of 1");
    memory.write(1, {0, 0, 0, 0});
    memory.read(1, bits);
    expect(bits == std::vector<std::uint8_t>{0, 0, 0, 0}, "stuck-at-0 agrees with a write of 0");

    // Other bits and words are unaffected; stuck-at-1 is the dual.
    bist::SramMemory dual(small_shape());
    dual.add_fault(bist::stuck_at_fault(2, 1, 1));
    dual.write(2, {0, 0, 0, 0});
    dual.read(2, bits);
    expect(bits == std::vector<std::uint8_t>{0, 1, 0, 0}, "stuck-at-1 wins over a write of 0");
    dual.write(0, {1, 1, 1, 1});
    dual.read(0, bits);
    expect(bits == std::vector<std::uint8_t>{1, 1, 1, 1}, "stuck-at-1 leaves other words alone");
}

void test_transition() {
    // A cell that fails 0 -> 1 keeps its old 0 when a write asks for 1.
    bist::SramMemory rise(small_shape());
    rise.add_fault(bist::transition_fault(2, 1, 1));
    rise.write(2, {1, 1, 1, 1});
    std::vector<std::uint8_t> bits;
    rise.read(2, bits);
    expect(bits == std::vector<std::uint8_t>{1, 0, 1, 1},
           "blocked 0->1 transition keeps the old 0");
    rise.write(2, {1, 0, 1, 1});
    rise.read(2, bits);
    expect(bits == std::vector<std::uint8_t>{1, 0, 1, 1},
           "blocked rise also holds a later write of 0");

    // A cell that fails 1 -> 0 first accepts the rise and then keeps 1.
    bist::SramMemory fall(small_shape());
    fall.add_fault(bist::transition_fault(2, 2, 0));
    fall.write(2, {0, 0, 1, 0});
    fall.write(2, {0, 0, 0, 0});
    fall.read(2, bits);
    expect(bits == std::vector<std::uint8_t>{0, 0, 1, 0},
           "blocked 1->0 transition keeps the old 1");
}

void test_coupling() {
    // An inversion coupling fault flips the victim when the aggressor transitions.
    bist::SramMemory inversion(small_shape());
    inversion.add_fault(bist::coupling_fault(0, 0, 1, 1, bist::CouplingEffect::Inversion));
    inversion.write(0, {1, 0, 0, 0});
    std::vector<std::uint8_t> bits;
    inversion.read(1, bits);
    expect(bits == std::vector<std::uint8_t>{0, 1, 0, 0}, "aggressor 0->1 inverts the victim");
    inversion.write(0, {1, 0, 0, 0});
    inversion.read(1, bits);
    expect(bits == std::vector<std::uint8_t>{0, 1, 0, 0},
           "a write without an aggressor transition leaves the victim unchanged");
    inversion.write(0, {0, 0, 0, 0});
    inversion.read(1, bits);
    expect(bits == std::vector<std::uint8_t>{0, 0, 0, 0}, "aggressor 1->0 inverts the victim back");

    // Stuck coupling effects force the victim to a value instead of flipping it.
    bist::SramMemory forced(small_shape());
    forced.add_fault(bist::coupling_fault(0, 1, 2, 3, bist::CouplingEffect::StuckAt1));
    forced.write(0, {0, 1, 0, 0});
    forced.read(2, bits);
    expect(bits == std::vector<std::uint8_t>{0, 0, 0, 1}, "stuck-at-1 coupling sets the victim");
    forced.add_fault(bist::coupling_fault(0, 1, 2, 3, bist::CouplingEffect::StuckAt0));
    forced.write(0, {0, 0, 0, 0});
    forced.read(2, bits);
    expect(bits == std::vector<std::uint8_t>{0, 0, 0, 0}, "stuck-at-0 coupling clears the victim");
}

void test_word_line() {
    // Stuck-open: writes are ignored and reads return zero.
    bist::SramMemory open(small_shape());
    open.add_fault(bist::word_line_fault(2, bist::WordLineMode::StuckOpen));
    open.write(2, {1, 1, 1, 1});
    std::vector<std::uint8_t> bits;
    open.read(2, bits);
    expect(bits == std::vector<std::uint8_t>{0, 0, 0, 0}, "stuck-open word reads zero");
    open.write(0, {1, 0, 1, 0});
    open.read(0, bits);
    expect(bits == std::vector<std::uint8_t>{1, 0, 1, 0}, "stuck-open leaves other words working");

    // Stuck-high: every write to another word is also written to this word.
    bist::SramMemory high(small_shape());
    high.add_fault(bist::word_line_fault(2, bist::WordLineMode::StuckHigh));
    high.write(0, {1, 0, 1, 0});
    high.read(2, bits);
    expect(bits == std::vector<std::uint8_t>{1, 0, 1, 0},
           "stuck-high word receives a write to another word");
    high.write(1, {0, 1, 0, 1});
    high.read(2, bits);
    expect(bits == std::vector<std::uint8_t>{0, 1, 0, 1},
           "stuck-high word receives the latest write");
    high.read(0, bits);
    expect(bits == std::vector<std::uint8_t>{1, 0, 1, 0},
           "stuck-high leaves the addressed word correct");
}

void test_march_detection() {
    const bist::MemoryShape shape = small_shape();

    // Clean model passes both built-ins.
    {
        bist::SramMemory memory(shape);
        const bist::MarchResult mats = bist::run_march(bist::mats_plus(), shape, memory);
        expect(mats.ok && mats.passed && mats.mismatches == 0, "clean SramMemory passes MATS+");
        const bist::MarchResult c_minus = bist::run_march(bist::march_c_minus(), shape, memory);
        expect(c_minus.ok && c_minus.passed, "clean SramMemory passes March C-");
    }

    const auto detects = [&](const std::string_view name, const bist::MarchSequence& sequence,
                             const bist::MemoryFault& fault) {
        bist::SramMemory memory(shape);
        memory.add_fault(fault);
        const bist::MarchResult result = bist::run_march(sequence, shape, memory);
        expect(result.ok && !result.passed && result.mismatches > 0,
               std::string(name) + " detects the " +
                   std::string(bist::fault_kind_name(fault.kind)) + " fault");
    };

    detects("MATS+", bist::mats_plus(), bist::stuck_at_fault(1, 1, 1));
    detects("MATS+", bist::mats_plus(), bist::transition_fault(1, 1, 1));
    detects("March C-", bist::march_c_minus(),
            bist::coupling_fault(0, 0, 1, 1, bist::CouplingEffect::Inversion));
    detects("MATS+", bist::mats_plus(), bist::word_line_fault(2, bist::WordLineMode::StuckOpen));
    detects("MATS+", bist::mats_plus(), bist::word_line_fault(2, bist::WordLineMode::StuckHigh));

    expect(bist::fault_kind_name(bist::FaultKind::StuckAt) == "stuck-at", "stuck-at class name");
    expect(bist::fault_kind_name(bist::FaultKind::Transition) == "transition",
           "transition class name");
    expect(bist::fault_kind_name(bist::FaultKind::Coupling) == "coupling", "coupling class name");
    expect(bist::fault_kind_name(bist::FaultKind::WordLine) == "word-line", "word-line class name");
    expect(bist::coupling_effect_name(bist::CouplingEffect::Inversion) == "inversion",
           "inversion coupling name");
    expect(bist::word_line_mode_name(bist::WordLineMode::StuckOpen) == "stuck-open",
           "stuck-open word-line name");
    expect(bist::word_line_mode_name(bist::WordLineMode::StuckHigh) == "stuck-high",
           "stuck-high word-line name");
}

}  // namespace

int main() {
    test_intake();
    test_clean_memory();
    test_stuck_at();
    test_transition();
    test_coupling();
    test_word_line();
    test_march_detection();
    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "sram: all checks passed" << std::endl;
    return 0;
}
