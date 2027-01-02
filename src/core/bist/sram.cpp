#include "core/bist/sram.h"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/frontend/json.h"

namespace gmax::bist {
namespace {

bool contains_name(const std::vector<std::string>& names, const std::string_view name) {
    for (const std::string& entry : names) {
        if (entry == name) {
            return true;
        }
    }
    return false;
}

bool valid_identifier(const std::string_view name) {
    if (name.empty()) {
        return false;
    }
    const auto first = static_cast<unsigned char>(name.front());
    if (std::isalpha(first) == 0 && name.front() != '_') {
        return false;
    }
    for (const char c : name) {
        const auto value = static_cast<unsigned char>(c);
        if (std::isalnum(value) == 0 && c != '_') {
            return false;
        }
    }
    return true;
}

// Reads an integer field in `low..high`. Returns false and leaves `value`
// unchanged when the field is absent, not a number or out of range.
bool read_integer(const frontend::JsonValue& object, const std::string_view key, std::uint32_t low,
                  std::uint32_t high, std::uint32_t& value, std::vector<std::string>& errors) {
    const frontend::JsonValue* field = object.find(key);
    if (field == nullptr) {
        errors.push_back("missing required field '" + std::string(key) + "'");
        return false;
    }
    if (field->kind != frontend::JsonValue::Kind::Number || !std::isfinite(field->number) ||
        std::floor(field->number) != field->number) {
        errors.push_back("field '" + std::string(key) + "' must be an integer");
        return false;
    }
    if (field->number < static_cast<double>(low) || field->number > static_cast<double>(high)) {
        errors.push_back("field '" + std::string(key) + "' must be in " + std::to_string(low) +
                         ".." + std::to_string(high));
        return false;
    }
    value = static_cast<std::uint32_t>(field->number);
    return true;
}

bool read_pin(const frontend::JsonValue& pins, const std::string_view key, std::string& value,
              std::vector<std::string>& errors) {
    const frontend::JsonValue* field = pins.find(key);
    if (field == nullptr) {
        return true;
    }
    if (field->kind != frontend::JsonValue::Kind::String || !valid_identifier(field->text)) {
        errors.push_back("pin '" + std::string(key) + "' must be a non-empty identifier");
        return false;
    }
    value = field->text;
    return true;
}

}  // namespace

std::string_view fault_kind_name(const FaultKind kind) {
    switch (kind) {
    case FaultKind::StuckAt:
        return "stuck-at";
    case FaultKind::Transition:
        return "transition";
    case FaultKind::Coupling:
        return "coupling";
    case FaultKind::WordLine:
        return "word-line";
    }
    return "?";
}

std::string_view coupling_effect_name(const CouplingEffect effect) {
    switch (effect) {
    case CouplingEffect::Inversion:
        return "inversion";
    case CouplingEffect::StuckAt0:
        return "stuck-at-0";
    case CouplingEffect::StuckAt1:
        return "stuck-at-1";
    }
    return "?";
}

std::string_view word_line_mode_name(const WordLineMode mode) {
    switch (mode) {
    case WordLineMode::StuckOpen:
        return "stuck-open";
    case WordLineMode::StuckHigh:
        return "stuck-high";
    }
    return "?";
}

MacroIntakeResult parse_macro(const std::string_view text) {
    MacroIntakeResult result;
    frontend::JsonValue root;
    std::string parse_error;
    if (!frontend::parse_json(text, root, parse_error)) {
        result.errors.push_back("invalid JSON: " + parse_error);
        return result;
    }
    if (!root.is_object()) {
        result.errors.push_back("the macro document must be a JSON object");
        return result;
    }

    SramMacro macro;
    if (const frontend::JsonValue* name = root.find("name")) {
        if (name->kind != frontend::JsonValue::Kind::String || !valid_identifier(name->text)) {
            result.errors.push_back("field 'name' must be a non-empty identifier");
        } else {
            macro.name = name->text;
        }
    } else {
        result.errors.push_back("missing required field 'name'");
    }

    std::uint32_t address_bits = 0;
    std::uint32_t data_bits = 0;
    const bool have_address =
        read_integer(root, "address_bits", 1, 24, address_bits, result.errors);
    const bool have_data = read_integer(root, "data_bits", 1, 256, data_bits, result.errors);
    if (have_address && have_data) {
        macro.shape = {address_bits, data_bits};
    }

    if (const frontend::JsonValue* pins = root.find("pins")) {
        if (!pins->is_object()) {
            result.errors.push_back("field 'pins' must be a JSON object");
        } else {
            read_pin(*pins, "clock", macro.pins.clock, result.errors);
            read_pin(*pins, "enable", macro.pins.enable, result.errors);
            read_pin(*pins, "write_enable", macro.pins.write_enable, result.errors);
            read_pin(*pins, "address", macro.pins.address, result.errors);
            read_pin(*pins, "write_data", macro.pins.write_data, result.errors);
            read_pin(*pins, "read_data", macro.pins.read_data, result.errors);
            for (const auto& item : pins->object) {
                const std::string& key = item.first;
                if (key != "clock" && key != "enable" && key != "write_enable" &&
                    key != "address" && key != "write_data" && key != "read_data") {
                    result.errors.push_back("unknown pin '" + key + "'");
                }
            }
        }
    }

    if (!result.errors.empty()) {
        return result;
    }
    result.ok = true;
    result.macro = std::move(macro);
    return result;
}

MacroIntakeResult read_macro_file(const std::string& path) {
    MacroIntakeResult result;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        result.errors.push_back("cannot read macro file '" + path + "'");
        return result;
    }
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    if (file.bad()) {
        result.errors.push_back("cannot read macro file '" + path + "'");
        return result;
    }
    MacroIntakeResult parsed = parse_macro(text);
    if (!parsed.ok) {
        result.errors.reserve(parsed.errors.size());
        for (const std::string& error : parsed.errors) {
            result.errors.push_back(path + ": " + error);
        }
        return result;
    }
    return parsed;
}

