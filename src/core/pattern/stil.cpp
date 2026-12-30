#include "core/pattern/stil.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gmax::pattern {

namespace {

// ---------------------------------------------------------------------------
// Metadata escaping: names travel inside `// gmax` comment lines, where ',' and
// '=' separate fields. Percent-encoding keeps any name round-trippable; '-' is
// reserved for an empty list and is encoded too, and an empty string encodes as
// a lone '%'.

bool meta_plain(const char character) {
    const auto c = static_cast<unsigned char>(character);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
        return true;
    }
    switch (character) {
    case '_':
    case '.':
    case '$':
    case '[':
    case ']':
    case '/':
    case '<':
    case '>':
    case '\\':
        return true;
    default:
        return false;
    }
}

std::string meta_escape(const std::string_view text) {
    if (text.empty()) {
        return "%";
    }
    constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char character : text) {
        if (meta_plain(character)) {
            out.push_back(character);
        } else {
            const auto value = static_cast<unsigned char>(character);
            out.push_back('%');
            out.push_back(kHex[(value >> 4) & 0x0Fu]);
            out.push_back(kHex[value & 0x0Fu]);
        }
    }
    return out;
}

int hex_value(const char character) {
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f') {
        return 10 + (character - 'a');
    }
    if (character >= 'A' && character <= 'F') {
        return 10 + (character - 'A');
    }
    return -1;
}

bool meta_unescape(const std::string_view text, std::string& out) {
    out.clear();
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char character = text[index];
        if (character != '%') {
            out.push_back(character);
            continue;
        }
        if (index + 1 == text.size()) {
            // A lone '%' is the empty string.
            continue;
        }
        if (index + 2 >= text.size()) {
            return false;
        }
        const int high = hex_value(text[index + 1]);
        const int low = hex_value(text[index + 2]);
        if (high < 0 || low < 0) {
            return false;
        }
        out.push_back(static_cast<char>((high << 4) | low));
        index += 2;
    }
    return true;
}

std::vector<std::string> split(const std::string_view text, const char delimiter) {
    std::vector<std::string> parts;
    std::size_t begin = 0;
    while (true) {
        const std::size_t position = text.find(delimiter, begin);
        if (position == std::string_view::npos) {
            parts.emplace_back(text.substr(begin));
            break;
        }
        parts.emplace_back(text.substr(begin, position - begin));
        begin = position + 1;
    }
    return parts;
}

std::vector<std::string> split_meta_list(const std::string_view text, bool& ok) {
    ok = true;
    if (text == "-") {
        return {};
    }
    std::vector<std::string> out;
    for (const std::string& part : split(text, ',')) {
        std::string value;
        if (!meta_unescape(part, value)) {
            ok = false;
            return {};
        }
        out.push_back(std::move(value));
    }
    return out;
}

bool join_meta_list(const std::vector<std::string>& values, std::string& out) {
    if (values.empty()) {
        out = "-";
        return true;
    }
    out.clear();
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (index != 0) {
            out.push_back(',');
        }
        out += meta_escape(values[index]);
    }
    return true;
}

char logic4_char(const sim::Logic4 value) {
    switch (value) {
    case sim::Logic4::Zero:
        return '0';
    case sim::Logic4::One:
        return '1';
    case sim::Logic4::Z:
        return 'Z';
    case sim::Logic4::X:
        return 'X';
    }
    return 'X';
}

bool parse_logic4_char(const char character, sim::Logic4& out) {
    switch (character) {
    case '0':
        out = sim::Logic4::Zero;
        return true;
    case '1':
        out = sim::Logic4::One;
        return true;
    case 'x':
    case 'X':
        out = sim::Logic4::X;
        return true;
    case 'z':
    case 'Z':
        out = sim::Logic4::Z;
        return true;
    default:
        return false;
    }
}

std::string format_number(const double value) {
    char buffer[64];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (error != std::errc{}) {
        return "0";
    }
    return std::string(buffer, static_cast<std::size_t>(end - buffer));
}

bool parse_number(const std::string_view text, double& out, std::string& error) {
    if (text.empty()) {
        error = "empty number";
        return false;
    }
    const char* const begin = text.data();
    const char* const end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, out);
    if (ec != std::errc{} || ptr == begin) {
        error = "invalid number '" + std::string(text) + "'";
        return false;
    }
    // Only a unit suffix (letters) may follow the number, as in "10ns".
    for (const char* rest = ptr; rest < end; ++rest) {
        const auto c = static_cast<unsigned char>(*rest);
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
            error = "invalid number '" + std::string(text) + "'";
            return false;
        }
    }
    return true;
}

bool parse_u32(const std::string_view text, std::uint32_t& out) {
    if (text.empty()) {
        return false;
    }
    const char* const begin = text.data();
    const char* const end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, out);
    return ec == std::errc{} && ptr == end;
}

std::string_view direction_keyword(const SignalDirection direction) {
    switch (direction) {
    case SignalDirection::Input:
        return "In";
    case SignalDirection::Output:
        return "Out";
    case SignalDirection::Inout:
        return "Inout";
    }
    return "In";
}

std::string unit_suffix(const std::string_view time_unit) {
    std::size_t start = 0;
    while (start < time_unit.size()) {
        const char c = time_unit[start];
        if ((c >= '0' && c <= '9') || c == '.' || c == ' ') {
            ++start;
        } else {
            break;
        }
    }
    return std::string(time_unit.substr(start));
}

// ---------------------------------------------------------------------------
// Writer.

void write_comment_line(std::string& out, const std::string_view text) {
    out += "// gmax ";
    out.append(text);
    out.push_back('\n');
}

void write_vector(std::string& out, const char block, const std::vector<std::string_view>& names,
                  const std::vector<sim::Logic4>& values) {
    out.push_back(block);
    out += " {\n";
    for (std::size_t index = 0; index < names.size(); ++index) {
        out += "    ";
        out.append(names[index]);
        out += " = ";
        out.push_back(logic4_char(values[index]));
        out += ";\n";
    }
    out += "  }\n";
}

