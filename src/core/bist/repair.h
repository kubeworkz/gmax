#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/bist/march.h"

namespace gmax::bist {

// WP-514: built-in self-repair analysis (BIRA) for one SRAM macro. The analyzer
// maps injected cell defects to row and column defects, finds a deterministic
// repair that uses at most the configured spare rows and columns, and encodes
// that repair as a fuse map and signature. TBD-15 (the production redundancy
// and eFuse specification) is not available yet, so the fuse encoding is the
// generic map defined here, not a vendor programming format.

struct CellDefect {
    std::uint32_t row = 0;
    std::uint32_t column = 0;

    friend bool operator==(const CellDefect&, const CellDefect&) = default;
};

struct RepairConfig {
    std::uint32_t redundant_rows = 1;
    std::uint32_t redundant_columns = 1;
    std::uint32_t fuse_word_bits = 32;
};

struct RepairPlan {
    // False when the shape, configuration or defect list was refused.
    bool ok = false;
    std::string error;
    // True when a repair using the spare rows and columns covers every defect.
    bool repairable = false;
    std::vector<std::uint32_t> repaired_rows;
    std::vector<std::uint32_t> repaired_columns;
    // When unrepairable, the defects that no allowed row/column repair covers,
    // in sorted order. Empty when repairable.
    std::vector<CellDefect> uncovered;
    bool has_fuse = false;
    std::uint32_t fuse_bit_count = 0;
    std::vector<std::uint32_t> fuse_words;
    // CRC-32/ISO-HDLC applied to the fuse bits in order, bit 0 first.
    std::uint32_t fuse_signature = 0;
};

// Analyzes `defects` on a macro with `shape`. Duplicate defects are counted
// once. The search prefers the repair with the fewest spare lines and breaks
// ties by the sorted row list, then the sorted column list, so the result is
// deterministic.
RepairPlan analyze_repair(MemoryShape shape, const std::vector<CellDefect>& defects,
                          const RepairConfig& config = {});

// JSON report writer for one RepairPlan. Names are escaped by the caller in the
// macro field; this helper takes only plain identifiers and numbers.
std::string repair_report_json(const std::string& macro_name, MemoryShape shape,
                               const std::vector<CellDefect>& defects, const RepairPlan& plan,
                               const RepairConfig& config);

struct DefectParseResult {
    bool ok = false;
    std::vector<CellDefect> defects;
    std::vector<std::string> errors;
};

// Parses a JSON array of defect objects. Each object has integer fields
// "row" and "column", or "address" and "bit". The fields are 0-based and must
// fit in 32 bits; the macro shape check happens in analyze_repair.
DefectParseResult parse_defects(std::string_view text);
DefectParseResult read_defects_file(const std::string& path);

}  // namespace gmax::bist
