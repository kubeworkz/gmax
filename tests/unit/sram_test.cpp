// WP-511: SRAM intake and memory fault models for one macro. Covers the JSON
// macro metadata intake, the per-macro model, stuck-at, transition, coupling and
// word-line fault injection, and detection of each class by the March engine.
// Framework-free like the other unit tests.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/bist/march.h"
#include "core/bist/sram.h"
#include "core/db/db.h"
#include "core/sim/logic.h"
#include "core/sim/memory.h"

namespace bist = gmax::bist;
namespace db = gmax::db;
namespace sim = gmax::sim;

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

// A design with two functionless macro modules. `sram_a` will be attached to the
// WP-511 metadata; `sram_b` stays an ordinary BLACKBOX macro.
db::Design macro_design() {
    db::Design design;
    design.top = "top";

    const auto make_blackbox_module = [](const std::string& name) {
        db::Module module;
        module.name = name;
        module.inputs = {"clk", "en", "we", "addr", "wdata"};
        module.outputs = {"rdata"};
        db::Gate gate;
        gate.type = db::GateType::Blackbox;
        gate.name = "g_bb";
        gate.fanins = {"clk", "en", "we", "addr", "wdata"};
        gate.out = "rdata";
        module.gates = {gate};
        return module;
    };

    db::Module top;
    top.name = "top";
    top.inputs = {"clk", "en", "we", "addr", "wdata"};
    top.outputs = {"rdata", "other_rdata"};

    db::Instance memory;
    memory.path = "u_mem";
    memory.module = "sram_a";
    memory.connections = {{"clk", "clk"},   {"en", "en"},       {"we", "we"},
                          {"addr", "addr"}, {"wdata", "wdata"}, {"rdata", "rdata"}};
    db::Instance other;
    other.path = "u_other";
    other.module = "sram_b";
    other.connections = {{"clk", "clk"},   {"en", "en"},       {"we", "we"},
                         {"addr", "addr"}, {"wdata", "wdata"}, {"rdata", "other_rdata"}};

    design.modules = {top, make_blackbox_module("sram_a"), make_blackbox_module("sram_b")};
    design.instances = {memory, other};
    return design;
}

std::vector<std::uint8_t> file_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)),
                                     std::istreambuf_iterator<char>());
}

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

