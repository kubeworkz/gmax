#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/atpg/podem.h"
#include "core/atpg/sat.h"
#include "core/db/constraints.h"
#include "core/db/status.h"
#include "core/pattern/pattern.h"
#include "core/sim/fault.h"

namespace gmax::report {

// One collapsed fault and the PODEM outcome that produced the report. The
// net name is read from the design's string table by the CLI so the report can
// be audited without loading the database again.
struct FaultOutcome {
    sim::Fault fault;
    std::string net_name;
    atpg::PodemStatus status = atpg::PodemStatus::Aborted;
    std::size_t decisions = 0;
    std::size_t backtracks = 0;
    // "podem" for a structural result, "sat" when a PODEM budget abort was
    // resolved by the complete SAT miter.
    std::string method = "podem";
    // ADR-013 section 2: the capture mask forced the observations this fault needed
    // to X, and restoring them detects it, so it is counted as masked rather than
    // untestable. `status` keeps the outcome the masked observations produced.
    bool masked = false;
};

struct CoverageSummary {
    // Collapsed-fault counts, one per status. These are the counts the ATPG
    // search reports directly.
    std::size_t collapsed = 0;
    std::size_t detected = 0;
    // `untestable` already counts the `masked` faults below, so the coverage
    // denominators do not move when a procedure masks a domain.
    std::size_t untestable = 0;
    std::size_t masked = 0;
    std::size_t aborted = 0;

    // Raw-fault counts, obtained by mapping every raw fault to the outcome of
    // its collapsed representative.
    std::size_t raw = 0;
    std::size_t raw_detected = 0;
    std::size_t raw_untestable = 0;
    std::size_t raw_masked = 0;
    std::size_t raw_aborted = 0;

