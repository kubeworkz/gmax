#include "core/bist/march.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace gmax::bist {
namespace {

bool is_name_char(const char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-' || c == '.';
}

bool valid_name(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    for (const char c : name) {
        if (!is_name_char(c)) {
            return false;
        }
    }
    return true;
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.remove_suffix(1);
    }
    return text;
}

std::vector<std::string_view> split_words(std::string_view line) {
    std::vector<std::string_view> words;
    std::size_t position = 0;
    while (position < line.size()) {
        while (position < line.size() &&
               std::isspace(static_cast<unsigned char>(line[position])) != 0) {
            ++position;
        }
        const std::size_t start = position;
        while (position < line.size() &&
               std::isspace(static_cast<unsigned char>(line[position])) == 0) {
            ++position;
        }
        if (position > start) {
            words.push_back(line.substr(start, position - start));
        }
    }
    return words;
}

bool parse_op(std::string_view token, MarchOp& op) {
    if (token == "w0") {
        op = MarchOp::Write0;
    } else if (token == "w1") {
        op = MarchOp::Write1;
    } else if (token == "r0") {
        op = MarchOp::Read0;
    } else if (token == "r1") {
        op = MarchOp::Read1;
    } else {
        return false;
    }
    return true;
}

bool parse_direction(std::string_view token, MarchDirection& direction) {
    if (token == "up:") {
        direction = MarchDirection::Up;
    } else if (token == "down:") {
        direction = MarchDirection::Down;
    } else if (token == "either:") {
        direction = MarchDirection::Either;
    } else {
        return false;
    }
    return true;
}

// Address order for one element. `Either` expands ascending, which is the order
// the controller also uses.
void for_each_address(MarchDirection direction, std::uint32_t words, const auto& visit) {
    if (direction == MarchDirection::Down) {
        for (std::uint32_t step = 0; step < words; ++step) {
            visit(words - 1 - step);
        }
        return;
    }
    for (std::uint32_t address = 0; address < words; ++address) {
        visit(address);
    }
}

}  // namespace

std::uint64_t MemoryShape::words() const {
    if (address_bits == 0 || address_bits > 30) {
        return 0;
    }
    return std::uint64_t{1} << address_bits;
}

bool MemoryShape::valid() const {
    return address_bits >= 1 && address_bits <= 24 && data_bits >= 1 && data_bits <= 256;
}

std::string_view march_op_name(MarchOp op) {
    switch (op) {
    case MarchOp::Write0:
        return "w0";
    case MarchOp::Write1:
        return "w1";
    case MarchOp::Read0:
        return "r0";
    case MarchOp::Read1:
        return "r1";
    }
    return "?";
}

std::string_view march_direction_name(MarchDirection direction) {
    switch (direction) {
    case MarchDirection::Up:
        return "up";
    case MarchDirection::Down:
        return "down";
    case MarchDirection::Either:
        return "either";
    }
    return "?";
}

MarchSequence mats_plus() {
    MarchSequence sequence;
    sequence.name = "mats_plus";
    sequence.elements = {
        {MarchDirection::Either, {MarchOp::Write0}},
        {MarchDirection::Up, {MarchOp::Read0, MarchOp::Write1}},
        {MarchDirection::Down, {MarchOp::Read1, MarchOp::Write0}},
    };
    return sequence;
}

MarchSequence march_c_minus() {
    MarchSequence sequence;
    sequence.name = "march_c_minus";
    sequence.elements = {
        {MarchDirection::Either, {MarchOp::Write0}},
        {MarchDirection::Up, {MarchOp::Read0, MarchOp::Write1}},
        {MarchDirection::Up, {MarchOp::Read1, MarchOp::Write0}},
        {MarchDirection::Down, {MarchOp::Read0, MarchOp::Write1}},
        {MarchDirection::Down, {MarchOp::Read1, MarchOp::Write0}},
        {MarchDirection::Either, {MarchOp::Read0}},
    };
    return sequence;
}