void test_database_attachment() {
    const std::string macro_json = "{\"name\":\"sram_a\",\"address_bits\":2,\"data_bits\":4}";
    const bist::MacroIntakeResult parsed = bist::parse_macro(macro_json);
    expect(parsed.ok, "attachment fixture macro parses");
    if (!parsed.ok) {
        return;
    }

    db::DesignDb database;
    database.design() = macro_design();
    expect(database.flatten().ok(), "macro design flattens");
    expect(!database.has_memories(), "a fresh design has no memory metadata");
    expect(database.flat().type ==
               std::vector<db::GateType>{db::GateType::Blackbox, db::GateType::Blackbox},
           "both macro instances start as BLACKBOX");

    // Refused attaches leave the database and its flat gates unchanged.
    bist::SramMacro missing_module = parsed.macro;
    missing_module.name = "sram_missing";
    bist::MemoryAttachResult refused = bist::attach_memory(database, missing_module);
    expect(!refused.ok && !refused.errors.empty(), "attach refuses a missing module");
    expect(!refused.errors.empty() && contains(refused.errors.front(), "no module named"),
           "missing module error names the module");

    bist::SramMacro missing_pin = parsed.macro;
    missing_pin.pins.read_data = "q";
    refused = bist::attach_memory(database, missing_pin);
    expect(!refused.ok && !refused.errors.empty() &&
               contains(refused.errors.front(), "has no output pin 'q'"),
           "attach refuses a missing read-data output pin");

    bist::SramMacro duplicate_pin = parsed.macro;
    duplicate_pin.pins.enable = duplicate_pin.pins.clock;
    refused = bist::attach_memory(database, duplicate_pin);
    expect(!refused.ok && !refused.errors.empty() &&
               contains(refused.errors.front(), "uses pin name 'clk' twice"),
           "attach refuses a duplicate pin name");

    db::DesignDb no_instance;
    no_instance.design() = macro_design();
    no_instance.design().instances.clear();
    expect(no_instance.flatten().ok(), "instance-less macro design flattens");
    refused = bist::attach_memory(no_instance, parsed.macro);
    expect(!refused.ok && !refused.errors.empty() &&
               contains(refused.errors.front(), "no instance of macro 'sram_a'"),
           "attach refuses a module with no instance");
    expect(!database.has_memories() && database.flat().type[0] == db::GateType::Blackbox,
           "refused attaches leave the design unchanged");

    // Attach one macro: only its module and instances leave BLACKBOX.
    const bist::MemoryAttachResult attached = bist::attach_memory(database, parsed.macro);
    expect(attached.ok && attached.errors.empty(), "attach succeeds");
    expect(attached.instances == 1, "attach counts the matching instance");
    expect(attached.gates == 1, "attach counts the converted flat memory gate");
    expect(database.has_memories() && database.memories().size() == 1,
           "attach stores one per-macro metadata record");
    if (!database.memories().empty()) {
        expect(database.memories().front() == bist::to_db_memory(parsed.macro),
               "stored metadata matches the intake macro");
        expect(bist::from_db_memory(database.memories().front()) == parsed.macro,
               "stored metadata converts back to the intake macro");
    }
    const db::Module* macro_module = db::find_module(database.design(), "sram_a");
    const db::Module* other_module = db::find_module(database.design(), "sram_b");
    expect(macro_module != nullptr && !macro_module->gates.empty() &&
               macro_module->gates.front().type == db::GateType::Memory,
           "attached module gate becomes MEMORY");
    expect(other_module != nullptr && !other_module->gates.empty() &&
               other_module->gates.front().type == db::GateType::Blackbox,
           "another macro stays BLACKBOX");
    std::size_t memory_gates = 0;
    std::size_t blackbox_gates = 0;
    for (const db::GateType type : database.flat().type) {
        memory_gates += type == db::GateType::Memory ? 1u : 0u;
        blackbox_gates += type == db::GateType::Blackbox ? 1u : 0u;
    }
    expect(memory_gates == 1 && blackbox_gates == 1,
           "flat graph has one MEMORY gate and one untouched BLACKBOX gate");
    const db::FlatNetlist before_reflatten = database.flat();
    expect(database.flatten().ok(), "attached design flattens again");
    expect(database.flat() == before_reflatten, "reflattening keeps gate and net ids");

    const bist::MemoryAttachResult again = bist::attach_memory(database, parsed.macro);
    expect(!again.ok && !again.errors.empty() &&
               contains(again.errors.front(), "is already attached"),
           "attach refuses a second copy of the same macro");

    // The stored metadata selects the behavioural model for this macro only.
    std::optional<bist::SramMemory> model = bist::memory_model(database, "sram_a");
    expect(model.has_value(), "attached macro has a behavioural model");
    if (model.has_value()) {
        expect(model->faults().empty(), "the attached model starts clean");
        model->write(1, {1, 0, 1, 1});
        std::vector<std::uint8_t> bits;
        model->read(1, bits);
        expect(bits == std::vector<std::uint8_t>{1, 0, 1, 1},
               "the attached model reads back its write");
        const bist::MarchResult clean = bist::run_march(bist::mats_plus(), small_shape(), *model);
        expect(clean.ok && clean.passed, "the attached model passes MATS+ when clean");
        model->add_fault(bist::stuck_at_fault(1, 1, 1));
        const bist::MarchResult faulty = bist::run_march(bist::mats_plus(), small_shape(), *model);
        expect(faulty.ok && !faulty.passed && faulty.mismatches > 0,
               "MATS+ detects an injected fault in the attached model");
    }
    expect(!bist::memory_model(database, "sram_b").has_value(),
           "an unattached BLACKBOX macro has no behavioural model");

    // Persistence: the attached metadata and MEMORY gates survive .dfdb 1.7.
    const std::filesystem::path directory = std::filesystem::temp_directory_path();
    const std::string path = (directory / "gmax-wp511-memory.dfdb").string();
    const std::string copy = (directory / "gmax-wp511-memory-copy.dfdb").string();
    expect(database.save(path).ok(), "attached database saves");
    const std::vector<std::uint8_t> bytes = file_bytes(path);
    expect(bytes.size() > 8 && bytes[6] == 7 && bytes[7] == 0,
           "a database with memory metadata is written as 1.7");
    db::DesignDb loaded;
    const db::Status loaded_status = db::DesignDb::load(path, loaded);
    expect(loaded_status.ok(), "attached database loads");
    if (!loaded_status.ok()) {
        std::cerr << "  " << loaded_status.message() << std::endl;
    }
    expect(loaded.memories() == database.memories(), "memory metadata survives the round trip");
    expect(loaded.flat() == database.flat(), "MEMORY gates survive the round trip");
    expect(loaded.design() == database.design(), "hierarchy survives the round trip");
    expect(loaded.strings() == database.strings(), "strings survive the round trip");
    expect(loaded.save(copy).ok(), "loaded attached database saves again");
    expect(file_bytes(path) == file_bytes(copy), "attached database round-trips byte-identically");
    const std::optional<bist::SramMemory> loaded_model = bist::memory_model(loaded, "sram_a");
    expect(loaded_model.has_value(), "loaded database selects the behavioural model");
    std::filesystem::remove(path);
    std::filesystem::remove(copy);

    // A database without memory metadata keeps the older 1.3 layout.
    db::DesignDb plain;
    plain.design().top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"a"};
    top.outputs = {"y"};
    db::Gate buffer;
    buffer.type = db::GateType::Buf;
    buffer.name = "g_buf";
    buffer.fanins = {"a"};
    buffer.out = "y";
    top.gates = {buffer};
    plain.design().modules = {top};
    expect(plain.flatten().ok(), "plain design flattens");
    expect(plain.save(path).ok(), "plain design saves");
    const std::vector<std::uint8_t> plain_bytes = file_bytes(path);
    expect(plain_bytes.size() > 8 && plain_bytes[6] == 3 && plain_bytes[7] == 0,
           "a database without memory metadata still writes 1.3");
    std::filesystem::remove(path);
}