    std::size_t decisions = 0;
    std::size_t backtracks = 0;
};

// ADR-013 section 6: one group of one capture cycle, as the manifest lists it.
struct CaptureGroupReport {
    std::vector<std::string> clocks;  // bytewise sorted, as the payload writes them
    double edge = 0.0;
};

struct CaptureCycleReport {
    std::vector<CaptureGroupReport> groups;  // in edge order, as section 1 orders them
};

// ADR-013 section 6's `capture` object. `absent` is the run's word for no capture
// claim: no constraints section, or no capture clock, so no procedure ran. Otherwise
// a procedure ran and the remaining fields describe it. A refused run writes no
// report at all, so a refusal never appears here.
struct CaptureReport {
    bool absent = true;
    // The capture kind's name: `simultaneous`, `grouped` or `sequential`. Empty when
    // absent, because a procedure with no cycle claims no capture and carries no kind.
    std::string procedure;
    bool derived = false;
    std::uint32_t hash = 0;
    // The canonical procedure body. The coverage report carries the object without
    // it; the manifest writes it, one entry per cycle.
    std::vector<CaptureCycleReport> cycles;
};

// ADR-013 section 5's DFT019 finding: both endpoints of a false path are clocks the
// run captures apart, so the path removes the capture edge between them. It is a
// warning, so the run still grades; `line` is the SDC line the path was written on,
// and both reports list the findings so a run can be audited without the file.
struct FalsePathWarningReport {
    std::string from;
    std::string to;
    std::uint32_t line = 0;
};

struct CoverageReport {
    std::string design;
    std::uint32_t netlist_hash = 0;
    std::uint32_t fault_list_hash = 0;
    // ADR-012: constraints are reported as their own identity and status, never
    // folded into the netlist or fault-list hashes. The enforced set is a list of
    // construct names; it stays empty until the engines apply resolved values, so
    // a report cannot claim enforcement that did not happen.
    db::ConstraintsStatus constraints_status = db::ConstraintsStatus::Absent;
    std::uint32_t constraints_hash = 0;
    std::vector<std::string> enforced;
    std::vector<FalsePathWarningReport> false_paths;
    CaptureReport capture;
    atpg::PodemBudget budget;
    CoverageSummary summary;
    std::vector<FaultOutcome> faults;
};

// The construct names the run applied, in a fixed order so two runs over one input
// report byte-identical coverage. `case_analysis` is what PODEM and the SAT miter
// consume; a `capture` object that is not absent means a procedure ran and applied
// the clock-group model (ADR-013 sections 1 and 6). `false_paths` appears when that
// procedure also examined a retained false-path set, which is the DFT003 excuse and
// the DFT019 finding: the paths are read, never applied to the fault grading, so the
// name says the run looked at them.
std::vector<std::string> enforced_constructs(bool case_analysis, const CaptureReport& capture,
                                             bool false_paths);

// Stable, compact JSON. It is deliberately built by hand here rather than by a
// general JSON writer: the shape is tiny, and keeping field order fixed makes
// repeated runs byte-identical.
std::string coverage_json(const CoverageReport& report);

// ADR-010's pattern IR as a masked run recorded it: one compare frame per
// detected fault, carrying the cycle and group it compares in, the input drive,
// and every observation with its expected value and the cycle that masked it
// (ADR-013 section 2). Built by hand like the coverage report, so a repeated run
// writes the same bytes.
std::string patterns_json(const pattern::PatternSet& set);

struct RunManifest {
    std::string tool_version;
    std::string design;
    std::string design_path;
    std::string faults_path;
    std::string coverage_path;
    std::uint32_t netlist_hash = 0;
    std::uint32_t fault_list_hash = 0;
    std::uint32_t coverage_hash = 0;
    // WP-105 slice 1: the pattern report every run writes, as its path, the CRC32
    // of its bytes, the pattern count and the total frame count.
    std::string patterns_path;
    std::uint32_t patterns_hash = 0;
    std::size_t pattern_count = 0;
    // WP-105 slice 1: pattern count times the run's frame count, a property of
    // the procedure rather than of one pattern, so it is computed and recorded
    // beside the count in the manifest's patterns object.
    std::size_t pattern_frames = 0;
    // WP-106: the STIL 1.1 export written beside a masked run's pattern report,
    // with its CRC32 and pattern count. Empty when the run wrote no STIL.
    std::string stil_path;
    std::uint32_t stil_hash = 0;
    std::size_t stil_count = 0;
    // WP-211/WP-215 plus FSIM: full pattern exports, independent fault
    // simulation report, uncovered-fault list and optional compression report.
    std::string wgl_path;
    std::uint32_t wgl_hash = 0;
    std::string tester_path;
    std::uint32_t tester_hash = 0;
    std::string faultsim_path;
    std::uint32_t faultsim_hash = 0;
    std::string uncovered_path;
    std::uint32_t uncovered_hash = 0;
    std::string compression_path;
    std::uint32_t compression_hash = 0;
    // ADR-012: constraints are an input to the run, with their own hash and the
    // provenance path of the SDC that produced them.
    std::string constraints_path;
    db::ConstraintsStatus constraints_status = db::ConstraintsStatus::Absent;
    std::uint32_t constraints_hash = 0;
    // ADR-013 section 6: the capture profile is a run input of its own, so it is
    // reported with the path the run read and the CRC32 of its bytes. Empty when the
    // run had no profile, which the reader writes as a null input.
    std::string profile_path;
    std::uint32_t profile_hash = 0;
    // WP-104: once the observation set depends on the chain map, the map is an
    // input of the run. `derived` distinguishes the fallback map from a stitched
    // one, so two runs whose hash matches but whose provenance differs cannot be
    // compared as if they observed the same points.
    std::uint32_t chain_map_hash = 0;
    bool chain_map_derived = false;
    // The same object as the coverage report's, plus the procedure body.
    CaptureReport capture;
    // The same DFT019 findings the coverage report carries.
    std::vector<FalsePathWarningReport> false_paths;
    std::uint32_t gates = 0;
    std::uint32_t nets = 0;
    atpg::PodemBudget budget;
    // ADR-011: the worker count actually used. The determinism test compares
    // manifests with this field excluded, so 1-thread and N-thread runs differ
    // only here.
    std::uint32_t threads = 1;
    CoverageSummary summary;
};

std::string manifest_json(const RunManifest& manifest);

struct SatSmokeCase {
    sim::Fault fault;
    std::string net_name;
    std::string expected;  // "sat" or "unsat"
    atpg::SatFaultStatus status = atpg::SatFaultStatus::Unknown;
    std::size_t conflicts = 0;
    std::size_t variables = 0;
    std::size_t clauses = 0;
    bool solver_timed_out = false;
};

struct SatSmokeReport {
    std::string design;
    std::uint32_t netlist_hash = 0;
    std::uint32_t fault_list_hash = 0;
    std::vector<SatSmokeCase> cases;
};

// Stable smoke evidence for G0.2. The independent-solver cross-check is added
// by the process test after it runs the same cases through Yosys SAT.
std::string sat_smoke_json(const SatSmokeReport& report);

// Writes a complete report. The caller owns directory creation so it can turn
// a bad output path into a design/import error before any ATPG work is done.
db::Status write_text(const std::string& path, std::string_view text);

std::string hex32(std::uint32_t value);

}  // namespace gmax::report