MemoryFault stuck_at_fault(const std::uint32_t address, const std::uint32_t bit,
                           const std::uint8_t value) {
    MemoryFault fault;
    fault.kind = FaultKind::StuckAt;
    fault.address = address;
    fault.bit = bit;
    fault.stuck_value = value != 0 ? 1 : 0;
    return fault;
}

MemoryFault transition_fault(const std::uint32_t address, const std::uint32_t bit,
                             const std::uint8_t blocked_value) {
    MemoryFault fault;
    fault.kind = FaultKind::Transition;
    fault.address = address;
    fault.bit = bit;
    fault.stuck_value = blocked_value != 0 ? 1 : 0;
    return fault;
}

MemoryFault coupling_fault(const std::uint32_t aggressor_address, const std::uint32_t aggressor_bit,
                           const std::uint32_t victim_address, const std::uint32_t victim_bit,
                           const CouplingEffect effect) {
    MemoryFault fault;
    fault.kind = FaultKind::Coupling;
    fault.address = victim_address;
    fault.bit = victim_bit;
    fault.aggressor_address = aggressor_address;
    fault.aggressor_bit = aggressor_bit;
    fault.coupling = effect;
    return fault;
}

MemoryFault word_line_fault(const std::uint32_t address, const WordLineMode mode) {
    MemoryFault fault;
    fault.kind = FaultKind::WordLine;
    fault.address = address;
    fault.word_line = mode;
    return fault;
}

SramMemory::SramMemory(SramMacro macro) : macro_(std::move(macro)), memory_(macro_.shape) {}

SramMemory::SramMemory(const MemoryShape shape) : macro_{"", shape, {}}, memory_(shape) {}

const SramMacro& SramMemory::macro() const { return macro_; }

MemoryShape SramMemory::shape() const { return macro_.shape; }

void SramMemory::add_fault(const MemoryFault& fault) { faults_.push_back(fault); }

const std::vector<MemoryFault>& SramMemory::faults() const { return faults_; }

void SramMemory::clear_faults() { faults_.clear(); }

bool SramMemory::has_word_line(const std::uint32_t address, const WordLineMode mode) const {
    for (const MemoryFault& fault : faults_) {
        if (fault.kind == FaultKind::WordLine && fault.word_line == mode &&
            fault.address == address) {
            return true;
        }
    }
    return false;
}