std::string write_stil_impl(const PatternIr& ir, const StilOptions& options) {
    std::string out;
    out += "STIL 1.1;\n";
    write_comment_line(out, "pin-map " + meta_escape(ir.pin_map));
    std::string masked_domains;
    join_meta_list(ir.masked_domains, masked_domains);
    write_comment_line(out, "capture hash=" + meta_escape(ir.capture_hash) +
                                " masked_domains=" + masked_domains);

    out += "Signals {\n";
    for (const Signal& signal : ir.signals) {
        out += "  ";
        out += signal.name;
        out += " ";
        out += direction_keyword(signal.direction);
        out += ";\n";
    }
    out += "}\n";
    for (const Signal& signal : ir.signals) {
        write_comment_line(out,
                           "pin " + meta_escape(signal.name) + " = " + meta_escape(signal.pin));
    }

    out += "SignalGroups {\n";
    out += "  all_inputs = '";
    bool first = true;
    for (const Signal& signal : ir.signals) {
        if (signal.direction != SignalDirection::Input) {
            continue;
        }
        if (!first) {
            out += " + ";
        }
        first = false;
        out += signal.name;
    }
    out += "';\n";
    out += "  all_outputs = '";
    first = true;
    for (const Signal& signal : ir.signals) {
        if (signal.direction == SignalDirection::Input) {
            continue;
        }
        if (!first) {
            out += " + ";
        }
        first = false;
        out += signal.name;
    }
    out += "';\n}\n";

    const std::string suffix = unit_suffix(options.time_unit);
    out += "Timing {\n";
    out += "  TimeUnit \"";
    out += options.time_unit;
    out += "\";\n";
    for (const TimingSet& timing : ir.timing_sets) {
        std::string clocks;
        join_meta_list(timing.clocks, clocks);
        write_comment_line(
            out, "timing " + meta_escape(timing.name) + " period=" + format_number(timing.period) +
                     " rise=" + format_number(timing.rise) + " fall=" + format_number(timing.fall) +
                     " strobe=" + format_number(timing.strobe) + " clocks=" + clocks);
        out += "  WaveformTable ";
        out += timing.name;
        out += " {\n";
        out += "    Period '";
        out += format_number(timing.period);
        out += suffix;
        out += "';\n";
        out += "    Waveforms {\n";
        for (const Signal& signal : ir.signals) {
            out += "      ";
            out += signal.name;
            out += " { 0 { '0";
            out += suffix;
            out += "'; } 1 { '0";
            out += suffix;
            out += "'; } X { '0";
            out += suffix;
            out += "'; } Z { '0";
            out += suffix;
            out += "'; } }\n";
        }
        out += "    }\n  }\n";
    }
    out += "}\n";

    out += "ScanStructures {\n";
    for (const ScanChain& chain : ir.scan_chains) {
        out += "  ScanChain ";
        out += chain.name;
        out += " {\n";
        if (!chain.scan_in.empty()) {
            out += "    ScanIn ";
            out += chain.scan_in;
            out += ";\n";
        }
        if (!chain.scan_out.empty()) {
            out += "    ScanOut ";
            out += chain.scan_out;
            out += ";\n";
        }
        out += "    ScanLength " + std::to_string(chain.cells.size()) + ";\n";
        out += "    ScanCells";
        for (const std::string& cell : chain.cells) {
            out += " ";
            out += cell.empty() ? "-" : cell;
        }
        out += ";\n  }\n";
    }
    out += "}\n";

    out += "Pattern patterns {\n";
    for (const IrPattern& item : ir.patterns) {
        std::string detects;
        if (item.detects.empty()) {
            detects = "-";
        } else {
            for (std::size_t index = 0; index < item.detects.size(); ++index) {
                if (index != 0) {
                    detects.push_back(',');
                }
                detects += meta_escape(item.detects[index].name);
                detects.push_back(':');
                detects.push_back(item.detects[index].stuck != 0 ? '1' : '0');
            }
        }
        write_comment_line(out, "pattern id=" + std::to_string(item.id) + " coverage=" +
                                    std::to_string(item.coverage) + " detects=" + detects);
        out += "  \\p" + std::to_string(item.id) + "\n";
        std::string wft = ir.timing_sets.empty() ? "default" : ir.timing_sets.front().name;
        if (!item.cycles.empty() && !item.cycles.front().timing_set.empty()) {
            wft = item.cycles.front().timing_set;
        }
        out += "  W " + wft + ";\n";

        for (const Cycle& cycle : item.cycles) {
            std::vector<std::string> mask_names;
            std::vector<std::string> high_z_names;
            for (std::size_t index = 0; index < ir.signals.size(); ++index) {
                if (cycle.mask[index] != 0) {
                    mask_names.push_back(ir.signals[index].name);
                }
                if (cycle.high_z[index] != 0) {
                    high_z_names.push_back(ir.signals[index].name);
                }
            }
            std::string mask_text;
            std::string high_z_text;
            join_meta_list(mask_names, mask_text);
            join_meta_list(high_z_names, high_z_text);
            write_comment_line(out, "cycle timing=" +
                                        (cycle.timing_set.empty() ? std::string("-")
                                                                  : meta_escape(cycle.timing_set)) +
                                        " group=" + std::to_string(cycle.group) +
                                        " mask=" + mask_text + " high_z=" + high_z_text);

            std::vector<std::string_view> drive_names;
            drive_names.reserve(ir.signals.size());
            for (const Signal& signal : ir.signals) {
                drive_names.push_back(signal.name);
            }
            write_vector(out, 'V', drive_names, cycle.drive);

            std::vector<std::string_view> compare_names;
            std::vector<sim::Logic4> compare_values;
            for (std::size_t index = 0; index < ir.signals.size(); ++index) {
                if (cycle.compare[index] == 0) {
                    continue;
                }
                compare_names.push_back(ir.signals[index].name);
                compare_values.push_back(cycle.expected[index]);
            }
            if (!compare_names.empty()) {
                write_vector(out, 'C', compare_names, compare_values);
            }
        }

        for (const ScanFrame& frame : item.frames) {
            std::string pulses;
            join_meta_list(frame.pulses, pulses);
            std::string bits;
            if (frame.bits.empty()) {
                bits = "-";
            } else {
                bits.clear();
                for (std::size_t index = 0; index < frame.bits.size(); ++index) {
                    if (index != 0) {
                        bits.push_back(',');
                    }
                    bits += meta_escape(frame.bits[index]);
                }
            }
            std::string values;
            if (frame.values.empty()) {
                values = "-";
            } else {
                values.clear();
                for (std::size_t index = 0; index < frame.values.size(); ++index) {
                    if (index != 0) {
                        values.push_back(',');
                    }
                    values.push_back(logic4_char(frame.values[index]));
                }
            }
            std::string mask;
            if (frame.mask.empty()) {
                mask = "-";
            } else {
                mask.clear();
                for (std::size_t index = 0; index < frame.mask.size(); ++index) {
                    if (index != 0) {
                        mask.push_back(',');
                    }
                    mask.push_back(frame.mask[index] != 0 ? '1' : '0');
                }
            }
            const std::string group =
                frame.group == kNoFrameGroup ? std::string("-") : std::to_string(frame.group);
            write_comment_line(out, "frame phase=" + std::string(frame_phase_name(frame.phase)) +
                                        " cycle=" + std::to_string(frame.cycle) +
                                        " group=" + group + " pulses=" + pulses + " bits=" + bits +
                                        " values=" + values + " mask=" + mask);
        }
    }
    out += "}\n";
    return out;
}

