#include "core/bist/repair.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/frontend/json.h"

namespace gmax::bist {
namespace {

std::uint32_t index_bits(const std::uint32_t count) {
    std::uint32_t bits = 1;
    while (bits < 31 && (std::uint64_t{1} << bits) < count) {
        ++bits;
    }
    return bits;
}

bool read_defect_integer(const frontend::JsonValue& object, const std::string_view key,
                         std::uint32_t& value) {
    const frontend::JsonValue* field = object.find(key);
    if (field == nullptr || field->kind != frontend::JsonValue::Kind::Number ||
        !std::isfinite(field->number) || std::floor(field->number) != field->number ||
        field->number < 0.0 ||
        field->number > static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
        return false;
    }
    value = static_cast<std::uint32_t>(field->number);
    return true;
}

std::string escape_json(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    return out;
}

std::string hex32(const std::uint32_t value) {
    std::ostringstream out;
    out << std::hex << std::setw(8) << std::setfill('0') << value;
    return out.str();
}

}  // namespace

RepairPlan analyze_repair(const MemoryShape shape, const std::vector<CellDefect>& defects,
                          const RepairConfig& config) {
    RepairPlan plan;
    if (!shape.valid()) {
        plan.error = "memory shape is invalid";
        return plan;
    }
    if (config.redundant_rows > shape.words() || config.redundant_columns > shape.data_bits) {
        plan.error = "redundancy exceeds the macro geometry";
        return plan;
    }
    if (config.fuse_word_bits == 0 || config.fuse_word_bits > 63) {
        plan.error = "fuse word width must be 1..63 bits";
        return plan;
    }

    // Deduplicate and sort defects; row is the word address, column the data bit.
    std::vector<CellDefect> clean;
    clean.reserve(defects.size());
    for (const CellDefect& defect : defects) {
        if (defect.row >= shape.words() || defect.column >= shape.data_bits) {
            plan.error = "defect (" + std::to_string(defect.row) + ", " +
                         std::to_string(defect.column) + ") is outside the macro geometry";
            return plan;
        }
        clean.push_back(defect);
    }
    std::sort(clean.begin(), clean.end(), [](const CellDefect& left, const CellDefect& right) {
        if (left.row != right.row) {
            return left.row < right.row;
        }
        return left.column < right.column;
    });
    clean.erase(std::unique(clean.begin(), clean.end()), clean.end());

    plan.ok = true;
    if (clean.empty()) {
        plan.repairable = true;
    } else {
        std::vector<std::uint32_t> best_rows;
        std::vector<std::uint32_t> best_columns;
        bool have_best = false;
        std::uint64_t best_cost = std::numeric_limits<std::uint64_t>::max();
        std::uint64_t nodes = 0;
        bool aborted = false;

        const auto better = [&](const std::vector<std::uint32_t>& rows,
                                const std::vector<std::uint32_t>& columns) {
            if (!have_best) {
                return true;
            }
            if (rows.size() + columns.size() != best_cost) {
                return rows.size() + columns.size() < best_cost;
            }
            if (rows != best_rows) {
                return rows < best_rows;
            }
            return columns < best_columns;
        };

        std::vector<std::uint32_t> rows;
        std::vector<std::uint32_t> columns;
        const auto covers = [&](const CellDefect& defect) {
            return std::find(rows.begin(), rows.end(), defect.row) != rows.end() ||
                   std::find(columns.begin(), columns.end(), defect.column) != columns.end();
        };

        const auto search = [&](const auto& self) -> void {
            if (aborted) {
                return;
            }
            if (++nodes > 1000000) {
                aborted = true;
                return;
            }
            const std::uint64_t cost = rows.size() + columns.size();
            if (have_best && cost > best_cost) {
                return;
            }
            const CellDefect* first = nullptr;
            for (const CellDefect& defect : clean) {
                if (!covers(defect)) {
                    first = &defect;
                    break;
                }
            }
            if (first == nullptr) {
                if (better(rows, columns)) {
                    have_best = true;
                    best_cost = cost;
                    best_rows = rows;
                    best_columns = columns;
                }
                return;
            }
            if (rows.size() < config.redundant_rows) {
                rows.push_back(first->row);
                std::sort(rows.begin(), rows.end());
                self(self);
                rows.erase(std::find(rows.begin(), rows.end(), first->row));
            }
            if (columns.size() < config.redundant_columns) {
                columns.push_back(first->column);
                std::sort(columns.begin(), columns.end());
                self(self);
                columns.erase(std::find(columns.begin(), columns.end(), first->column));
            }
        };
        search(search);
        if (aborted) {
            plan.ok = false;
            plan.error = "repair search exceeded the node limit";
            return plan;
        }
        if (have_best) {
            plan.repairable = true;
            plan.repaired_rows = std::move(best_rows);
            plan.repaired_columns = std::move(best_columns);
        } else {
            plan.repairable = false;
            plan.uncovered = clean;
        }
    }

    if (plan.repairable) {
        const std::uint32_t row_index_bits = index_bits(static_cast<std::uint32_t>(shape.words()));
        const std::uint32_t column_index_bits = index_bits(shape.data_bits);
        std::vector<std::uint8_t> fuse_bits;
        const auto push_value = [&](const std::uint32_t value, const std::uint32_t bits) {
            for (std::uint32_t bit = 0; bit < bits; ++bit) {
                fuse_bits.push_back(static_cast<std::uint8_t>((value >> bit) & 1u));
            }
        };
        for (std::uint32_t slot = 0; slot < config.redundant_rows; ++slot) {
            const std::uint32_t value = slot < plan.repaired_rows.size()
                                            ? plan.repaired_rows[slot]
                                            : ((std::uint32_t{1} << row_index_bits) - 1u);
            push_value(value, row_index_bits);
        }
        for (std::uint32_t slot = 0; slot < config.redundant_columns; ++slot) {
            const std::uint32_t value = slot < plan.repaired_columns.size()
                                            ? plan.repaired_columns[slot]
                                            : ((std::uint32_t{1} << column_index_bits) - 1u);
            push_value(value, column_index_bits);
        }
        std::uint32_t crc = 0xFFFFFFFFu;
        for (const std::uint8_t bit : fuse_bits) {
            crc = crc32_bit(crc, bit);
        }
        plan.has_fuse = true;
        plan.fuse_bit_count = static_cast<std::uint32_t>(fuse_bits.size());
        plan.fuse_signature = crc ^ 0xFFFFFFFFu;

        const std::size_t word_count =
            (fuse_bits.size() + config.fuse_word_bits - 1) / config.fuse_word_bits;
        plan.fuse_words.assign(word_count, 0);
        for (std::size_t index = 0; index < fuse_bits.size(); ++index) {
            if (fuse_bits[index] != 0) {
                const std::size_t word = index / config.fuse_word_bits;
                const std::uint32_t offset =
                    static_cast<std::uint32_t>(index % config.fuse_word_bits);
                plan.fuse_words[word] |= (std::uint32_t{1} << offset);
            }
        }
    }
    return plan;
}

std::string repair_report_json(const std::string& macro_name, const MemoryShape shape,
                               const std::vector<CellDefect>& defects, const RepairPlan& plan,
                               const RepairConfig& config) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax-bist-repair-1\""
        << ",\"macro\":\"" << escape_json(macro_name) << "\""
        << ",\"shape\":{\"address_bits\":" << shape.address_bits
        << ",\"data_bits\":" << shape.data_bits << "}"
        << ",\"redundancy\":{\"rows\":" << config.redundant_rows
        << ",\"columns\":" << config.redundant_columns << "}"
        << ",\"defects\":" << defects.size() << ",\"ok\":" << (plan.ok ? "true" : "false")
        << ",\"repairable\":" << (plan.repairable ? "true" : "false") << ",\"repaired_rows\":[" <<
        [&]() {
            std::string list;
            for (std::size_t i = 0; i < plan.repaired_rows.size(); ++i) {
                if (i != 0) {
                    list += ',';
                }
                list += std::to_string(plan.repaired_rows[i]);
            }
            return list;
        }()
        << "]"
        << ",\"repaired_columns\":[" <<
        [&]() {
            std::string list;
            for (std::size_t i = 0; i < plan.repaired_columns.size(); ++i) {
                if (i != 0) {
                    list += ',';
                }
                list += std::to_string(plan.repaired_columns[i]);
            }
            return list;
        }()
        << "]"
        << ",\"fuse\":{\"present\":" << (plan.has_fuse ? "true" : "false")
        << ",\"bits\":" << plan.fuse_bit_count << ",\"word_bits\":" << config.fuse_word_bits
        << ",\"words\":[\"";
    for (std::size_t i = 0; i < plan.fuse_words.size(); ++i) {
        if (i != 0) {
            out << "\",\"";
        }
        out << hex32(plan.fuse_words[i]);
    }
    out << "\"],\"signature\":\"" << hex32(plan.fuse_signature) << "\"}"
        << ",\"uncovered\":[" <<
        [&]() {
            std::string list;
            for (std::size_t i = 0; i < plan.uncovered.size(); ++i) {
                if (i != 0) {
                    list += ',';
                }
                list += "{\"row\":" + std::to_string(plan.uncovered[i].row) +
                        ",\"column\":" + std::to_string(plan.uncovered[i].column) + "}";
            }
            return list;
        }()
        << "]";
    if (!plan.error.empty()) {
        out << ",\"error\":\"" << escape_json(plan.error) << "\"";
    }
    out << ",\"note\":\"generic fuse map; TBD-15 production eFuse format is not frozen\"}\n";
    return out.str();
}