std::vector<std::uint8_t> SramMemory::next_cells(const std::uint32_t address,
                                                 const std::vector<std::uint8_t>& old,
                                                 const std::vector<std::uint8_t>& bits) const {
    const MemoryShape shape = macro_.shape;
    std::vector<std::uint8_t> next(shape.data_bits, 0);
    for (std::uint32_t bit = 0; bit < shape.data_bits; ++bit) {
        std::uint8_t desired = bit < bits.size() && bits[bit] != 0 ? 1 : 0;
        bool stuck = false;
        for (const MemoryFault& fault : faults_) {
            if (fault.kind == FaultKind::StuckAt && fault.address == address && fault.bit == bit) {
                desired = fault.stuck_value;
                stuck = true;
            }
        }
        if (!stuck) {
            for (const MemoryFault& fault : faults_) {
                if (fault.kind == FaultKind::Transition && fault.address == address &&
                    fault.bit == bit && desired != old[bit] && desired == fault.stuck_value) {
                    desired = old[bit];
                }
            }
        }
        next[bit] = desired;
    }
    return next;
}

void SramMemory::write(const std::uint32_t address, const std::vector<std::uint8_t>& bits) {
    const MemoryShape shape = macro_.shape;
    if (!shape.valid() || address >= shape.words()) {
        return;
    }
    if (has_word_line(address, WordLineMode::StuckOpen)) {
        return;
    }

    std::vector<std::uint8_t> old;
    memory_.read(address, old);
    const std::vector<std::uint8_t> next = next_cells(address, old, bits);
    memory_.write(address, next);

    // Coupling faults whose aggressor is in this written word.
    for (const MemoryFault& fault : faults_) {
        if (fault.kind != FaultKind::Coupling || fault.aggressor_address != address ||
            fault.aggressor_bit >= shape.data_bits || fault.bit >= shape.data_bits ||
            fault.address >= shape.words() ||
            has_word_line(fault.address, WordLineMode::StuckOpen)) {
            continue;
        }
        if (old[fault.aggressor_bit] == next[fault.aggressor_bit]) {
            continue;
        }
        std::vector<std::uint8_t> victim;
        memory_.read(fault.address, victim);
        std::uint8_t value = victim[fault.bit];
        switch (fault.coupling) {
        case CouplingEffect::Inversion:
            value = value != 0 ? 0 : 1;
            break;
        case CouplingEffect::StuckAt0:
            value = 0;
            break;
        case CouplingEffect::StuckAt1:
            value = 1;
            break;
        }
        victim[fault.bit] = value;
        memory_.write(fault.address, victim);
    }

    // Word-line stuck-high words also receive this write.
    for (const MemoryFault& fault : faults_) {
        if (fault.kind != FaultKind::WordLine || fault.word_line != WordLineMode::StuckHigh ||
            fault.address == address || fault.address >= shape.words() ||
            has_word_line(fault.address, WordLineMode::StuckOpen)) {
            continue;
        }
        std::vector<std::uint8_t> other_old;
        memory_.read(fault.address, other_old);
        memory_.write(fault.address, next_cells(fault.address, other_old, bits));
    }
}

db::MemoryMacro to_db_memory(const SramMacro& macro) {
    db::MemoryMacro memory;
    memory.name = macro.name;
    memory.address_bits = macro.shape.address_bits;
    memory.data_bits = macro.shape.data_bits;
    memory.pins.clock = macro.pins.clock;
    memory.pins.enable = macro.pins.enable;
    memory.pins.write_enable = macro.pins.write_enable;
    memory.pins.address = macro.pins.address;
    memory.pins.write_data = macro.pins.write_data;
    memory.pins.read_data = macro.pins.read_data;
    return memory;
}

SramMacro from_db_memory(const db::MemoryMacro& memory) {
    SramMacro macro;
    macro.name = memory.name;
    macro.shape = {memory.address_bits, memory.data_bits};
    macro.pins.clock = memory.pins.clock;
    macro.pins.enable = memory.pins.enable;
    macro.pins.write_enable = memory.pins.write_enable;
    macro.pins.address = memory.pins.address;
    macro.pins.write_data = memory.pins.write_data;
    macro.pins.read_data = memory.pins.read_data;
    return macro;
}