SequenceParseResult parse_sequence(std::string_view text) {
    SequenceParseResult result;
    bool have_header = false;
    std::size_t line_number = 0;
    std::size_t position = 0;
    while (position <= text.size()) {
        const std::size_t end = text.find('\n', position);
        const std::size_t line_end = end == std::string_view::npos ? text.size() : end;
        ++line_number;
        std::string_view line = text.substr(position, line_end - position);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        position = line_end + 1;
        if (const std::size_t comment = line.find('#'); comment != std::string_view::npos) {
            line = line.substr(0, comment);
        }
        line = trim(line);
        if (line.empty()) {
            if (line_end == text.size()) {
                break;
            }
            continue;
        }
        const std::vector<std::string_view> words = split_words(line);
        const std::string where = "line " + std::to_string(line_number) + ": ";
        if (words.front() == "march") {
            if (have_header) {
                result.errors.push_back(where + "duplicate 'march <name>' header");
            } else if (words.size() != 2) {
                result.errors.push_back(where + "expected 'march <name>'");
            } else if (!valid_name(words[1])) {
                result.errors.push_back(where + "invalid sequence name '" + std::string(words[1]) +
                                        "'");
            } else {
                result.sequence.name = std::string(words[1]);
                have_header = true;
            }
        } else {
            if (!have_header) {
                result.errors.push_back(where + "element appears before the 'march <name>' header");
            }
            MarchDirection direction = MarchDirection::Up;
            if (!parse_direction(words.front(), direction)) {
                result.errors.push_back(where + "unknown element direction '" +
                                        std::string(words.front()) +
                                        "' (expected 'up:', 'down:' or 'either:')");
            } else if (words.size() < 2) {
                result.errors.push_back(where + "element has no operations");
            } else {
                MarchElement element;
                element.direction = direction;
                bool ok = true;
                for (std::size_t index = 1; index < words.size(); ++index) {
                    MarchOp op = MarchOp::Write0;
                    if (!parse_op(words[index], op)) {
                        result.errors.push_back(where + "unknown operation '" +
                                                std::string(words[index]) +
                                                "' (expected w0, w1, r0 or r1)");
                        ok = false;
                    } else {
                        element.ops.push_back(op);
                    }
                }
                if (ok) {
                    result.sequence.elements.push_back(std::move(element));
                }
            }
        }
        if (line_end == text.size()) {
            break;
        }
    }
    if (!have_header) {
        result.errors.push_back("line 1: missing 'march <name>' header");
    } else if (result.sequence.elements.empty() && result.errors.empty()) {
        result.errors.push_back("line 1: sequence has no elements");
    }
    result.ok = result.errors.empty();
    if (!result.ok) {
        result.sequence = {};
    }
    return result;
}

std::string format_sequence(const MarchSequence& sequence) {
    std::string text = "march " + sequence.name + "\n";
    for (const MarchElement& element : sequence.elements) {
        text += std::string(march_direction_name(element.direction)) + ":";
        for (const MarchOp op : element.ops) {
            text += " ";
            text += march_op_name(op);
        }
        text += "\n";
    }
    return text;
}

std::vector<std::string> validate(const MarchSequence& sequence, MemoryShape shape) {
    std::vector<std::string> errors;
    if (!valid_name(sequence.name)) {
        errors.push_back("the sequence name '" + sequence.name +
                         "' is not an identifier (letters, digits, '_', '-', '.')");
    }
    if (sequence.elements.empty()) {
        errors.push_back("the sequence has no March elements");
    }
    for (std::size_t index = 0; index < sequence.elements.size(); ++index) {
        if (sequence.elements[index].ops.empty()) {
            errors.push_back("element " + std::to_string(index) + " has no operations");
        }
    }
    if (!shape.valid()) {
        errors.push_back("memory shape is invalid: address_bits must be 1..24 and data_bits "
                         "must be 1..256");
    }
    return errors;
}

std::uint64_t operation_count(const MarchSequence& sequence, MemoryShape shape) {
    if (!validate(sequence, shape).empty()) {
        return 0;
    }
    const std::uint64_t words = shape.words();
    std::uint64_t per_word = 0;
    for (const MarchElement& element : sequence.elements) {
        per_word += element.ops.size();
    }
    return per_word * words;
}

std::vector<MarchOperation> expand_sequence(const MarchSequence& sequence, MemoryShape shape) {
    if (!validate(sequence, shape).empty()) {
        return {};
    }
    const std::uint32_t words = static_cast<std::uint32_t>(shape.words());
    std::vector<MarchOperation> operations;
    operations.reserve(static_cast<std::size_t>(operation_count(sequence, shape)));
    for (const MarchElement& element : sequence.elements) {
        for_each_address(element.direction, words, [&](const std::uint32_t address) {
            for (const MarchOp op : element.ops) {
                operations.push_back({address, op});
            }
        });
    }
    return operations;
}