// ---------------------------------------------------------------------------
// Reader.

enum class TokenKind : std::uint8_t { End, Ident, String, Symbol, Comment };

struct Token {
    TokenKind kind = TokenKind::End;
    std::string text;
    char symbol = 0;
    std::uint32_t line = 1;
    std::uint32_t column = 1;
};

bool is_identifier_char(const char character) {
    const auto c = static_cast<unsigned char>(character);
    if (c <= 0x20) {
        return false;
    }
    switch (character) {
    case '{':
    case '}':
    case ';':
    case '=':
    case '(':
    case ')':
    case ',':
    case '+':
    case '\'':
    case '"':
        return false;
    default:
        return true;
    }
}

struct TokenizeResult {
    bool ok = true;
    std::vector<Token> tokens;
    std::string error;
    std::uint32_t line = 1;
    std::uint32_t column = 1;
};

TokenizeResult tokenize(const std::string_view text) {
    TokenizeResult result;
    std::size_t index = 0;
    std::uint32_t line = 1;
    std::uint32_t column = 1;
    const auto advance = [&]() {
        if (text[index] == '\n') {
            ++line;
            column = 1;
        } else {
            ++column;
        }
        ++index;
    };
    while (index < text.size()) {
        const char character = text[index];
        if (character == ' ' || character == '\t' || character == '\r' || character == '\n') {
            advance();
            continue;
        }
        const std::uint32_t start_line = line;
        const std::uint32_t start_column = column;
        if (character == '/' && index + 1 < text.size() && text[index + 1] == '/') {
            const std::size_t start = index;
            while (index < text.size() && text[index] != '\n') {
                advance();
            }
            const std::string_view body = text.substr(start, index - start);
            constexpr std::string_view kPrefix = "// gmax ";
            if (body.size() >= kPrefix.size() && body.substr(0, kPrefix.size()) == kPrefix) {
                Token token;
                token.kind = TokenKind::Comment;
                token.text = std::string(body.substr(kPrefix.size()));
                token.line = start_line;
                token.column = start_column;
                result.tokens.push_back(std::move(token));
            }
            continue;
        }
        if (character == '/' && index + 1 < text.size() && text[index + 1] == '*') {
            advance();
            advance();
            bool closed = false;
            while (index < text.size()) {
                if (text[index] == '*' && index + 1 < text.size() && text[index + 1] == '/') {
                    advance();
                    advance();
                    closed = true;
                    break;
                }
                advance();
            }
            if (!closed) {
                result.ok = false;
                result.error = "unterminated block comment";
                result.line = start_line;
                result.column = start_column;
                return result;
            }
            continue;
        }
        if (character == '\'' || character == '"') {
            const char quote = character;
            advance();
            std::string value;
            bool closed = false;
            while (index < text.size()) {
                if (text[index] == '\\' && index + 1 < text.size()) {
                    advance();
                    value.push_back(text[index]);
                    advance();
                    continue;
                }
                if (text[index] == quote) {
                    advance();
                    closed = true;
                    break;
                }
                value.push_back(text[index]);
                advance();
            }
            if (!closed) {
                result.ok = false;
                result.error = "unterminated string";
                result.line = start_line;
                result.column = start_column;
                return result;
            }
            Token token;
            token.kind = TokenKind::String;
            token.text = std::move(value);
            token.line = start_line;
            token.column = start_column;
            result.tokens.push_back(std::move(token));
            continue;
        }
        switch (character) {
        case '{':
        case '}':
        case ';':
        case '=':
        case '(':
        case ')':
        case ',':
        case '+': {
            Token token;
            token.kind = TokenKind::Symbol;
            token.symbol = character;
            token.line = start_line;
            token.column = start_column;
            result.tokens.push_back(std::move(token));
            advance();
            continue;
        }
        default:
            break;
        }
        if (is_identifier_char(character)) {
            const std::size_t start = index;
            while (index < text.size() && is_identifier_char(text[index])) {
                advance();
            }
            Token token;
            token.kind = TokenKind::Ident;
            token.text = std::string(text.substr(start, index - start));
            token.line = start_line;
            token.column = start_column;
            result.tokens.push_back(std::move(token));
            continue;
        }
        result.ok = false;
        result.error = std::string("unexpected character '") + character + "'";
        result.line = start_line;
        result.column = start_column;
        return result;
    }
    Token end;
    end.kind = TokenKind::End;
    end.line = line;
    end.column = column;
    result.tokens.push_back(std::move(end));
    return result;
}

struct CycleMeta {
    std::string timing_set;
    std::uint32_t group = kNoFrameGroup;
    std::vector<std::string> mask;
    std::vector<std::string> high_z;
};