DefectParseResult parse_defects(const std::string_view text) {
    DefectParseResult result;
    frontend::JsonValue root;
    std::string parse_error;
    if (!frontend::parse_json(text, root, parse_error)) {
        result.errors.push_back("invalid JSON: " + parse_error);
        return result;
    }
    if (!root.is_array()) {
        result.errors.push_back("the defect document must be a JSON array");
        return result;
    }
    for (std::size_t index = 0; index < root.array.size(); ++index) {
        const frontend::JsonValue& item = *root.array[index];
        const std::string where = "defect " + std::to_string(index) + ": ";
        if (!item.is_object()) {
            result.errors.push_back(where + "must be an object");
            continue;
        }
        CellDefect defect;
        bool ok = false;
        if (item.find("row") != nullptr || item.find("column") != nullptr) {
            std::uint32_t row = 0;
            std::uint32_t column = 0;
            if (read_defect_integer(item, "row", row) &&
                read_defect_integer(item, "column", column)) {
                defect = {row, column};
                ok = true;
            }
        } else if (read_defect_integer(item, "address", defect.row) &&
                   read_defect_integer(item, "bit", defect.column)) {
            ok = true;
        }
        if (!ok) {
            result.errors.push_back(where +
                                    "expected integer 'row' and 'column' (or 'address' and 'bit')");
            continue;
        }
        result.defects.push_back(defect);
    }
    result.ok = result.errors.empty();
    if (!result.ok) {
        result.defects.clear();
    }
    return result;
}

DefectParseResult read_defects_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        DefectParseResult result;
        result.errors.push_back("cannot read defect file '" + path + "'");
        return result;
    }
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    if (file.bad()) {
        DefectParseResult result;
        result.errors.push_back("cannot read defect file '" + path + "'");
        return result;
    }
    DefectParseResult result = parse_defects(text);
    if (!result.ok && !result.errors.empty()) {
        for (std::string& error : result.errors) {
            error = path + ": " + error;
        }
    }
    return result;
}

}  // namespace gmax::bist