ArrayMemory::ArrayMemory(MemoryShape shape, std::uint8_t initial)
    : shape_(shape),
      cells_(static_cast<std::size_t>(shape.words() * shape.data_bits), initial != 0 ? 1 : 0) {}

void ArrayMemory::write(std::uint32_t address, const std::vector<std::uint8_t>& bits) {
    for (std::uint32_t bit = 0; bit < shape_.data_bits && bit < bits.size(); ++bit) {
        cells_[static_cast<std::size_t>(address) * shape_.data_bits + bit] = bits[bit] != 0 ? 1 : 0;
    }
}

void ArrayMemory::read(std::uint32_t address, std::vector<std::uint8_t>& bits) {
    bits.resize(shape_.data_bits);
    for (std::uint32_t bit = 0; bit < shape_.data_bits; ++bit) {
        bits[bit] = cells_[static_cast<std::size_t>(address) * shape_.data_bits + bit];
    }
}

std::uint8_t ArrayMemory::cell(std::uint32_t address, std::uint32_t bit) const {
    return cells_[static_cast<std::size_t>(address) * shape_.data_bits + bit];
}

void ArrayMemory::set_cell(std::uint32_t address, std::uint32_t bit, std::uint8_t value) {
    cells_[static_cast<std::size_t>(address) * shape_.data_bits + bit] = value != 0 ? 1 : 0;
}

std::uint32_t crc32_bit(std::uint32_t crc, std::uint8_t bit) {
    if (((crc & 1u) ^ (bit != 0 ? 1u : 0u)) != 0) {
        return (crc >> 1) ^ 0xEDB88320u;
    }
    return crc >> 1;
}

std::uint32_t crc32_word(std::uint32_t crc, const std::vector<std::uint8_t>& bits) {
    for (const std::uint8_t bit : bits) {
        crc = crc32_bit(crc, bit);
    }
    return crc;
}

MarchResult run_march(const MarchSequence& sequence, MemoryShape shape, MemoryBackend& memory) {
    MarchResult result;
    const std::vector<std::string> errors = validate(sequence, shape);
    if (!errors.empty()) {
        result.error = errors.front();
        return result;
    }
    const std::uint32_t words = static_cast<std::uint32_t>(shape.words());
    const std::uint32_t data_bits = shape.data_bits;
    std::vector<std::uint8_t> write_bits(data_bits, 0);
    std::vector<std::uint8_t> read_bits;
    std::uint32_t crc = 0xFFFFFFFFu;
    result.ok = true;
    for (const MarchElement& element : sequence.elements) {
        for_each_address(element.direction, words, [&](const std::uint32_t address) {
            for (const MarchOp op : element.ops) {
                ++result.operations;
                switch (op) {
                case MarchOp::Write0:
                case MarchOp::Write1: {
                    const std::uint8_t value = op == MarchOp::Write1 ? 1 : 0;
                    std::fill(write_bits.begin(), write_bits.end(), value);
                    memory.write(address, write_bits);
                    break;
                }
                case MarchOp::Read0:
                case MarchOp::Read1: {
                    ++result.read_operations;
                    memory.read(address, read_bits);
                    if (read_bits.size() < data_bits) {
                        read_bits.resize(data_bits, 0);
                    }
                    const std::uint8_t expected = op == MarchOp::Read1 ? 1 : 0;
                    bool matched = true;
                    for (std::uint32_t bit = 0; bit < data_bits; ++bit) {
                        const std::uint8_t actual = read_bits[bit] != 0 ? 1 : 0;
                        crc = crc32_bit(crc, actual);
                        if (actual != expected) {
                            matched = false;
                        }
                    }
                    if (!matched) {
                        ++result.mismatches;
                        if (!result.has_first_mismatch) {
                            result.has_first_mismatch = true;
                            result.first_mismatch_address = address;
                            result.first_mismatch_op = op;
                        }
                    }
                    break;
                }
                }
            }
        });
    }
    result.passed = result.mismatches == 0;
    result.signature = crc ^ 0xFFFFFFFFu;
    return result;
}

}  // namespace gmax::bist