class Reader {
  public:
    explicit Reader(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

    StilReadResult run(const bool require_no_pattern);

  private:
    const Token& peek(const std::size_t ahead = 0) const {
        const std::size_t index = pos_ + ahead;
        return index < tokens_.size() ? tokens_[index] : tokens_.back();
    }

    Token take() {
        const Token& token = peek();
        if (pos_ + 1 < tokens_.size()) {
            ++pos_;
        }
        return token;
    }

    bool fail(const Token& token, const std::string& message) {
        if (error_.empty()) {
            error_ = message;
            error_line_ = token.line;
            error_column_ = token.column;
        }
        return false;
    }

    bool expect_symbol(const char symbol, const std::string_view what);
    bool expect_ident(std::string& out, const std::string_view what);
    bool skip_balanced(const char open, const char close);
    bool skip_construct();
    bool handle_comment(const Token& token);
    bool parse_document();
    bool parse_signals();
    bool parse_timing();
    bool parse_waveform_table();
    bool parse_scan_structures();
    bool parse_pattern_block();
    bool parse_vector(const char block);
    bool finalize_cycle();

    int signal_index(const std::string_view name) const;
    int timing_index(const std::string_view name) const;
    int find_or_create_timing(const std::string_view name);
    bool start_pattern(const std::uint32_t id, const std::uint32_t coverage,
                       std::vector<FaultRef> detects, const Token& where);

    std::vector<Token> tokens_;
    std::size_t pos_ = 0;
    PatternIr ir_;
    bool saw_pattern_ = false;
    bool in_pattern_block_ = false;
    std::size_t current_pattern_ = 0;
    bool has_pattern_ = false;
    std::optional<CycleMeta> pending_cycle_;
    bool has_pending_cycle_ = false;
    bool last_cycle_meta_ = false;
    std::size_t last_cycle_ = 0;
    bool has_last_cycle_ = false;
    std::string block_wft_;
    std::string error_;
    std::uint32_t error_line_ = 0;
    std::uint32_t error_column_ = 0;
};

bool Reader::expect_symbol(const char symbol, const std::string_view what) {
    const Token token = take();
    if (token.kind != TokenKind::Symbol || token.symbol != symbol) {
        return fail(token, std::string("expected '") + symbol + "' " + std::string(what));
    }
    return true;
}

bool Reader::expect_ident(std::string& out, const std::string_view what) {
    const Token token = take();
    if (token.kind != TokenKind::Ident) {
        return fail(token, "expected " + std::string(what));
    }
    out = token.text;
    return true;
}

bool Reader::skip_balanced(const char open, const char close) {
    const Token start = take();
    if (start.kind != TokenKind::Symbol || start.symbol != open) {
        return fail(start, std::string("expected '") + open + "'");
    }
    std::size_t depth = 1;
    while (depth > 0) {
        const Token token = take();
        if (token.kind == TokenKind::End) {
            return fail(start, std::string("unterminated '") + open + "' block");
        }
        if (token.kind == TokenKind::Symbol && token.symbol == open) {
            ++depth;
        } else if (token.kind == TokenKind::Symbol && token.symbol == close) {
            --depth;
        }
    }
    return true;
}

// Skips one unknown statement or block: the caller has consumed the leading
// identifier. Handles `Name { ... }`, `Name ( ... ) { ... }`, `Name;` and
// `Name a, b;`.
bool Reader::skip_construct() {
    while (true) {
        const Token& token = peek();
        if (token.kind == TokenKind::End) {
            return true;
        }
        if (token.kind == TokenKind::Symbol && token.symbol == '{') {
            if (!skip_balanced('{', '}')) {
                return false;
            }
            const Token after = peek();
            if (after.kind == TokenKind::Symbol && after.symbol == ';') {
                (void)take();
            }
            return true;
        }
        if (token.kind == TokenKind::Symbol && token.symbol == '(') {
            if (!skip_balanced('(', ')')) {
                return false;
            }
            continue;
        }
        if (token.kind == TokenKind::Symbol && token.symbol == ';') {
            (void)take();
            return true;
        }
        if (token.kind == TokenKind::Symbol && token.symbol == '}') {
            return true;
        }
        if (token.kind == TokenKind::Comment) {
            if (!handle_comment(take())) {
                return false;
            }
            continue;
        }
        (void)take();
    }
}

// Parses key=value tokens after a directive and its optional leading name.
std::vector<std::pair<std::string, std::string>>
parse_key_values(const std::vector<std::string>& words, const std::size_t start) {
    std::vector<std::pair<std::string, std::string>> out;
    for (std::size_t index = start; index < words.size(); ++index) {
        const std::string& word = words[index];
        const std::size_t equals = word.find('=');
        if (equals == std::string::npos) {
            continue;
        }
        out.emplace_back(word.substr(0, equals), word.substr(equals + 1));
    }
    return out;
}

bool Reader::handle_comment(const Token& token) {
    const std::vector<std::string> words = split(token.text, ' ');
    if (words.empty()) {
        return true;
    }
    const std::string& directive = words[0];
    if (directive == "pin-map") {
        if (words.size() >= 2) {
            std::string value;
            if (!meta_unescape(words[1], value)) {
                return fail(token, "invalid pin-map annotation");
            }
            ir_.pin_map = value;
        }
        return true;
    }
    if (directive == "pin") {
        if (words.size() < 4 || words[2] != "=") {
            return fail(token, "invalid pin annotation");
        }
        std::string name;
        std::string pin;
        if (!meta_unescape(words[1], name) || !meta_unescape(words[3], pin)) {
            return fail(token, "invalid pin annotation");
        }
        bool found = false;
        for (Signal& signal : ir_.signals) {
            if (signal.name == name) {
                signal.pin = pin;
                found = true;
                break;
            }
        }
        if (!found) {
            return fail(token, "pin annotation names unknown signal '" + name + "'");
        }
        return true;
    }
    if (directive == "capture") {
        for (const auto& [key, value] : parse_key_values(words, 1)) {
            if (key == "hash") {
                if (!meta_unescape(value, ir_.capture_hash)) {
                    return fail(token, "invalid capture hash annotation");
                }
            } else if (key == "masked_domains") {
                bool ok = false;
                ir_.masked_domains = split_meta_list(value, ok);
                if (!ok) {
                    return fail(token, "invalid masked domains annotation");
                }
            }
        }
        return true;
    }
    if (directive == "timing") {
        if (words.size() < 2) {
            return fail(token, "invalid timing annotation");
        }
        std::string name;
        if (!meta_unescape(words[1], name)) {
            return fail(token, "invalid timing annotation");
        }
        const int index = find_or_create_timing(name);
        if (index < 0) {
            return false;
        }
        TimingSet& timing = ir_.timing_sets[static_cast<std::size_t>(index)];
        for (const auto& [key, value] : parse_key_values(words, 2)) {
            if (key == "clocks") {
                bool ok = false;
                timing.clocks = split_meta_list(value, ok);
                if (!ok) {
                    return fail(token, "invalid clocks annotation");
                }
                continue;
            }
            double number = 0.0;
            std::string number_error;
            if (!parse_number(value, number, number_error)) {
                return fail(token, "invalid timing value: " + number_error);
            }
            if (key == "period") {
                timing.period = number;
            } else if (key == "rise") {
                timing.rise = number;
            } else if (key == "fall") {
                timing.fall = number;
            } else if (key == "strobe") {
                timing.strobe = number;
            }
        }
        return true;
    }
    if (directive == "pattern") {
        if (!in_pattern_block_) {
            return fail(token, "pattern annotation outside a Pattern block");
        }
        if (!finalize_cycle()) {
            return false;
        }
        std::uint32_t id = 0;
        std::uint32_t coverage = 0;
        bool has_id = false;
        std::vector<FaultRef> detects;
        for (const auto& [key, value] : parse_key_values(words, 1)) {
            if (key == "id") {
                if (!parse_u32(value, id)) {
                    return fail(token, "invalid pattern id annotation");
                }
                has_id = true;
            } else if (key == "coverage") {
                if (!parse_u32(value, coverage)) {
                    return fail(token, "invalid coverage annotation");
                }
            } else if (key == "detects") {
                bool ok = true;
                if (value != "-") {
                    for (const std::string& part : split(value, ',')) {
                        const std::size_t colon = part.rfind(':');
                        if (colon == std::string::npos || colon + 1 >= part.size()) {
                            return fail(token, "invalid detects annotation");
                        }
                        std::string fault_name;
                        if (!meta_unescape(part.substr(0, colon), fault_name)) {
                            return fail(token, "invalid detects annotation");
                        }
                        const char stuck = part[colon + 1];
                        if ((stuck != '0' && stuck != '1') || colon + 2 != part.size()) {
                            return fail(token, "invalid stuck value in detects annotation");
                        }
                        detects.push_back({std::move(fault_name),
                                           static_cast<std::uint8_t>(stuck == '1' ? 1 : 0)});
                    }
                }
                if (!ok) {
                    return fail(token, "invalid detects annotation");
                }
            }
        }
        if (!has_id) {
            return fail(token, "pattern annotation has no id");
        }
        return start_pattern(id, coverage, std::move(detects), token);
    }
    if (directive == "cycle") {
        if (!in_pattern_block_) {
            return fail(token, "cycle annotation outside a Pattern block");
        }
        CycleMeta meta;
        for (const auto& [key, value] : parse_key_values(words, 1)) {
            if (key == "timing") {
                if (value != "-") {
                    if (!meta_unescape(value, meta.timing_set)) {
                        return fail(token, "invalid cycle timing annotation");
                    }
                }
            } else if (key == "group") {
                if (value != "-" && !parse_u32(value, meta.group)) {
                    return fail(token, "invalid cycle group annotation");
                }
            } else if (key == "mask" || key == "high_z") {
                bool ok = false;
                std::vector<std::string> names = split_meta_list(value, ok);
                if (!ok) {
                    return fail(token, "invalid cycle name list");
                }
                if (key == "mask") {
                    meta.mask = std::move(names);
                } else {
                    meta.high_z = std::move(names);
                }
            }
        }
        pending_cycle_ = std::move(meta);
        has_pending_cycle_ = true;
        return true;
    }
    if (directive == "frame") {
        if (!in_pattern_block_ || !has_pattern_) {
            return fail(token, "frame annotation outside a Pattern block");
        }
        ScanFrame frame;
        std::string phase;
        bool has_phase = false;
        bool has_bits = false;
        bool has_values = false;
        bool has_mask = false;
        for (const auto& [key, value] : parse_key_values(words, 1)) {
            if (key == "phase") {
                phase = value;
                has_phase = true;
            } else if (key == "cycle") {
                if (!parse_u32(value, frame.cycle)) {
                    return fail(token, "invalid frame cycle annotation");
                }
            } else if (key == "group") {
                if (value != "-" && !parse_u32(value, frame.group)) {
                    return fail(token, "invalid frame group annotation");
                }
            } else if (key == "pulses") {
                bool ok = false;
                frame.pulses = split_meta_list(value, ok);
                if (!ok) {
                    return fail(token, "invalid frame pulses annotation");
                }
            } else if (key == "bits") {
                bool ok = false;
                frame.bits = split_meta_list(value, ok);
                if (!ok) {
                    return fail(token, "invalid frame bits annotation");
                }
                has_bits = true;
            } else if (key == "values") {
                if (value != "-") {
                    for (const std::string& character : split(value, ',')) {
                        sim::Logic4 parsed = sim::Logic4::X;
                        if (character.size() != 1 || !parse_logic4_char(character[0], parsed)) {
                            return fail(token, "invalid frame value annotation");
                        }
                        frame.values.push_back(parsed);
                    }
                }
                has_values = true;
            } else if (key == "mask") {
                if (value != "-") {
                    for (const std::string& character : split(value, ',')) {
                        if (character != "0" && character != "1") {
                            return fail(token, "invalid frame mask annotation");
                        }
                        frame.mask.push_back(character == "1" ? 1 : 0);
                    }
                }
                has_mask = true;
            }
        }
        if (!has_phase) {
            return fail(token, "frame annotation has no phase");
        }
        if (phase == "load") {
            frame.phase = FramePhase::Load;
        } else if (phase == "capture") {
            frame.phase = FramePhase::Capture;
        } else if (phase == "unload") {
            frame.phase = FramePhase::Unload;
        } else if (phase == "compare") {
            frame.phase = FramePhase::Compare;
        } else {
            return fail(token, "unknown frame phase '" + phase + "'");
        }
        if (!has_bits || !has_values || !has_mask) {
            return fail(token, "frame annotation needs bits, values and mask");
        }
        if (frame.values.size() != frame.bits.size() || frame.mask.size() != frame.bits.size()) {
            return fail(token, "frame annotation values or mask do not match its bits");
        }
        ir_.patterns[current_pattern_].frames.push_back(std::move(frame));
        return true;
    }
    return true;
}

int Reader::signal_index(const std::string_view name) const {
    for (std::size_t index = 0; index < ir_.signals.size(); ++index) {
        if (ir_.signals[index].name == name) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

int Reader::timing_index(const std::string_view name) const {
    for (std::size_t index = 0; index < ir_.timing_sets.size(); ++index) {
        if (ir_.timing_sets[index].name == name) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

int Reader::find_or_create_timing(const std::string_view name) {
    const int existing = timing_index(name);
    if (existing >= 0) {
        return existing;
    }
    TimingSet timing;
    timing.name = std::string(name);
    ir_.timing_sets.push_back(std::move(timing));
    return static_cast<int>(ir_.timing_sets.size() - 1);
}

bool Reader::start_pattern(const std::uint32_t id, const std::uint32_t coverage,
                           std::vector<FaultRef> detects, const Token& where) {
    for (const IrPattern& existing : ir_.patterns) {
        if (existing.id == id) {
            return fail(where, "duplicate pattern id " + std::to_string(id));
        }
    }
    IrPattern item;
    item.id = id;
    item.coverage = coverage;
    item.detects = std::move(detects);
    ir_.patterns.push_back(std::move(item));
    current_pattern_ = ir_.patterns.size() - 1;
    has_pattern_ = true;
    saw_pattern_ = true;
    has_last_cycle_ = false;
    return true;
}

// Applies the pending cycle metadata to the last cycle, or the default derived
// mask when the cycle came from a document without gmax annotations.
bool Reader::finalize_cycle() {
    if (!has_last_cycle_) {
        return true;
    }
    Cycle& cycle = ir_.patterns[current_pattern_].cycles[last_cycle_];
    if (last_cycle_meta_) {
        return true;
    }
    for (std::size_t index = 0; index < ir_.signals.size(); ++index) {
        if (cycle.compare[index] != 0 && cycle.expected[index] == sim::Logic4::X) {
            cycle.mask[index] = 1;
        }
        if (cycle.drive[index] == sim::Logic4::Z || cycle.expected[index] == sim::Logic4::Z) {
            cycle.high_z[index] = 1;
        }
    }
    return true;
}

bool Reader::parse_signals() {
    if (!expect_symbol('{', "to open Signals")) {
        return false;
    }
    while (true) {
        const Token token = peek();
        if (token.kind == TokenKind::End) {
            return fail(token, "unterminated Signals block");
        }
        if (token.kind == TokenKind::Symbol && token.symbol == '}') {
            (void)take();
            return true;
        }
        if (token.kind == TokenKind::Comment) {
            if (!handle_comment(take())) {
                return false;
            }
            continue;
        }
        std::string name;
        if (!expect_ident(name, "a signal name")) {
            return false;
        }
        std::string direction;
        if (!expect_ident(direction, "a signal direction")) {
            return false;
        }
        SignalDirection parsed = SignalDirection::Input;
        if (direction == "In") {
            parsed = SignalDirection::Input;
        } else if (direction == "Out") {
            parsed = SignalDirection::Output;
        } else if (direction == "Inout") {
            parsed = SignalDirection::Inout;
        } else {
            return fail(token, "unknown signal direction '" + direction + "'");
        }
        if (!expect_symbol(';', "after a signal declaration")) {
            return false;
        }
        if (signal_index(name) >= 0) {
            return fail(token, "signal '" + name + "' is declared twice");
        }
        const std::string pin = name;
        ir_.signals.push_back({std::move(name), parsed, pin});
    }
}

bool Reader::parse_waveform_table() {
    std::string name;
    if (!expect_ident(name, "a waveform table name")) {
        return false;
    }
    if (!expect_symbol('{', "to open a WaveformTable")) {
        return false;
    }
    const int created = find_or_create_timing(name);
    if (created < 0) {
        return false;
    }
    while (true) {
        const Token token = peek();
        if (token.kind == TokenKind::End) {
            return fail(token, "unterminated WaveformTable");
        }
        if (token.kind == TokenKind::Symbol && token.symbol == '}') {
            (void)take();
            return true;
        }
        if (token.kind == TokenKind::Comment) {
            if (!handle_comment(take())) {
                return false;
            }
            continue;
        }
        if (token.kind != TokenKind::Ident) {
            return fail(token, "unexpected token in WaveformTable");
        }
        const Token keyword = take();
        if (keyword.text == "Period") {
            const Token value = take();
            if (value.kind != TokenKind::Ident && value.kind != TokenKind::String) {
                return fail(value, "expected a Period value");
            }
            if (!expect_symbol(';', "after Period")) {
                return false;
            }
            double number = 0.0;
            std::string number_error;
            if (!parse_number(value.text, number, number_error)) {
                return fail(value, number_error);
            }
            const int index = timing_index(name);
            if (index >= 0) {
                ir_.timing_sets[static_cast<std::size_t>(index)].period = number;
            }
        } else if (keyword.text == "Waveforms") {
            if (!skip_balanced('{', '}')) {
                return false;
            }
        } else if (!skip_construct()) {
            return false;
        }
    }
}

bool Reader::parse_timing() {
    if (!expect_symbol('{', "to open Timing")) {
        return false;
    }
    while (true) {
        const Token token = peek();
        if (token.kind == TokenKind::End) {
            return fail(token, "unterminated Timing block");
        }
        if (token.kind == TokenKind::Symbol && token.symbol == '}') {
            (void)take();
            return true;
        }
        if (token.kind == TokenKind::Comment) {
            if (!handle_comment(take())) {
                return false;
            }
            continue;
        }
        if (token.kind != TokenKind::Ident) {
            return fail(token, "unexpected token in Timing");
        }
        const Token keyword = take();
        if (keyword.text == "WaveformTable") {
            if (!parse_waveform_table()) {
                return false;
            }
        } else if (keyword.text == "TimeUnit") {
            const Token value = take();
            if (value.kind != TokenKind::Ident && value.kind != TokenKind::String) {
                return fail(value, "expected a TimeUnit value");
            }
            if (!expect_symbol(';', "after TimeUnit")) {
                return false;
            }
        } else if (!skip_construct()) {
            return false;
        }
    }
}

bool Reader::parse_scan_structures() {
    if (!expect_symbol('{', "to open ScanStructures")) {
        return false;
    }
    while (true) {
        const Token token = peek();
        if (token.kind == TokenKind::End) {
            return fail(token, "unterminated ScanStructures block");
        }
        if (token.kind == TokenKind::Symbol && token.symbol == '}') {
            (void)take();
            return true;
        }
        if (token.kind == TokenKind::Comment) {
            if (!handle_comment(take())) {
                return false;
            }
            continue;
        }
        if (token.kind != TokenKind::Ident) {
            return fail(token, "unexpected token in ScanStructures");
        }
        const Token keyword = take();
        if (keyword.text != "ScanChain") {
            if (!skip_construct()) {
                return false;
            }
            continue;
        }
        ScanChain chain;
        if (!expect_ident(chain.name, "a ScanChain name")) {
            return false;
        }
        if (!expect_symbol('{', "to open a ScanChain")) {
            return false;
        }
        while (true) {
            const Token inner = peek();
            if (inner.kind == TokenKind::End) {
                return fail(inner, "unterminated ScanChain");
            }
            if (inner.kind == TokenKind::Symbol && inner.symbol == '}') {
                (void)take();
                break;
            }
            if (inner.kind == TokenKind::Comment) {
                if (!handle_comment(take())) {
                    return false;
                }
                continue;
            }
            if (inner.kind != TokenKind::Ident) {
                return fail(inner, "unexpected token in ScanChain");
            }
            const Token member = take();
            if (member.text == "ScanIn" || member.text == "ScanOut") {
                std::string value;
                if (!expect_ident(value, "a scan pin name")) {
                    return false;
                }
                if (!expect_symbol(';', "after a scan pin")) {
                    return false;
                }
                if (value == "-") {
                    value.clear();
                }
                if (member.text == "ScanIn") {
                    chain.scan_in = value;
                } else {
                    chain.scan_out = value;
                }
            } else if (member.text == "ScanLength") {
                const Token value = take();
                if (value.kind != TokenKind::Ident) {
                    return fail(value, "expected a ScanLength value");
                }
                if (!expect_symbol(';', "after ScanLength")) {
                    return false;
                }
                std::uint32_t length = 0;
                if (!parse_u32(value.text, length)) {
                    return fail(value, "invalid ScanLength");
                }
            } else if (member.text == "ScanCells") {
                while (true) {
                    const Token cell = peek();
                    if (cell.kind == TokenKind::Symbol && cell.symbol == ';') {
                        (void)take();
                        break;
                    }
                    if (cell.kind != TokenKind::Ident) {
                        return fail(cell, "expected a scan cell name or ';'");
                    }
                    (void)take();
                    chain.cells.push_back(cell.text == "-" ? std::string() : cell.text);
                }
            } else if (!skip_construct()) {
                return false;
            }
        }
        ir_.scan_chains.push_back(std::move(chain));
    }
}

bool Reader::parse_vector(const char block) {
    const Token start = take();
    if (start.kind != TokenKind::Ident || start.text != std::string(1, block)) {
        return fail(start, "expected a vector block");
    }
    if (!expect_symbol('{', "to open a vector block")) {
        return false;
    }
    std::vector<std::pair<std::string, sim::Logic4>> assignments;
    while (true) {
        const Token token = peek();
        if (token.kind == TokenKind::End) {
            return fail(token, "unterminated vector block");
        }
        if (token.kind == TokenKind::Symbol && token.symbol == '}') {
            (void)take();
            break;
        }
        if (token.kind != TokenKind::Ident) {
            return fail(token, "expected a signal assignment");
        }
        const Token name = take();
        if (!expect_symbol('=', "in a signal assignment")) {
            return false;
        }
        const Token value = take();
        if (value.kind != TokenKind::Ident || value.text.size() != 1) {
            return fail(value, "expected a logic value");
        }
        sim::Logic4 parsed = sim::Logic4::X;
        if (!parse_logic4_char(value.text[0], parsed)) {
            return fail(value, "invalid logic value '" + value.text + "'");
        }
        if (!expect_symbol(';', "after a signal assignment")) {
            return false;
        }
        if (signal_index(name.text) < 0) {
            return fail(name, "vector names unknown signal '" + name.text + "'");
        }
        assignments.emplace_back(name.text, parsed);
    }

    if (block == 'V') {
        if (!finalize_cycle()) {
            return false;
        }
        if (!has_pattern_) {
            if (!in_pattern_block_) {
                return fail(start, "V block outside a Pattern block");
            }
            std::uint32_t next_id = 0;
            bool taken = true;
            while (taken) {
                taken = false;
                for (const IrPattern& existing : ir_.patterns) {
                    if (existing.id == next_id) {
                        taken = true;
                        ++next_id;
                        break;
                    }
                }
            }
            std::vector<FaultRef> none;
            if (!start_pattern(next_id, 0, std::move(none), start)) {
                return false;
            }
        }
        Cycle cycle;
        cycle.drive.assign(ir_.signals.size(), sim::Logic4::X);
        cycle.expected.assign(ir_.signals.size(), sim::Logic4::X);
        cycle.compare.assign(ir_.signals.size(), 0);
        cycle.mask.assign(ir_.signals.size(), 0);
        cycle.high_z.assign(ir_.signals.size(), 0);
        for (const auto& [name, value] : assignments) {
            const int index = signal_index(name);
            cycle.drive[static_cast<std::size_t>(index)] = value;
        }
        last_cycle_meta_ = has_pending_cycle_;
        if (has_pending_cycle_) {
            const CycleMeta& meta = *pending_cycle_;
            cycle.timing_set = meta.timing_set;
            cycle.group = meta.group;
            for (const std::string& name : meta.mask) {
                const int index = signal_index(name);
                if (index < 0) {
                    return fail(start, "cycle mask names unknown signal '" + name + "'");
                }
                cycle.mask[static_cast<std::size_t>(index)] = 1;
            }
            for (const std::string& name : meta.high_z) {
                const int index = signal_index(name);
                if (index < 0) {
                    return fail(start, "cycle high_z names unknown signal '" + name + "'");
                }
                cycle.high_z[static_cast<std::size_t>(index)] = 1;
            }
        } else {
            cycle.timing_set = block_wft_ == "default" ? std::string() : block_wft_;
            cycle.group = kNoFrameGroup;
        }
        has_pending_cycle_ = false;
        ir_.patterns[current_pattern_].cycles.push_back(std::move(cycle));
        last_cycle_ = ir_.patterns[current_pattern_].cycles.size() - 1;
        has_last_cycle_ = true;
        return true;
    }

    if (!has_pattern_ || !has_last_cycle_) {
        return fail(start, "C block with no preceding V block");
    }
    Cycle& cycle = ir_.patterns[current_pattern_].cycles[last_cycle_];
    for (const auto& [name, value] : assignments) {
        const int index = signal_index(name);
        cycle.expected[static_cast<std::size_t>(index)] = value;
        cycle.compare[static_cast<std::size_t>(index)] = 1;
    }
    return true;
}

bool Reader::parse_pattern_block() {
    std::string block_name;
    if (!expect_ident(block_name, "a Pattern block name")) {
        return false;
    }
    (void)block_name;
    if (!expect_symbol('{', "to open a Pattern block")) {
        return false;
    }
    in_pattern_block_ = true;
    has_pattern_ = false;
    has_last_cycle_ = false;
    has_pending_cycle_ = false;
    block_wft_.clear();
    while (true) {
        const Token token = peek();
        if (token.kind == TokenKind::End) {
            return fail(token, "unterminated Pattern block");
        }
        if (token.kind == TokenKind::Symbol && token.symbol == '}') {
            (void)take();
            if (!finalize_cycle()) {
                return false;
            }
            in_pattern_block_ = false;
            return true;
        }
        if (token.kind == TokenKind::Comment) {
            if (!handle_comment(take())) {
                return false;
            }
            continue;
        }
        if (token.kind != TokenKind::Ident) {
            return fail(token, "unexpected token in Pattern block");
        }
        if (token.text == "W") {
            (void)take();
            std::string wft;
            if (!expect_ident(wft, "a waveform table name after W")) {
                return false;
            }
            if (!expect_symbol(';', "after W")) {
                return false;
            }
            block_wft_ = wft;
            continue;
        }
        if (token.text == "V" || token.text == "C") {
            const char block = token.text[0];
            if (!parse_vector(block)) {
                return false;
            }
            continue;
        }
        if (!token.text.empty() && token.text[0] == '\\') {
            (void)take();
            continue;
        }
        (void)take();
        if (!skip_construct()) {
            return false;
        }
    }
}

bool Reader::parse_document() {
    if (peek().kind != TokenKind::Ident || peek().text != "STIL") {
        return fail(peek(), "expected 'STIL 1.1;' header");
    }
    (void)take();
    const Token version = take();
    if ((version.kind != TokenKind::Ident && version.kind != TokenKind::String) ||
        version.text != "1.1") {
        return fail(version, "expected STIL version 1.1");
    }
    if (!expect_symbol(';', "after the STIL version")) {
        return false;
    }
    while (true) {
        const Token token = peek();
        if (token.kind == TokenKind::End) {
            break;
        }
        if (token.kind == TokenKind::Comment) {
            if (!handle_comment(take())) {
                return false;
            }
            continue;
        }
        if (token.kind != TokenKind::Ident) {
            return fail(token, "unexpected token at top level");
        }
        const Token block = take();
        if (block.text == "Signals") {
            if (!parse_signals()) {
                return false;
            }
        } else if (block.text == "Timing") {
            if (!parse_timing()) {
                return false;
            }
        } else if (block.text == "ScanStructures") {
            if (!parse_scan_structures()) {
                return false;
            }
        } else if (block.text == "Pattern") {
            if (!parse_pattern_block()) {
                return false;
            }
        } else if (block.text == "SignalGroups") {
            // Group definitions are declared by the writer and do not change
            // the IR; parse them permissively.
            while (peek().kind == TokenKind::Comment) {
                if (!handle_comment(take())) {
                    return false;
                }
            }
            if (peek().kind == TokenKind::Symbol && peek().symbol == '{') {
                if (!skip_balanced('{', '}')) {
                    return false;
                }
            } else if (!skip_construct()) {
                return false;
            }
        } else if (!skip_construct()) {
            return false;
        }
    }
    if (!finalize_cycle()) {
        return false;
    }
    return true;
}

StilReadResult Reader::run(const bool require_no_pattern) {
    StilReadResult result;
    const bool parsed = parse_document();
    if (!parsed) {
        result.ok = false;
        result.error = error_.empty() ? "invalid STIL document" : error_;
        result.line = error_line_;
        result.column = error_column_;
        return result;
    }
    if (require_no_pattern && saw_pattern_) {
        result.ok = false;
        result.error = "an SPF procedure file carries no Pattern block";
        result.line = 1;
        result.column = 1;
        return result;
    }
    std::string reason;
    if (!valid_ir(ir_, reason)) {
        result.ok = false;
        result.error = reason;
        result.line = 1;
        result.column = 1;
        return result;
    }
    result.ok = true;
    result.kind = saw_pattern_ ? DocumentKind::Stil : DocumentKind::Spf;
    result.ir = std::move(ir_);
    return result;
}

}  // namespace

std::string write_stil(const PatternIr& ir, const StilOptions& options) {
    return write_stil_impl(ir, options);
}

std::string_view document_kind_name(const DocumentKind kind) {
    switch (kind) {
    case DocumentKind::Stil:
        return "stil";
    case DocumentKind::Spf:
        return "spf";
    }
    return "unknown";
}

StilReadResult read_stil(const std::string_view text) {
    TokenizeResult tokens = tokenize(text);
    if (!tokens.ok) {
        StilReadResult result;
        result.error = std::move(tokens.error);
        result.line = tokens.line;
        result.column = tokens.column;
        return result;
    }
    Reader reader(std::move(tokens.tokens));
    return reader.run(false);
}

StilReadResult read_spf(const std::string_view text) {
    TokenizeResult tokens = tokenize(text);
    if (!tokens.ok) {
        StilReadResult result;
        result.error = std::move(tokens.error);
        result.line = tokens.line;
        result.column = tokens.column;
        return result;
    }
    Reader reader(std::move(tokens.tokens));
    return reader.run(true);
}

}  // namespace gmax::pattern