db::NetId named_net(const db::DesignDb& database, const std::string& name) {
    for (db::NetId net = 0; net < database.flat().net_count(); ++net) {
        if (database.strings().at(database.flat().name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

void test_memory_simulation() {
    db::DesignDb database;
    database.design() = macro_design();
    expect(database.flatten().ok(), "simulation fixture flattens");
    const bist::MacroIntakeResult parsed =
        bist::parse_macro("{\"name\":\"sram_a\",\"address_bits\":2,\"data_bits\":4}");
    expect(parsed.ok, "simulation macro parses");
    const bist::MemoryAttachResult attached = bist::attach_memory(database, parsed.macro);
    expect(attached.ok, "simulation macro attaches");

    sim::MemorySimulator simulator;
    const db::Status created = sim::MemorySimulator::create(database, simulator);
    expect(created.ok(), "memory simulator is created from the attached database");
    if (!created.ok()) {
        std::cerr << "  " << created.message() << std::endl;
        return;
    }
    expect(simulator.model_count() == 1 && simulator.memory_gate_count() == 1,
           "simulator binds one model and one MEMORY gate");
    expect(simulator.model("sram_a") != nullptr && simulator.model("sram_b") == nullptr,
           "simulator exposes only attached macro models");

    const db::NetId clk = named_net(database, "clk");
    const db::NetId en = named_net(database, "en");
    const db::NetId we = named_net(database, "we");
    const db::NetId addr = named_net(database, "addr");
    const db::NetId wdata = named_net(database, "wdata");
    const db::NetId rdata = named_net(database, "rdata");
    const db::NetId other_rdata = named_net(database, "other_rdata");
    expect(clk != db::kInvalidId && en != db::kInvalidId && we != db::kInvalidId &&
               addr != db::kInvalidId && wdata != db::kInvalidId && rdata != db::kInvalidId &&
               other_rdata != db::kInvalidId,
           "simulation nets exist");

    std::vector<sim::Logic4> values(database.flat().net_count(), sim::Logic4::X);
    values[clk] = sim::Logic4::One;
    values[en] = sim::Logic4::Zero;
    values[we] = sim::Logic4::Zero;
    values[addr] = sim::Logic4::Zero;
    values[wdata] = sim::Logic4::Zero;
    expect(simulator.evaluate(values).ok(), "idle memory evaluation succeeds");
    expect(values[rdata] == sim::Logic4::Zero && values[other_rdata] == sim::Logic4::X,
           "idle read returns word 0 and an unattached BLACKBOX stays X");

    values[en] = sim::Logic4::One;
    values[we] = sim::Logic4::One;
    values[addr] = sim::Logic4::One;
    values[wdata] = sim::Logic4::One;
    expect(simulator.evaluate(values).ok(), "memory write evaluation succeeds");
    expect(values[rdata] == sim::Logic4::One, "write returns the written data bit");

    values[we] = sim::Logic4::Zero;
    values[wdata] = sim::Logic4::X;
    expect(simulator.evaluate(values).ok(), "memory read evaluation succeeds");
    expect(values[rdata] == sim::Logic4::One, "write persists for the next read");
    values[addr] = sim::Logic4::Zero;
    expect(simulator.evaluate(values).ok(), "other-word read succeeds");
    expect(values[rdata] == sim::Logic4::Zero, "word 0 keeps its old value");

    values[en] = sim::Logic4::Zero;
    values[we] = sim::Logic4::One;
    values[addr] = sim::Logic4::Zero;
    values[wdata] = sim::Logic4::One;
    expect(simulator.evaluate(values).ok(), "disabled write evaluation succeeds");
    expect(values[rdata] == sim::Logic4::Zero, "enable low does not write");
    values[en] = sim::Logic4::One;
    values[we] = sim::Logic4::Zero;
    values[addr] = sim::Logic4::One;
    expect(simulator.evaluate(values).ok(), "read after disabled write succeeds");
    expect(values[rdata] == sim::Logic4::One, "word 1 survives a disabled write");

    values[en] = sim::Logic4::X;
    values[we] = sim::Logic4::One;
    values[addr] = sim::Logic4::Zero;
    values[wdata] = sim::Logic4::Zero;
    expect(simulator.evaluate(values).ok(), "unknown-enable evaluation succeeds");
    expect(values[rdata] == sim::Logic4::X, "unknown enable returns X");
    values[en] = sim::Logic4::One;
    values[we] = sim::Logic4::Zero;
    values[addr] = sim::Logic4::X;
    expect(simulator.evaluate(values).ok(), "unknown-address evaluation succeeds");
    expect(values[rdata] == sim::Logic4::X, "unknown address returns X");
    values[we] = sim::Logic4::One;
    values[addr] = sim::Logic4::One;
    values[wdata] = sim::Logic4::X;
    expect(simulator.evaluate(values).ok(), "unknown-write-data evaluation succeeds");
    expect(values[rdata] == sim::Logic4::X, "unknown write data returns X");
    values[we] = sim::Logic4::Zero;
    values[wdata] = sim::Logic4::Zero;
    expect(simulator.evaluate(values).ok(), "read after X write succeeds");
    expect(values[rdata] == sim::Logic4::One, "unknown write data does not change memory");

    if (bist::SramMemory* model = simulator.model("sram_a")) {
        model->add_fault(bist::stuck_at_fault(1, 0, 0));
    }
    values[addr] = sim::Logic4::One;
    expect(simulator.evaluate(values).ok(), "faulted memory evaluation succeeds");
    expect(values[rdata] == sim::Logic4::Zero, "injected stuck-at fault reaches gate output");

    // The original evaluate() keeps treating MEMORY as an opaque boundary.
    values[rdata] = sim::Logic4::One;
    expect(sim::evaluate(database.flat(), values).ok(), "plain evaluate still succeeds");
    expect(values[rdata] == sim::Logic4::X, "plain evaluate still returns X for MEMORY");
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
    test_database_attachment();
    test_memory_simulation();
    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "sram: all checks passed" << std::endl;
    return 0;
}
