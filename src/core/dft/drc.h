#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/db/constraints.h"
#include "core/db/design.h"
#include "core/db/flat.h"
#include "core/db/string_table.h"
#include "core/dft/scan_map.h"

namespace gmax::drc {

// WP-103: the scan DRC engine (architecture 8.3). It evaluates the rule set
// DFT001-DFT020 over the flattened graph, with union-find clock domains, Tarjan
// SCC for combinational loops and fanin/fanout cone walks for X reachability.
// Every rule carries a severity and an optional auto-fix label; the engine only
// reports, it never rewrites the design.

enum class Severity : std::uint8_t { Error, Warning };

std::string_view severity_name(Severity severity);

// One row of the architecture 8.3 table. `auto_fix` names the remedy the rule
// table attaches to the rule ("None" when there is none); it is metadata that
// the report prints beside a finding.
struct RuleInfo {
    std::string_view id;
    std::string_view check;
    Severity severity;
    std::string_view auto_fix;
};

// The 20 rules in ID order. The table is the single definition of id, check
// text, severity and auto-fix; the waiver reader validates rule ids against it.
const std::vector<RuleInfo>& rule_table();
const RuleInfo* find_rule(std::string_view id);

struct Finding {
    std::string rule;
    Severity severity = Severity::Error;
    // Net name of the object the finding is about (a scan pin or chain name for
    // the chain rules). Waivers match on this string.
    std::string subject;
    std::string message;
    std::string auto_fix;
    // "file:line" of the subject's source location when the database carries
    // one, empty otherwise.
    std::string source;

    // Filled in when a waiver matches the finding.
    bool waived = false;
    std::string waiver_owner;
    std::string waiver_reason;
    std::string waiver_expiry;
};

// One waiver entry. `subject` is the finding's subject, or empty / "*" to waive
// every finding of the rule. owner, reason and expiry are all required; an
// expiry before the load date fails the load, so an expired waiver can never
// reach a report.
struct Waiver {
    std::string rule;
    std::string subject;
    std::string owner;
    std::string reason;
    std::string expiry;  // YYYY-MM-DD

    friend bool operator==(const Waiver&, const Waiver&) = default;
};

struct WaiverLoadResult {
    bool ok = false;
    std::vector<Waiver> waivers;
    // One message per reason the file was refused. Any error leaves `waivers`
    // empty and `ok` false, so a partial waiver set is never applied.
    std::vector<std::string> errors;
};

// Parses a waiver document:
//
//   {
//     "waivers": [
//       {"rule": "DFT001", "subject": "n_x", "owner": "dft lead",
//        "reason": "...", "expiry": "2027-03-31"}
//     ]
//   }
//
// `today` is YYYY-MM-DD and is a parameter rather than a clock read so expiry
// is testable; utc_today() supplies it for a real run.
WaiverLoadResult load_waivers(std::string_view text, std::string_view today);
WaiverLoadResult load_waivers_file(const std::string& path, std::string_view today);

// The current UTC date as YYYY-MM-DD.
std::string utc_today();

struct Options {
    // DFT002: largest allowed (max - min) / max chain length, 5% by default
    // (architecture 8.2).
    double max_chain_skew = 0.05;
    // DFT020: shortest chain that can be observed by shifting, 2 by default.
    std::uint32_t min_chain_length = 2;
};

struct Report {
    // Unwaived findings, ordered by rule id, then subject, then message.
    std::vector<Finding> findings;
    // Findings a waiver accepted, with the waiver's owner, reason and expiry.
    std::vector<Finding> waived;
    std::size_t errors = 0;    // unwaived Error findings
    std::size_t warnings = 0;  // unwaived Warning findings
    Options options;
    // True when no unwaived Error finding exists (G1.2: clean or waived).
    bool clean = true;
};

// Runs the full rule set. `map` is nullptr when no chain map was supplied: the
// derived map of WP-104 is used, and chain-shape rules that need a real
// stitching result (DFT002, DFT013, DFT015, DFT016, DFT020) stay quiet on a derived
// map while
// the cell and crossing rules still evaluate. `design` is nullptr when only the
// flat graph is available; DFT009 and DFT015's port check need the hierarchical
// module and are skipped then.
Report run_drc(const db::FlatNetlist& flat, const db::StringTable& strings,
               const db::Constraints& constraints, const scan::ChainMap* map,
               const db::Design* design, const std::vector<Waiver>& waivers,
               const Options& options);

// JSON report for tooling: schema field, clean flag, summary counts, options,
// then findings and waived entries. Deterministic: same report, same bytes.
std::string report_json(const Report& report);

// Human-readable table: one line per finding, then the summary line.
std::string report_table(const Report& report);

}  // namespace gmax::drc
