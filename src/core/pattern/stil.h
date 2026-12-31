#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "core/pattern/ir.h"

namespace gmax::pattern {

// WP-106: the STIL 1.1 writer and the STIL/SPF reader over the canonical IR.
//
// The written subset is architecture 12.2's: a `STIL 1.1;` header, `Signals`,
// `SignalGroups`, `Timing`/`WaveformTable`, `ScanStructures`/`ScanChain`, and
// `Pattern` blocks with `W` waveform-table references, `V` drive vectors, `C`
// compare vectors and pattern labels. Fields the common STIL 1.1 subset has no
// standard home for - the versioned physical pin map, the drive/strobe times
// inside a timing set, per-cycle masks and high-Z flags, and the scan-frame bit
// order and values - are written as `// gmax ...` annotation comments (STIL
// comments, additive per ADR-010 rule 7). The reader restores them, so a
// write/read round trip is structurally equal over the IR; whitespace and
// comment text outside those annotations are not part of equality.

struct StilOptions {
    // The time unit written into waveform tables, e.g. "1ns" writes periods as
    // "<value>ns". The IR stores numbers, not units.
    std::string time_unit = "1ns";
};

std::string write_stil(const PatternIr& ir, const StilOptions& options = {});

enum class DocumentKind : std::uint8_t {
    Stil,
    // A STIL procedure file: STIL without any Pattern block. The reader accepts
    // both through the same grammar and reports which one it saw.
    Spf,
};

std::string_view document_kind_name(DocumentKind kind);

struct StilReadResult {
    bool ok = false;
    DocumentKind kind = DocumentKind::Stil;
    PatternIr ir;
    std::string error;
    std::uint32_t line = 0;
    std::uint32_t column = 0;
};

// Reads the STIL 1.1 subset the writer produces, and the pattern-less SPF form.
// Unknown top-level blocks (for example `Procedures` or `PatternExec`) are
// skipped; a malformed known block, an unknown signal, a non-canonical vector
// or an unterminated construct is an error with a line and column, never a
// crash.
StilReadResult read_stil(std::string_view text);

// Reads a STIL procedure file. A document carrying a Pattern block is refused.
StilReadResult read_spf(std::string_view text);

}  // namespace gmax::pattern