MemoryAttachResult attach_memory(db::DesignDb& database, const SramMacro& macro) {
    MemoryAttachResult result;
    const MemoryShape shape = macro.shape;
    if (!valid_identifier(macro.name) || !shape.valid()) {
        result.errors.push_back("macro metadata has an invalid name or shape");
        return result;
    }
    const std::string* pin_names[] = {&macro.pins.clock,        &macro.pins.enable,
                                      &macro.pins.write_enable, &macro.pins.address,
                                      &macro.pins.write_data,   &macro.pins.read_data};
    for (const std::string* pin : pin_names) {
        if (!valid_identifier(*pin)) {
            result.errors.push_back("macro '" + macro.name +
                                    "' has a pin name that is not an identifier");
            return result;
        }
    }
    for (std::size_t i = 0; i < std::size(pin_names); ++i) {
        for (std::size_t j = i + 1; j < std::size(pin_names); ++j) {
            if (*pin_names[i] == *pin_names[j]) {
                result.errors.push_back("macro '" + macro.name + "' uses pin name '" +
                                        *pin_names[i] + "' twice");
                return result;
            }
        }
    }
    if (database.find_memory(macro.name) != nullptr) {
        result.errors.push_back("memory macro '" + macro.name + "' is already attached");
        return result;
    }
    const db::Module* module = db::find_module(database.design(), macro.name);
    if (module == nullptr) {
        result.errors.push_back("no module named '" + macro.name + "' in the design");
        return result;
    }
    const struct {
        const std::string* pin;
        bool input;
        const char* role;
    } expected_pins[] = {
        {&macro.pins.clock, true, "clock"},
        {&macro.pins.enable, true, "enable"},
        {&macro.pins.write_enable, true, "write-enable"},
        {&macro.pins.address, true, "address"},
        {&macro.pins.write_data, true, "write-data"},
        {&macro.pins.read_data, false, "read-data"},
    };
    for (const auto& expected : expected_pins) {
        const std::vector<std::string>& ports = expected.input ? module->inputs : module->outputs;
        if (!contains_name(ports, *expected.pin)) {
            result.errors.push_back("module '" + macro.name + "' has no " +
                                    std::string(expected.input ? "input" : "output") + " pin '" +
                                    *expected.pin + "' for the " + expected.role + " role");
            return result;
        }
    }
    std::size_t module_gates = 0;
    bool read_data_blackbox = false;
    for (const db::Gate& gate : module->gates) {
        if (gate.type != db::GateType::Blackbox) {
            continue;
        }
        ++module_gates;
        if (gate.out == macro.pins.read_data) {
            read_data_blackbox = true;
        }
    }
    if (module_gates == 0) {
        result.errors.push_back("module '" + macro.name + "' has no BLACKBOX gates");
        return result;
    }
    if (!read_data_blackbox) {
        result.errors.push_back("module '" + macro.name + "' output '" + macro.pins.read_data +
                                "' is not driven by a BLACKBOX gate");
        return result;
    }
    std::size_t instances = 0;
    for (const db::Instance& instance : database.design().instances) {
        if (instance.module == macro.name) {
            ++instances;
        }
    }
    if (instances == 0) {
        result.errors.push_back("no instance of macro '" + macro.name + "' in the design");
        return result;
    }

    db::DesignDb trial = database;
    for (db::Module& candidate : trial.design().modules) {
        if (candidate.name != macro.name) {
            continue;
        }
        for (db::Gate& gate : candidate.gates) {
            if (gate.type == db::GateType::Blackbox) {
                gate.type = db::GateType::Memory;
            }
        }
    }
    trial.memories().push_back(to_db_memory(macro));
    const db::Status flattened = trial.flatten();
    if (!flattened.ok()) {
        result.errors.push_back("cannot reflatten the design after attaching macro '" + macro.name +
                                "': " + flattened.message());
        return result;
    }
    database = std::move(trial);
    result.ok = true;
    result.instances = instances;
    result.gates = module_gates * instances;
    return result;
}

std::optional<SramMemory> memory_model(const db::DesignDb& database,
                                       const std::string_view macro_name) {
    const db::MemoryMacro* memory = database.find_memory(macro_name);
    if (memory == nullptr || !db::valid_memory_macro(*memory)) {
        return std::nullopt;
    }
    return SramMemory(from_db_memory(*memory));
}

void SramMemory::read(const std::uint32_t address, std::vector<std::uint8_t>& bits) {
    const MemoryShape shape = macro_.shape;
    bits.assign(shape.data_bits, 0);
    if (!shape.valid() || address >= shape.words() ||
        has_word_line(address, WordLineMode::StuckOpen)) {
        return;
    }
    std::vector<std::uint8_t> raw;
    memory_.read(address, raw);
    for (std::uint32_t bit = 0; bit < shape.data_bits; ++bit) {
        std::uint8_t value = bit < raw.size() ? raw[bit] : 0;
        for (const MemoryFault& fault : faults_) {
            if (fault.kind == FaultKind::StuckAt && fault.address == address && fault.bit == bit) {
                value = fault.stuck_value;
            }
        }
        bits[bit] = value;
    }
}

}  // namespace gmax::bist
