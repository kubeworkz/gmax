#include "shell/commands.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "core/atpg/fault_file.h"
#include "core/atpg/fault_list.h"
#include "core/atpg/memory_cut.h"
#include "core/atpg/podem.h"
#include "core/atpg/sat.h"
#include "core/atpg/transition.h"
#include "core/bist/collar.h"
#include "core/bist/controller.h"
#include "core/bist/integration.h"
#include "core/bist/march.h"
#include "core/bist/netlist_insert.h"
#include "core/bist/repair.h"
#include "core/bist/sram.h"
#include "core/bist/verification.h"
#include "core/compress/compress.h"
#include "core/db/constraints.h"
#include "core/db/crc32.h"
#include "core/db/db.h"
#include "core/db/design.h"
#include "core/db/status.h"
#include "core/dft/capture.h"
#include "core/dft/capture_crossing.h"
#include "core/dft/capture_mask.h"
#include "core/dft/capture_profile.h"
#include "core/dft/capture_refusal.h"
#include "core/dft/drc.h"
#include "core/dft/scan_frame.h"
#include "core/dft/scan_insert.h"
#include "core/dft/scan_map.h"
#include "core/frontend/decompose.h"
#include "core/frontend/diagnostics.h"
#include "core/frontend/sdc.h"
#include "core/frontend/sdc_constraints.h"
#include "core/frontend/yosys.h"
#include "core/pattern/compact.h"
#include "core/pattern/ir.h"
#include "core/pattern/ir_build.h"
#include "core/pattern/pattern.h"
#include "core/pattern/stil.h"
#include "core/pattern/tester.h"
#include "core/pattern/wgl.h"
#include "core/report/report.h"
#include "core/sim/fault.h"
#include "core/sim/fault_report.h"
#include "core/version.h"
#include "shell/bscan_commands.h"
#include "shell/cli.h"

namespace gmax::shell {
namespace {

// The flattened graph does not carry a primary-output flag, so resolve the
// top module's output names through the string table. These are the observation
// points the structural collapse and PODEM search use.
std::vector<db::NetId> primary_outputs(const db::DesignDb& database, std::string& error) {
    const db::Module* top = db::find_module(database.design(), database.design().top);
    if (top == nullptr) {
        error = "top module '" + database.design().top + "' is not defined";
        return {};
    }

    const db::FlatNetlist& flat = database.flat();
    std::vector<db::NetId> outputs;
    outputs.reserve(top->outputs.size());
    for (const std::string& name : top->outputs) {
        db::NetId found = db::kInvalidId;
        for (db::NetId net = 0; net < flat.net_count(); ++net) {
            if (database.strings().at(flat.name_id[net]) == name) {
                found = net;
                break;
            }
        }
        if (found == db::kInvalidId) {
            error = "top output '" + name + "' has no flattened net";
            return {};
        }
        outputs.push_back(found);
    }
    return outputs;
}

// The drive plane's signal map: the top module's inputs, in declaration order.
// Clocks are included; the cycle's group, not the vector, decides their value.
std::vector<db::NetId> primary_inputs(const db::DesignDb& database, std::string& error) {
    const db::Module* top = db::find_module(database.design(), database.design().top);
    if (top == nullptr) {
        error = "top module '" + database.design().top + "' is not defined";
        return {};
    }

    const db::FlatNetlist& flat = database.flat();
    std::vector<db::NetId> inputs;
    inputs.reserve(top->inputs.size());
    for (const std::string& name : top->inputs) {
        db::NetId found = db::kInvalidId;
        for (db::NetId net = 0; net < flat.net_count(); ++net) {
            if (database.strings().at(flat.name_id[net]) == name) {
                found = net;
                break;
            }
        }
        if (found == db::kInvalidId) {
            error = "top input '" + name + "' has no flattened net";
            return {};
        }
        inputs.push_back(found);
    }
    return inputs;
}

void print_diagnostics(const std::vector<frontend::Diagnostic>& diagnostics, std::ostream& err) {
    for (const frontend::Diagnostic& diagnostic : diagnostics) {
        err << "gmax: " << frontend::diagnostic_code_name(diagnostic.code) << ": "
            << diagnostic.message;
        if (!diagnostic.object.empty()) {
            err << " (" << diagnostic.object << ')';
        }
        if (!diagnostic.source.empty()) {
            err << " (" << diagnostic.source.file << ':' << diagnostic.source.line;
            if (diagnostic.source.column != 0) {
                err << '.' << diagnostic.source.column;
            }
            err << ')';
        }
        err << '\n';
    }
    if (diagnostics.empty()) {
        err << "gmax: the Yosys frontend failed without a diagnostic\n";
    }
}

std::string net_name(const db::DesignDb& database, const db::NetId net) {
    const db::FlatNetlist& flat = database.flat();
    if (net >= flat.net_count() || flat.name_id[net] >= database.strings().size()) {
        return {};
    }
    return std::string(database.strings().at(flat.name_id[net]));
}

std::string json_quote(const std::string_view text) {
    std::string out;
    out.push_back('"');
    for (const char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
        }
        if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else {
            out.push_back(raw);
        }
    }
    out.push_back('"');
    return out;
}

bool parse_u64(const std::string& text, std::uint64_t& value) {
    if (text.empty()) {
        return false;
    }
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}

// ADR-011: a work unit is a fixed 64-fault chunk in fault-list order, matching
// the word engine's lane chunking, and workers merge by fault ID rather than by
// completion order.
constexpr std::size_t kFaultChunk = 64;
constexpr std::size_t kMaxThreads = 256;

bool parse_threads(const Invocation& invocation, std::size_t& threads, std::string& error) {
    for (const OptionValue& option : invocation.options) {
        if (option.name != "threads") {
            continue;
        }
        std::uint64_t value = 0;
        if (!parse_u64(option.value, value) || value == 0 || value > kMaxThreads) {
            error = "invalid --threads '" + option.value + "', expected 1.." +
                    std::to_string(kMaxThreads);
            return false;
        }
        threads = static_cast<std::size_t>(value);
    }
    return true;
}

// The option named `name`, or nullptr when the command line did not carry it. The
// parser rejects a repeated option, so at most one match exists.
const OptionValue* find_option(const Invocation& invocation, const std::string_view name) {
    for (const OptionValue& option : invocation.options) {
        if (option.name == name) {
            return &option;
        }
    }
    return nullptr;
}

// ADR-013 section 4: a profile the reader rejects is an unreadable procedure, which is
// a run-level failure without a refusal code -- none of the six conditions judged a
// procedure that never existed. The object path inside the document names the place to
// fix, and the message already names the file, so no zero line number is printed.
void print_document_diagnostics(const std::vector<frontend::Diagnostic>& diagnostics,
                                std::ostream& err) {
    for (const frontend::Diagnostic& diagnostic : diagnostics) {
        err << "gmax: " << frontend::diagnostic_code_name(diagnostic.code) << ": "
            << diagnostic.message;
        if (!diagnostic.object.empty()) {
            err << " (" << diagnostic.object << ')';
        }
        err << '\n';
    }
}

bool parse_budget(const std::vector<std::string>& positionals, atpg::PodemBudget& budget,
                  std::string& error) {
    if (positionals.size() > 2) {
        std::uint64_t value = 0;
        if (!parse_u64(positionals[2], value)) {
            error = "invalid max-backtracks '" + positionals[2] + "'";
            return false;
        }
        if (value > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error = "max-backtracks is too large";
            return false;
        }
        budget.max_backtracks = static_cast<std::size_t>(value);
    }
    if (positionals.size() > 3) {
        std::uint64_t value = 0;
        if (!parse_u64(positionals[3], value)) {
            error = "invalid max-time-ms '" + positionals[3] + "'";
            return false;
        }
        budget.max_time_ms = value;
    }
    return true;
}

bool parse_fault_spec(const std::string& text, sim::Fault& fault, std::string& error) {
    const std::size_t colon = text.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 == text.size()) {
        error = "invalid fault '" + text + "', expected <net>:<sa0|sa1>";
        return false;
    }
    std::uint64_t net = 0;
    if (!parse_u64(text.substr(0, colon), net) ||
        net > static_cast<std::uint64_t>(db::kInvalidId)) {
        error = "invalid fault net in '" + text + "'";
        return false;
    }
    const std::string stuck = text.substr(colon + 1);
    if (stuck == "0" || stuck == "sa0") {
        fault = {static_cast<db::NetId>(net), sim::StuckValue::Zero};
        return true;
    }
    if (stuck == "1" || stuck == "sa1") {
        fault = {static_cast<db::NetId>(net), sim::StuckValue::One};
        return true;
    }
    error = "invalid fault value in '" + text + "', expected sa0 or sa1";
    return false;
}

ExitCode read_verilog_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::vector<std::string>& positionals = invocation.positionals;
    const std::string& netlist_path = positionals[0];
    const std::string& design_path = positionals[1];
    const std::string& top = positionals[2];

    frontend::YosysOptions options;
    options.netlist = netlist_path;
    options.top = top;
    const frontend::YosysResult result = frontend::elaborate_with_yosys(options);
    if (!result.ok) {
        print_diagnostics(result.diagnostics, err);
        return ExitCode::Design;
    }

    db::DesignDb database;
    database.design() = result.design;
    const db::Status flattened = database.flatten();
    if (!flattened.ok()) {
        err << "gmax: cannot flatten the Yosys design: " << flattened.message() << '\n';
        return ExitCode::Design;
    }

    const db::Status saved = database.save(design_path);
    if (!saved.ok()) {
        err << "gmax: cannot write design '" << design_path << "': " << saved.message() << '\n';
        return ExitCode::Design;
    }

    out << "wrote '" << design_path << "'\n";
    out << "top: " << database.design().top << '\n';
    out << "gates: " << database.flat().gate_count() << '\n';
    out << "nets: " << database.flat().net_count() << '\n';
    out << "netlist hash: " << report::hex32(atpg::netlist_hash(database)) << '\n';
    return ExitCode::Success;
}

ExitCode write_faults_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::vector<std::string>& positionals = invocation.positionals;
    const std::string& design_path = positionals[0];
    const std::string& output_path = positionals[1];

    db::DesignDb database;
    const db::Status loaded = db::DesignDb::load(design_path, database);
    if (!loaded.ok()) {
        err << "gmax: cannot load design '" << design_path << "': " << loaded.message() << "\n";
        return ExitCode::Design;
    }

    std::string primary_output_error;
    std::vector<db::NetId> observables = primary_outputs(database, primary_output_error);
    if (!primary_output_error.empty()) {
        err << "gmax: " << primary_output_error << "\n";
        return ExitCode::Design;
    }
    const atpg::MemoryCut memory_cut = atpg::find_memory_cut(database.flat(), database.memories());
    for (const db::NetId net : memory_cut.pin_observables) {
        observables.push_back(net);
    }

    const db::FlatNetlist& flat = database.flat();
    const std::vector<sim::Fault> raw = atpg::stuck_at_faults(flat);
    const atpg::CollapsedFaultList collapsed = atpg::collapse_stuck_at_faults(flat, observables);
    const db::Status written = atpg::write_faults(output_path, database, raw, collapsed);
    if (!written.ok()) {
        err << "gmax: cannot write faults '" << output_path << "': " << written.message() << "\n";
        return ExitCode::Design;
    }

    out << "wrote '" << output_path << "'\n";
    out << "raw faults: " << raw.size() << "\n";
    out << "collapsed faults: " << collapsed.collapsed_count() << "\n";
    if (memory_cut.memory_gates != 0) {
        out << "memory gates: " << memory_cut.memory_gates << "\n";
        out << "memory array excluded: " << memory_cut.memory_array_bits
            << " bits (MEMORY_ARRAY)\n";
    }
    return ExitCode::Success;
}

// Resolves a constraint object name to the one net that carries it. False means
// no such net or more than one, which the attachment step reports as an
// unresolved or ambiguous reference (ADR-012 section 3).
bool resolve_net(const db::DesignDb& database, const std::string_view name, db::NetId& out) {
    const db::FlatNetlist& flat = database.flat();
    const db::StringTable& strings = database.strings();
    bool found = false;
    for (db::NetId net = 0; net < flat.net_count(); ++net) {
        if (strings.at(flat.name_id[net]) != name) {
            continue;
        }
        if (found) {
            return false;
        }
        out = net;
        found = true;
    }
    return found;
}

// Resolves the attached case values to nets (ADR-012 section 4). Returns an empty
// string on success, otherwise a message naming the target that cannot be
// enforced: a set that cannot be applied must not be graded as if it had been.
std::string resolve_case_assignments(const db::DesignDb& database,
                                     std::vector<db::CaseAssignment>& out) {
    for (const db::ConstraintCaseAnalysis& item : database.constraints().case_analysis) {
        db::NetId net = db::kInvalidId;
        if (!resolve_net(database, item.object, net)) {
            return "case-analysis object '" + item.object + "' does not resolve to a net";
        }
        if (database.flat().driver[net] != db::kPrimaryInput) {
            return "case-analysis object '" + item.object + "' is not a primary input";
        }
        out.push_back({net, item.value});
    }
    return {};
}

// ADR-010/ADR-013: what a run records for one pattern. The lists are the
// design's signal map in declaration order and stay read-only, so the grading
// workers share them. Every run builds this context, so patterns.json records
// every detected PODEM vector with or without a mask.
struct PatternContext {
    std::vector<db::NetId> inputs;
    std::vector<std::string> input_names;
    std::vector<db::NetId> observations;
    std::vector<std::string> observation_names;
    // The seedable PPIs of the graded capture frame, in chain order, and their
    // names: PODEM's values for these nets go into the pattern record.
    std::vector<db::NetId> ppi_nets;
    std::vector<std::string> ppi_names;
    // The cycle that masked each observation, or pattern::kNoMaskCycle.
    std::vector<std::uint32_t> mask_cycles;
    std::uint32_t cycle = 0;
    std::uint32_t group = 0;
    std::string capture_hash;
    std::vector<std::string> masked_domains;
};

// The fault-free value of a five-value: D reads as 1, DBar as 0, X as unknown.
sim::Logic4 good_value(const atpg::Logic5 value) {
    switch (atpg::logic5_good(value)) {
    case 0:
        return sim::Logic4::Zero;
    case 1:
        return sim::Logic4::One;
    default:
        return sim::Logic4::X;
    }
}

pattern::Pattern record_pattern(const PatternContext& context, const std::uint32_t id,
                                const sim::Fault& fault, std::string fault_name,
                                const std::span<const atpg::Logic5> values) {
    pattern::Pattern out;
    out.id = id;
    out.fault = fault;
    out.fault_name = std::move(fault_name);
    out.covers.push_back(id);
    out.cycle = context.cycle;
    out.group = context.group;
    out.drive.reserve(context.inputs.size());
    for (std::size_t index = 0; index < context.inputs.size(); ++index) {
        const db::NetId net = context.inputs[index];
        const atpg::Logic5 value = net < values.size() ? values[net] : atpg::Logic5::X;
        out.drive.push_back({context.input_names[index], good_value(value)});
    }
    out.ppi.reserve(context.ppi_nets.size());
    for (std::size_t index = 0; index < context.ppi_nets.size(); ++index) {
        const db::NetId net = context.ppi_nets[index];
        const atpg::Logic5 value = net < values.size() ? values[net] : atpg::Logic5::X;
        out.ppi.push_back({context.ppi_names[index], good_value(value)});
    }
    out.observations.reserve(context.observations.size());
    for (std::size_t index = 0; index < context.observations.size(); ++index) {
        const db::NetId net = context.observations[index];
        const atpg::Logic5 value = net < values.size() ? values[net] : atpg::Logic5::X;
        out.observations.push_back(
            {context.observation_names[index], good_value(value), context.mask_cycles[index]});
    }
    return out;
}

struct FaultGrade {
    atpg::PodemStatus status = atpg::PodemStatus::Aborted;
    std::size_t decisions = 0;
    std::size_t backtracks = 0;
    bool sat_fallback = false;
    // The pattern this fault's PODEM vector produced, when the run records patterns
    // and PODEM, not the SAT closer, detected it. A SAT detection has no model.
    std::optional<pattern::Pattern> pattern;
};

// Grades one fault: PODEM first, then the SAT closer only for a budget abort.
// The function touches no shared state, so workers call it concurrently and
// write into disjoint fault-indexed slots.
FaultGrade grade_fault(const db::FlatNetlist& netlist, const sim::Fault& fault,
                       const std::span<const db::NetId> observables,
                       const atpg::PodemBudget& budget,
                       const std::span<const db::CaseAssignment> constraints,
                       const std::span<const db::NetId> ppi_nets,
                       const PatternContext* pattern_context, const std::uint32_t fault_id,
                       std::string fault_name) {
    const auto fault_start = std::chrono::steady_clock::now();
    const atpg::PodemResult result =
        atpg::run_podem(netlist, fault, observables, budget, constraints, ppi_nets);
    FaultGrade grade;
    grade.status = result.status;
    grade.decisions = result.decisions;
    grade.backtracks = result.backtracks;
    // PODEM is the structural engine; a budget abort is not evidence of
    // redundancy. Hand only those faults to the complete SAT miter so a test can
    // be recovered or an UNSAT proof can classify the fault as untestable. SAT
    // gets only the wall-clock time left in this fault's budget; a
    // zero-backtrack run is an explicit caller request for an incomplete
    // result, so it stays aborted and keeps exit code 4.
    if (grade.status == atpg::PodemStatus::Aborted && budget.max_backtracks > 0) {
        bool sat_time_available = true;
        std::uint64_t remaining_time_ms = 0;
        if (budget.max_time_ms != 0) {
            const double elapsed = std::chrono::duration<double, std::milli>(
                                       std::chrono::steady_clock::now() - fault_start)
                                       .count();
            sat_time_available = elapsed < static_cast<double>(budget.max_time_ms);
            if (sat_time_available) {
                // Floor the remainder: SAT may use less than the caller's budget
                // but must not receive a fresh millisecond after a time-budget
                // abort. Zero here means stop, not "unlimited".
                remaining_time_ms =
                    static_cast<std::uint64_t>(static_cast<double>(budget.max_time_ms) - elapsed);
                sat_time_available = remaining_time_ms != 0;
            }
        }
        if (sat_time_available) {
            const atpg::SatFaultResult proof =
                atpg::check_fault(netlist, fault, observables, 1000000, remaining_time_ms, nullptr,
                                  constraints, ppi_nets);
            if (proof.status == atpg::SatFaultStatus::Detected) {
                grade.status = atpg::PodemStatus::Detected;
                grade.sat_fallback = true;
            } else if (proof.status == atpg::SatFaultStatus::Untestable) {
                grade.status = atpg::PodemStatus::Untestable;
                grade.sat_fallback = true;
            }
        }
    }
    // Only PODEM returns a vector; a SAT detection resolved an abort and carries no
    // model, so it records no pattern.
    if (grade.status == atpg::PodemStatus::Detected && pattern_context != nullptr &&
        !result.values.empty()) {
        grade.pattern =
            record_pattern(*pattern_context, fault_id, fault, std::move(fault_name), result.values);
    }
    return grade;
}

ExitCode run_atpg_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::vector<std::string>& positionals = invocation.positionals;
    const std::string& design_path = positionals[0];
    const std::string& faults_path = positionals[1];

    atpg::PodemBudget budget;
    std::string budget_error;
    if (!parse_budget(positionals, budget, budget_error)) {
        err << "gmax: " << budget_error << "\n";
        return ExitCode::Usage;
    }

    std::size_t threads = 1;
    std::string threads_error;
    if (!parse_threads(invocation, threads, threads_error)) {
        err << "gmax: " << threads_error << "\n";
        return ExitCode::Usage;
    }

    const bool write_reports = positionals.size() > 4;
    const std::string report_directory = write_reports ? positionals[4] : std::string();
    if (write_reports && report_directory.empty()) {
        err << "gmax: report-dir must not be empty\n";
        return ExitCode::Usage;
    }
    // ADR-013 section 4: a refusal writes nothing, so the report directory is not created
    // during argument handling, where a later refusal would leave it behind. Only a path
    // that can never hold the reports is rejected here, and that check creates nothing.
    if (write_reports) {
        // ADR-013 s4: validate up front but create only when reports are
        // written, so a refusing run leaves nothing behind.
        std::error_code probe_error;
        const bool exists = std::filesystem::exists(report_directory, probe_error);
        if (probe_error) {
            err << "gmax: cannot use report directory '" << report_directory
                << "': " << probe_error.message() << '\n';
            return ExitCode::Design;
        }
        if (exists && !std::filesystem::is_directory(report_directory, probe_error)) {
            err << "gmax: cannot use report directory '" << report_directory
                << "': " << (probe_error ? probe_error.message() : "not a directory") << '\n';
            return ExitCode::Design;
        }
    }

    db::DesignDb database;
    const db::Status loaded = db::DesignDb::load(design_path, database);
    if (!loaded.ok()) {
        err << "gmax: cannot load design '" << design_path << "': " << loaded.message() << "\n";
        return ExitCode::Design;
    }

    // ADR-012 section 3: an incomplete set is never graded. The stored warnings
    // are printed and the run stops as a design error before faults are read or
    // any report is written. There is no implicit "ignore SDC" mode.
    const db::ConstraintsStatus constraints_status = db::constraints_status(database.constraints());
    std::uint32_t constraints_hash_value = 0;
    if (constraints_status != db::ConstraintsStatus::Absent) {
        constraints_hash_value = db::constraints_hash(database.constraints());
    }
    if (constraints_status == db::ConstraintsStatus::Incomplete) {
        err << "gmax: design constraints are incomplete; refusing to grade\n";
        for (const std::string& name : database.constraints().unsupported) {
            err << "gmax:   unsupported construct: " << name << '\n';
        }
        return ExitCode::Design;
    }

    // The values are resolved once, before any grading work starts, so a target
    // that cannot be enforced stops the run instead of being skipped silently.
    std::vector<db::CaseAssignment> case_assignments;
    if (constraints_status == db::ConstraintsStatus::Complete) {
        const std::string resolve_error = resolve_case_assignments(database, case_assignments);
        if (!resolve_error.empty()) {
            err << "gmax: " << resolve_error << '\n';
            return ExitCode::Design;
        }
    }

    std::string primary_output_error;
    std::vector<db::NetId> observables = primary_outputs(database, primary_output_error);
    if (!primary_output_error.empty()) {
        err << "gmax: " << primary_output_error << "\n";
        return ExitCode::Design;
    }
    // WP-511: an attached SRAM is a virtual scan boundary for ATPG, not an
    // opaque X source. Its read-data net is a controllable PPI and its non-clock
    // input pins are observable PPOs.
    const atpg::MemoryCut memory_cut = atpg::find_memory_cut(database.flat(), database.memories());
    for (const db::NetId net : memory_cut.pin_observables) {
        observables.push_back(net);
    }

    // ADR-013 section 4: a procedure the run cannot apply refuses it here,
    // after the constraint checks and before the fault list is read, so a refused
    // run prints no fault count and writes no report. ExitCode::Design is the same
    // status a load failure and an incomplete set use; refusals add no new code.
    // ADR-013 section 3: a declared clock that clocks no state-holding gate is
    // dropped from the procedure before it is applied, so the procedure the run
    // grades is the one without it. A drop that leaves another clock is a warning;
    // a drop that empties the list is section 4's condition 5.
    // ADR-013 section 1: the profile declares the procedure and the SDC decides which
    // clocks exist, their groups and their waveforms, so the document is read against
    // the constraints the run already loaded. Without one the engine derives the
    // procedure, and a profile that carries no capture object derives it too.
    const OptionValue* profile_option = find_option(invocation, "profile");
    if (profile_option != nullptr && profile_option->value.empty()) {
        err << "gmax: profile path must not be empty\n";
        return ExitCode::Usage;
    }
    gmax::dft::CaptureProfileResult profile;
    if (profile_option != nullptr) {
        profile =
            gmax::dft::read_capture_profile_file(profile_option->value, database.constraints());
        if (!profile.ok) {
            // Section 4: the findings print, the run exits 2 and writes nothing. The
            // check runs before the fault list is read, like every other refusal.
            print_document_diagnostics(profile.diagnostics, err);
            return ExitCode::Design;
        }
    }
    const gmax::dft::CaptureProcedure declared_procedure =
        profile.declared ? profile.procedure
                         : gmax::dft::resolve_capture_procedure(database.constraints());

    const std::vector<db::ClockGateCount> clock_gates =
        db::clock_gate_counts(database.constraints(), database.flat(), database.strings());
    std::vector<std::string> dropped_clocks;
    const gmax::dft::CaptureProcedure capture_procedure = gmax::dft::exclude_idle_clocks(
        declared_procedure, database.constraints(), clock_gates, dropped_clocks);
    // ADR-013 section 5: DFT003 is a question about the design, so it is a second
    // pass over the same procedure. Both passes are merged before the block is
    // written, so one run reports every reason instead of one reason per run.
    // WP-104 slice 4: the map is a run input and condition 2's set test reads it, so
    // it is read and validated here, before the refusal block. A `--scan-map`
    // document the design cannot satisfy stops the run like the profile it
    // describes; without one the map is still the derived fallback.
    const OptionValue* scan_map_option = find_option(invocation, "scan-map");
    if (scan_map_option != nullptr && scan_map_option->value.empty()) {
        err << "gmax: scan-map path must not be empty\n";
        return ExitCode::Usage;
    }
    bool has_declared_map = false;
    scan::ChainMap chain_map;
    if (scan_map_option != nullptr) {
        const scan::ChainMapReadResult map_result =
            scan::read_chain_map_file(scan_map_option->value, database.flat(), database.strings());
        if (!map_result.ok) {
            // Section 4's refusal contract applies to the map too: the findings print,
            // the run exits 2 and writes nothing.
            print_document_diagnostics(map_result.diagnostics, err);
            return ExitCode::Design;
        }
        chain_map = map_result.map;
        has_declared_map = true;
    } else {
        chain_map = scan::derive_chain_map(database.flat());
    }
    scan::ScanView scan_view;
    const db::Status view_status = scan::build_scan_view(chain_map, database.flat(), scan_view);
    if (!view_status.ok()) {
        err << "gmax: cannot build the scan view: " << view_status.message() << '\n';
        return ExitCode::Design;
    }
    // A procedure names clocks; a cell carries only its clock net. Resolving the two
    // here, once, keeps the frame builder name-free, and the set test needs the same
    // resolution: a view stores a clock net, a procedure a clock name.
    std::vector<scan::FrameClock> frame_clocks;
    for (const scan::ScanCellView& cell : scan_view.cells) {
        const std::string name = net_name(database, cell.clock_net);
        bool pulses = false;
        for (const gmax::dft::CaptureCycle& cycle : capture_procedure.cycles) {
            for (const gmax::dft::CaptureGroup& group : cycle.groups) {
                for (const std::string& clock : group.timing.clocks) {
                    pulses = pulses || clock == name;
                }
            }
        }
        bool known = false;
        for (const scan::FrameClock& clock : frame_clocks) {
            known = known || clock.net == cell.clock_net;
        }
        if (pulses && !known) {
            frame_clocks.push_back(scan::FrameClock{name, cell.clock_net});
        }
    }

    // The declared map decides condition 2 by membership; otherwise the netlist's own
    // scan-cell counts do, so a derived-map run prints the number it always printed.
    std::vector<gmax::dft::CaptureRefusal> capture_refusals =
        has_declared_map
            ? gmax::dft::find_capture_refusals(capture_procedure, database.constraints(),
                                               clock_gates, scan_view, frame_clocks)
            : gmax::dft::find_capture_refusals(capture_procedure, database.constraints(),
                                               clock_gates);
    const std::vector<gmax::dft::CaptureRefusal> crossing_refusals =
        gmax::dft::find_crossing_refusals(capture_procedure, database.constraints(),
                                          database.flat(), database.strings());
    capture_refusals.insert(capture_refusals.end(), crossing_refusals.begin(),
                            crossing_refusals.end());
    gmax::dft::sort_capture_refusals(capture_refusals);
    if (!capture_refusals.empty()) {
        gmax::dft::write_capture_refusals(err, capture_refusals);
        return ExitCode::Design;
    }
    for (const std::string& clock : dropped_clocks) {
        err << "gmax: warning: clock '" << clock
            << "' clocks no state-holding gate and was left out of the capture procedure\n";
    }

    // WP-104 section 3: the frames, and the observation set they produce, come from the
    // map validated above, so a pre-stitch design grades with its scan cells as
    // pseudo-primary inputs and their D inputs as observables.
    const std::vector<scan::ScanFrame> frames =
        scan::build_frames(capture_procedure, scan_view, frame_clocks);
    const scan::FrameObservables frame_observations = scan::frame_observables(frames, observables);

    // A masked capture entry is X: it stays in the frame model's list so the
    // pattern record can name it with its cycle, but it is not a detection point,
    // and the domain's PPIs are not seeded either, so nothing behind that state is
    // graded as if it were readable. Collapse and grading both read
    // `graded_observables`, so they cannot disagree about it.
    std::vector<db::NetId> capture_observables;
    std::vector<std::uint32_t> observation_mask_cycles;
    for (const scan::FrameObservation& observation : frame_observations.capture) {
        capture_observables.push_back(observation.net);
        observation_mask_cycles.push_back(observation.mask_cycle);
    }
    // The mask's reachability rule keeps its place on top of the frame list: an
    // observation the masked state reaches is X in the capturing frame, exactly as
    // it always was, and the frame model adds the PPI side of the same decision.
    // The last capture frame is the one the run grades, so its PPIs are the ones the
    // load frame or the previous cycle seeds. `ppi_nets` excludes the unknown ones,
    // `all_ppi_nets` is the mask-lifted list the masked re-grade uses.
    std::vector<db::NetId> ppi_nets;
    std::vector<db::NetId> all_ppi_nets;
    const scan::ScanFrame* graded_capture_frame = nullptr;
    for (const scan::ScanFrame& frame : frames) {
        if (frame.phase != scan::FramePhase::Capture) {
            continue;
        }
        graded_capture_frame = &frame;
        ppi_nets.clear();
        all_ppi_nets.clear();
        for (const scan::FramePpi& ppi : frame.ppis) {
            all_ppi_nets.push_back(ppi.q_net);
            if (ppi.seed != scan::PpiSeed::Unknown) {
                ppi_nets.push_back(ppi.q_net);
            }
        }
    }
    for (const db::NetId net : memory_cut.read_data) {
        ppi_nets.push_back(net);
        all_ppi_nets.push_back(net);
    }
    // ADR-013 section 2: the domains a non-final cycle declares masked, in the order
    // the patterns report them. A masked domain is what the mask does now: it is X in
    // the next frame's PPIs and in the unload compare, and it no longer forces every
    // observation its state reaches.
    std::vector<std::string> masked_domains;
    for (std::size_t c = 0; c + 1 < capture_procedure.cycles.size(); ++c) {
        const gmax::dft::CaptureCycle& cycle = capture_procedure.cycles[c];
        for (const gmax::dft::CaptureGroup& group : cycle.groups) {
            for (const std::string& clock : group.timing.clocks) {
                if (gmax::dft::capture_intermediate_state(cycle, clock) ==
                    gmax::dft::CaptureIntermediateState::Masked) {
                    masked_domains.push_back(clock);
                }
            }
        }
    }
    std::sort(masked_domains.begin(), masked_domains.end());
    masked_domains.erase(std::unique(masked_domains.begin(), masked_domains.end()),
                         masked_domains.end());
    const gmax::dft::CaptureMask capture_mask =
        gmax::dft::apply_capture_mask(capture_procedure, database.constraints(), database.flat(),
                                      database.strings(), capture_observables);
    const std::vector<db::NetId>& graded_observables = capture_mask.observables;
    // The pattern records the cycle a value became X in, so the reachability mask's
    // cycles join the ones the frame model records on a masked PPO.
    for (const gmax::dft::CaptureMaskedObservation& masked : capture_mask.masked) {
        for (std::size_t index = 0; index < capture_observables.size(); ++index) {
            if (capture_observables[index] == masked.net) {
                observation_mask_cycles[index] = masked.cycle;
            }
        }
    }
    const bool mask_applied = graded_observables.size() != capture_observables.size() ||
                              ppi_nets.size() != all_ppi_nets.size();

    // WP-105 slice 1: every run records one pattern per detected fault, masked or
    // not, so the record is the run's pattern set rather than a mask side output.
    // A combinational grade compares in the procedure's last cycle, and the drive
    // pair comes from the design's own signal map.
    PatternContext pattern_context;
    {
        PatternContext& context = pattern_context;
        std::string primary_input_error;
        context.inputs = primary_inputs(database, primary_input_error);
        if (!primary_input_error.empty()) {
            err << "gmax: " << primary_input_error << "\n";
            return ExitCode::Design;
        }
        context.cycle = capture_procedure.cycles.empty()
                            ? 0
                            : static_cast<std::uint32_t>(capture_procedure.cycles.size() - 1);
        context.group = 0;
        context.capture_hash = report::hex32(gmax::dft::capture_hash(capture_procedure));
        context.masked_domains = masked_domains;
        context.input_names.reserve(context.inputs.size());
        for (const db::NetId net : context.inputs) {
            context.input_names.push_back(net_name(database, net));
        }
        // `ppi_nets` holds the graded capture frame's seedable PPIs after the loop
        // above; their values are recorded beside the drive so the load frame is
        // not X and replay can seed the state.
        context.ppi_nets = ppi_nets;
        context.ppi_names.reserve(context.ppi_nets.size());
        for (const db::NetId net : context.ppi_nets) {
            context.ppi_names.push_back(net_name(database, net));
        }
        context.observations = capture_observables;
        context.observation_names.reserve(context.observations.size());
        context.mask_cycles = observation_mask_cycles;
        for (const db::NetId net : context.observations) {
            context.observation_names.push_back(net_name(database, net));
        }
    }

    atpg::FaultListFile faults;
    const db::Status read = atpg::read_faults(faults_path, database, faults);
    if (!read.ok()) {
        err << "gmax: cannot read faults '" << faults_path << "': " << read.message() << "\n";
        return ExitCode::Design;
    }

    out << "raw faults: " << faults.raw.size() << "\n";
    out << "collapsed faults: " << faults.collapsed.size() << "\n";

    const std::size_t grade_count = faults.collapsed.size();
    std::vector<FaultGrade> grades(grade_count);
    std::vector<std::exception_ptr> grade_errors(grade_count);
    const std::size_t chunk_count = (grade_count + kFaultChunk - 1) / kFaultChunk;
    const std::size_t worker_count = chunk_count == 0 ? 1 : std::min(threads, chunk_count);
    const auto grade_chunk = [&](const std::size_t chunk) {
        const std::size_t begin = chunk * kFaultChunk;
        const std::size_t end = std::min(begin + kFaultChunk, grade_count);
        for (std::size_t index = begin; index < end; ++index) {
            try {
                grades[index] = grade_fault(database.flat(), faults.collapsed[index],
                                            graded_observables, budget, case_assignments, ppi_nets,
                                            &pattern_context, static_cast<std::uint32_t>(index),
                                            net_name(database, faults.collapsed[index].net));
            } catch (...) {
                grade_errors[index] = std::current_exception();
            }
        }
    };

    if (worker_count == 1) {
        for (std::size_t chunk = 0; chunk < chunk_count; ++chunk) {
            grade_chunk(chunk);
        }
    } else {
        // Chunks are handed out by index and results land in fault-ID slots, so
        // the merge is an order-independent assignment rather than a reduction.
        std::atomic<std::size_t> next_chunk{0};
        std::vector<std::thread> workers;
        workers.reserve(worker_count);
        for (std::size_t worker = 0; worker < worker_count; ++worker) {
            workers.emplace_back([&] {
                for (;;) {
                    const std::size_t chunk = next_chunk.fetch_add(1, std::memory_order_relaxed);
                    if (chunk >= chunk_count) {
                        return;
                    }
                    grade_chunk(chunk);
                }
            });
        }
        for (std::thread& worker : workers) {
            worker.join();
        }
    }
    for (const std::exception_ptr& error : grade_errors) {
        if (error) {
            std::rethrow_exception(error);
        }
    }

    std::size_t detected = 0;
    std::size_t untestable = 0;
    std::size_t masked = 0;
    std::size_t aborted = 0;
    std::size_t backtracks = 0;
    std::size_t decisions = 0;
    // One flag per collapsed fault, in the same order as `outcomes`, so a raw fault
    // can inherit its representative's masked state.
    std::vector<char> masked_outcome;
    masked_outcome.reserve(grade_count);
    std::vector<report::FaultOutcome> outcomes;
    outcomes.reserve(grade_count);
    for (std::size_t index = 0; index < grade_count; ++index) {
        const sim::Fault& fault = faults.collapsed[index];
        const FaultGrade& grade = grades[index];
        // ADR-013 section 2: the mask forced the observations this fault needed to X,
        // so the run did not detect it. It is `masked` only when the same fault is
        // detected with those observations restored: that re-grade is the proof the
        // mask, not redundancy, removed it. A masked fault counts inside `untestable`
        // and never as aborted, so the coverage denominators do not move.
        const bool is_masked =
            mask_applied && grade.status != atpg::PodemStatus::Detected &&
            grade_fault(database.flat(), fault, capture_observables, budget, case_assignments,
                        all_ppi_nets, nullptr, 0, std::string())
                    .status == atpg::PodemStatus::Detected;
        if (is_masked) {
            ++masked;
            ++untestable;
        } else {
            switch (grade.status) {
            case atpg::PodemStatus::Detected:
                ++detected;
                break;
            case atpg::PodemStatus::Untestable:
                ++untestable;
                break;
            case atpg::PodemStatus::Aborted:
                ++aborted;
                break;
            }
        }
        masked_outcome.push_back(is_masked ? 1 : 0);
        backtracks += grade.backtracks;
        decisions += grade.decisions;
        outcomes.push_back(report::FaultOutcome{fault, net_name(database, fault.net), grade.status,
                                                grade.decisions, grade.backtracks,
                                                grade.sat_fallback ? "sat" : "podem", is_masked});

        const std::string_view status_name =
            is_masked ? std::string_view("masked") : atpg::podem_status_name(grade.status);
        out << "fault " << fault.net << ' ' << (fault.stuck == sim::StuckValue::One ? '1' : '0')
            << ": " << status_name << " decisions=" << grade.decisions
            << " backtracks=" << grade.backtracks << (grade.sat_fallback ? " [sat]" : "") << '\n';
    }

    // One pattern per detected fault, in collapsed-fault order, so the set is the
    // same whatever order the workers finished in.
    pattern::PatternSet pattern_set;
    pattern_set.capture_hash = pattern_context.capture_hash;
    pattern_set.masked_domains = pattern_context.masked_domains;
    pattern_set.patterns.reserve(grade_count);
    for (FaultGrade& grade : grades) {
        if (grade.pattern) {
            pattern_set.patterns.push_back(std::move(*grade.pattern));
        }
    }

    // WP-105 slice 2: the greedy merge pass runs once after the workers join, in
    // collapsed-fault order, so it is single-threaded and cannot see completion
    // order (ADR-011). Re-grading compares through the run's own graded
    // observation list, and every merged pattern is checked against its whole
    // covered set before it is kept.
    pattern::GradedFrame graded_frame;
    graded_frame.observation_nets = graded_observables;
    std::vector<pattern::GradedFault> graded_faults;
    graded_faults.reserve(grade_count);
    for (std::size_t index = 0; index < grade_count; ++index) {
        graded_faults.push_back({static_cast<std::uint32_t>(index), faults.collapsed[index]});
    }
    // WP-106 slice 1: build each candidate's seed view from the graded capture
    // frame, not from the report record's seed lists. The drive plane is the
    // cycle's primary-input vector; the load-frame bits follow the capture
    // frame's PPI order, with the values the search assigned to each net.
    const auto make_candidates = [&](const std::vector<pattern::Pattern>& patterns) {
        std::vector<pattern::MergeCandidate> candidates;
        candidates.reserve(patterns.size());
        for (const pattern::Pattern& source : patterns) {
            pattern::MergeCandidate candidate;
            candidate.pattern = source;
            candidate.frame.drive = source.drive;
            if (graded_capture_frame == nullptr) {
                candidate.frame.ppi = source.ppi;
            } else {
                for (const scan::FramePpi& ppi : graded_capture_frame->ppis) {
                    if (ppi.seed == scan::PpiSeed::Unknown) {
                        continue;
                    }
                    const std::string name = net_name(database, ppi.q_net);
                    sim::Logic4 value = sim::Logic4::X;
                    for (const pattern::PatternPpi& seed : source.ppi) {
                        if (seed.name == name) {
                            value = seed.value;
                            break;
                        }
                    }
                    candidate.frame.ppi.push_back({name, value});
                }
            }
            candidates.push_back(std::move(candidate));
        }
        return candidates;
    };
    const std::vector<pattern::MergeCandidate> merge_candidates =
        make_candidates(pattern_set.patterns);
    const pattern::CompactResult compacted = pattern::compact_patterns(
        database.flat(), database.strings(), graded_frame, merge_candidates, graded_faults);
    pattern_set.patterns = compacted.patterns;

    // WP-105 slice 3: the absorb pass runs after the merge, over the already
    // detected faults only, so it can never change a fault's status. Each
    // absorbed fault is re-graded with its pattern's whole covered set.
    std::vector<pattern::GradedFault> detected_faults;
    detected_faults.reserve(detected);
    for (std::size_t index = 0; index < grade_count; ++index) {
        if (masked_outcome[index] == 0 && grades[index].status == atpg::PodemStatus::Detected) {
            detected_faults.push_back(graded_faults[index]);
        }
    }
    const std::vector<pattern::MergeCandidate> absorb_candidates =
        make_candidates(compacted.patterns);
    const pattern::AbsorbResult absorbed_pass =
        pattern::absorb_patterns(database.flat(), database.strings(), graded_frame,
                                 absorb_candidates, detected_faults, budget);
    pattern_set.patterns = absorbed_pass.patterns;

    report::CoverageSummary summary;
    summary.raw = faults.raw.size();
    summary.collapsed = faults.collapsed.size();
    summary.detected = detected;
    summary.untestable = untestable;
    summary.masked = masked;
    summary.aborted = aborted;
    summary.decisions = decisions;
    summary.backtracks = backtracks;
    std::vector<atpg::PodemStatus> collapsed_status;
    collapsed_status.reserve(outcomes.size());
    for (const report::FaultOutcome& outcome : outcomes) {
        collapsed_status.push_back(outcome.status);
    }
    for (const std::uint32_t collapsed_id : faults.raw_to_collapsed) {
        const bool known = collapsed_id < collapsed_status.size();
        // A raw fault inherits its representative's masked state, so `raw_masked`
        // stays a subset of `raw_untestable` just as `masked` stays inside
        // `untestable`.
        if (known && masked_outcome[collapsed_id] != 0) {
            ++summary.raw_masked;
            ++summary.raw_untestable;
            continue;
        }
        const atpg::PodemStatus status =
            known ? collapsed_status[collapsed_id] : atpg::PodemStatus::Aborted;
        switch (status) {
        case atpg::PodemStatus::Detected:
            ++summary.raw_detected;
            break;
        case atpg::PodemStatus::Untestable:
            ++summary.raw_untestable;
            break;
        case atpg::PodemStatus::Aborted:
            ++summary.raw_aborted;
            break;
        }
    }

    out << "detected: " << detected << "\n";
    out << "untestable: " << untestable << "\n";
    out << "masked: " << masked << "\n";
    out << "aborted: " << aborted << "\n";
    out << "backtracks: " << backtracks << "\n";
    out << "decisions: " << decisions << "\n";
    const std::size_t pattern_frame_count = frames.size() * pattern_set.patterns.size();
    out << "patterns: " << pattern_set.patterns.size() << "\n";
    out << "frames: " << pattern_frame_count << "\n";
    out << "merged: " << compacted.merged << " refused: " << compacted.refused << "\n";
    out << "absorbed: " << absorbed_pass.absorbed << "\n";
    out << "coverage raw: " << summary.raw_detected << '/' << summary.raw << "\n";
    out << "coverage collapsed: " << summary.detected << '/' << summary.collapsed << "\n";
    out << "coverage testable: " << summary.detected << '/' << (summary.detected + summary.aborted)
        << "\n";
    out << "coverage atpg: " << summary.detected << '/' << summary.collapsed << "\n";
    out << "netlist hash: " << report::hex32(faults.header.netlist_hash) << "\n";
    out << "fault-list hash: " << report::hex32(faults.header.fault_list_hash) << "\n";
    out << "constraints status: " << db::constraints_status_name(constraints_status) << "\n";
    if (constraints_status != db::ConstraintsStatus::Absent) {
        out << "constraints hash: " << report::hex32(constraints_hash_value) << "\n";
    }

    report::CoverageReport coverage;
    coverage.design = database.design().top;
    coverage.netlist_hash = faults.header.netlist_hash;
    coverage.fault_list_hash = faults.header.fault_list_hash;
    coverage.constraints_status = constraints_status;
    coverage.constraints_hash = constraints_hash_value;
    // ADR-013 section 6: the capture object. A procedure with no cycle makes no
    // capture claim, which the report calls `absent`; anything else reached grading,
    // so its procedure is `enforced` and the hash covers the canonical payload the
    // run actually applied.
    report::CaptureReport capture_report;
    capture_report.absent = capture_procedure.cycles.empty();
    if (!capture_report.absent) {
        capture_report.procedure =
            std::string(gmax::dft::capture_kind_name(capture_procedure.kind));
        capture_report.derived = capture_procedure.derived;
        capture_report.hash = gmax::dft::capture_hash(capture_procedure);
        for (const gmax::dft::CaptureCycle& cycle : capture_procedure.cycles) {
            report::CaptureCycleReport cycle_report;
            for (const gmax::dft::CaptureGroup& group : cycle.groups) {
                report::CaptureGroupReport group_report;
                group_report.clocks = group.timing.clocks;
                group_report.edge = group.timing.edge;
                cycle_report.groups.push_back(std::move(group_report));
            }
            capture_report.cycles.push_back(std::move(cycle_report));
        }
    }
    // ADR-013 section 5's DFT019: a false path between two clocks the procedure
    // captures apart hides the capture edge between them. It is a warning, so the run
    // grades and records it rather than refusing.
    std::vector<report::FalsePathWarningReport> false_path_warnings;
    for (const gmax::dft::FalsePathWarning& warning :
         gmax::dft::find_false_path_warnings(capture_procedure, database.constraints())) {
        report::FalsePathWarningReport finding;
        finding.from = warning.from_clock;
        finding.to = warning.to_clock;
        finding.line = warning.line;
        false_path_warnings.push_back(std::move(finding));
    }
    coverage.false_paths = false_path_warnings;
    coverage.capture = capture_report;
    // ADR-013 section 6: the enforced list names what the run actually used, never
    // what the database holds. A procedure that ran applied the clock-group model,
    // so an enforced capture cannot be reported without it, and a run that examined
    // a retained false-path set names that too.
    coverage.enforced = report::enforced_constructs(!case_assignments.empty(), capture_report,
                                                    !database.constraints().false_paths.empty());
    coverage.budget = budget;
    coverage.summary = summary;
    std::vector<std::string> fault_reasons;
    fault_reasons.reserve(outcomes.size());
    for (const report::FaultOutcome& outcome : outcomes) {
        if (outcome.masked) {
            fault_reasons.emplace_back("masked");
        } else {
            fault_reasons.emplace_back(atpg::podem_status_name(outcome.status));
        }
    }
    coverage.faults = std::move(outcomes);
    const std::string coverage_text = report::coverage_json(coverage);

    if (write_reports) {
        // ADR-013 section 4: the directory appears only when the reports are about to be
        // written, so every refusal above leaves no trace on disk.
        std::error_code directory_error;
        std::filesystem::create_directories(report_directory, directory_error);
        if (directory_error || !std::filesystem::is_directory(report_directory, directory_error)) {
            err << "gmax: cannot use report directory '" << report_directory
                << "': " << (directory_error ? directory_error.message() : "not a directory")
                << '\n';
            return ExitCode::Design;
        }
        const std::filesystem::path coverage_path =
            std::filesystem::path(report_directory) / "coverage.json";
        const std::filesystem::path manifest_path =
            std::filesystem::path(report_directory) / "manifest.json";
        const db::Status coverage_status =
            report::write_text(coverage_path.string(), coverage_text);
        if (!coverage_status.ok()) {
            err << "gmax: cannot write coverage report '" << coverage_path.string()
                << "': " << coverage_status.message() << '\n';
            return ExitCode::Design;
        }

        std::filesystem::path patterns_path;
        std::string patterns_text;
        std::filesystem::path stil_path;
        std::string stil_text;
        patterns_path = std::filesystem::path(report_directory) / "patterns.json";
        patterns_text = report::patterns_json(pattern_set);
        const db::Status patterns_status =
            report::write_text(patterns_path.string(), patterns_text);
        if (!patterns_status.ok()) {
            err << "gmax: cannot write pattern report '" << patterns_path.string()
                << "': " << patterns_status.message() << "\n";
            return ExitCode::Design;
        }
        // WP-106/WP-211/WP-215: every run exports the recorded set through the
        // canonical pattern IR: STIL, full WGL and the tester cycle/timing writer.
        const pattern::PatternIr ir = pattern::build_pattern_ir(
            database, capture_procedure, chain_map, frames, pattern_set, faults.collapsed);
        std::string ir_error;
        if (!pattern::valid_ir(ir, ir_error)) {
            err << "gmax: cannot write pattern export: " << ir_error << "\n";
            return ExitCode::Design;
        }
        stil_path = std::filesystem::path(report_directory) / "patterns.stil";
        stil_text = pattern::write_stil(ir);
        const db::Status stil_status = report::write_text(stil_path.string(), stil_text);
        if (!stil_status.ok()) {
            err << "gmax: cannot write pattern STIL '" << stil_path.string()
                << "': " << stil_status.message() << "\n";
            return ExitCode::Design;
        }
        const std::filesystem::path wgl_path =
            std::filesystem::path(report_directory) / "patterns.wgl";
        const std::string wgl_text = pattern::write_wgl(ir, {database.design().top});
        const db::Status wgl_status = report::write_text(wgl_path.string(), wgl_text);
        if (!wgl_status.ok()) {
            err << "gmax: cannot write pattern WGL '" << wgl_path.string()
                << "': " << wgl_status.message() << "\n";
            return ExitCode::Design;
        }
        const std::filesystem::path tester_path =
            std::filesystem::path(report_directory) / "patterns.tester";
        const std::string tester_text = pattern::write_tester_cycles(ir);
        const db::Status tester_status = report::write_text(tester_path.string(), tester_text);
        if (!tester_status.ok()) {
            err << "gmax: cannot write tester cycles '" << tester_path.string()
                << "': " << tester_status.message() << "\n";
            return ExitCode::Design;
        }

        // Independent fault simulation over the exported patterns, plus the
        // uncovered-fault list with each fault's ATPG reason.
        sim::FaultSimulationReport faultsim =
            sim::simulate_patterns(database.flat(), database.strings(), capture_observables,
                                   pattern_set, faults.collapsed, fault_reasons);
        faultsim.design = database.design().top;
        const std::filesystem::path faultsim_path =
            std::filesystem::path(report_directory) / "faultsim.json";
        const std::string faultsim_text = sim::fault_simulation_json(faultsim);
        const db::Status faultsim_status =
            report::write_text(faultsim_path.string(), faultsim_text);
        if (!faultsim_status.ok()) {
            err << "gmax: cannot write fault simulation report '" << faultsim_path.string()
                << "': " << faultsim_status.message() << "\n";
            return ExitCode::Design;
        }
        const std::filesystem::path uncovered_path =
            std::filesystem::path(report_directory) / "uncovered.txt";
        const std::string uncovered_text = sim::uncovered_faults_text(faultsim);
        const db::Status uncovered_status =
            report::write_text(uncovered_path.string(), uncovered_text);
        if (!uncovered_status.ok()) {
            err << "gmax: cannot write uncovered faults '" << uncovered_path.string()
                << "': " << uncovered_status.message() << "\n";
            return ExitCode::Design;
        }

        // Test compression: build or ingest a network and report compressed
        // channels and compacted outputs over the exported IR.
        std::filesystem::path compression_path;
        std::string compression_text;
        if (const OptionValue* compression_option = find_option(invocation, "compression")) {
            compress::CompressionNetwork network;
            std::string network_error;
            if (compression_option->value == "illinois" || compression_option->value == "xor") {
                compress::CompressionConfig config;
                config.kind = compression_option->value == "illinois"
                                  ? compress::CompressionKind::Illinois
                                  : compress::CompressionKind::Xor;
                config.chains =
                    static_cast<std::uint32_t>(std::max<std::size_t>(ir.scan_chains.size(), 1));
                config.channels = 1;
                if (const OptionValue* channels = find_option(invocation, "compression-channels")) {
                    std::uint64_t value = 0;
                    if (!parse_u64(channels->value, value) || value == 0 || value > 4096) {
                        err << "gmax: invalid --compression-channels '" << channels->value << "'\n";
                        return ExitCode::Usage;
                    }
                    config.channels = static_cast<std::uint32_t>(value);
                }
                config.outputs = 1;
                if (const OptionValue* outputs = find_option(invocation, "compression-outputs")) {
                    std::uint64_t value = 0;
                    if (!parse_u64(outputs->value, value) || value == 0 || value > 4096) {
                        err << "gmax: invalid --compression-outputs '" << outputs->value << "'\n";
                        return ExitCode::Usage;
                    }
                    config.outputs = static_cast<std::uint32_t>(value);
                }
                config.name = database.design().top;
                network = compress::build_network(config);
            } else {
                std::ifstream file(compression_option->value, std::ios::binary);
                if (!file) {
                    err << "gmax: cannot read compression network '" << compression_option->value
                        << "'\n";
                    return ExitCode::Design;
                }
                std::ostringstream buffer;
                buffer << file.rdbuf();
                if (!compress::read_network_json(buffer.str(), network, network_error)) {
                    err << "gmax: invalid compression network '" << compression_option->value
                        << "': " << network_error << "\n";
                    return ExitCode::Design;
                }
            }
            std::ostringstream json;
            json << "{\"schema\":\"gmax-compression-1\",\"network\":"
                 << compress::write_network_json(network) << ",\"patterns\":[";
            std::size_t compressed_ok = 0;
            for (std::size_t p = 0; p < ir.patterns.size(); ++p) {
                if (p != 0) {
                    json << ',';
                }
                const pattern::IrPattern& item = ir.patterns[p];
                const std::uint32_t chains = network.chains;
                std::uint32_t length = 1;
                std::vector<std::vector<std::uint8_t>> chain_in(chains,
                                                                std::vector<std::uint8_t>(1, 0));
                std::vector<std::vector<std::uint8_t>> chain_out(chains,
                                                                 std::vector<std::uint8_t>(1, 2));
                bool used_frames = false;
                if (ir.scan_chains.size() == chains && !item.frames.empty()) {
                    std::uint32_t cells = 0;
                    for (const pattern::ScanChain& chain : ir.scan_chains) {
                        cells = std::max<std::uint32_t>(
                            cells, static_cast<std::uint32_t>(chain.cells.size()));
                    }
                    length = std::max<std::uint32_t>(cells, 1);
                    chain_in.assign(chains, std::vector<std::uint8_t>(length, 0));
                    chain_out.assign(chains, std::vector<std::uint8_t>(length, 2));
                    for (const pattern::ScanFrame& frame : item.frames) {
                        if (frame.phase == pattern::FramePhase::Load) {
                            for (std::size_t chain = 0; chain < ir.scan_chains.size(); ++chain) {
                                for (std::size_t bit = 0;
                                     bit < ir.scan_chains[chain].cells.size() && bit < length;
                                     ++bit) {
                                    for (std::size_t b = 0; b < frame.bits.size(); ++b) {
                                        if (frame.bits[b] != ir.scan_chains[chain].cells[bit]) {
                                            continue;
                                        }
                                        const bool masked =
                                            b < frame.mask.size() && frame.mask[b] != 0;
                                        if (!masked && b < frame.values.size() &&
                                            frame.values[b] == sim::Logic4::One) {
                                            chain_in[chain][bit] = 1;
                                        }
                                        break;
                                    }
                                }
                            }
                            used_frames = true;
                        } else if (frame.phase == pattern::FramePhase::Unload) {
                            for (std::size_t chain = 0; chain < ir.scan_chains.size(); ++chain) {
                                for (std::size_t bit = 0;
                                     bit < ir.scan_chains[chain].cells.size() && bit < length;
                                     ++bit) {
                                    for (std::size_t b = 0; b < frame.bits.size(); ++b) {
                                        if (frame.bits[b] != ir.scan_chains[chain].cells[bit]) {
                                            continue;
                                        }
                                        const bool masked =
                                            b < frame.mask.size() && frame.mask[b] != 0;
                                        if (!masked && b < frame.values.size() &&
                                            frame.values[b] == sim::Logic4::One) {
                                            chain_out[chain][bit] = 1;
                                        } else if (!masked && b < frame.values.size() &&
                                                   frame.values[b] == sim::Logic4::Zero) {
                                            chain_out[chain][bit] = 0;
                                        }
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
                if (!used_frames) {
                    chain_in.assign(chains, std::vector<std::uint8_t>(1, 0));
                    chain_out.assign(chains, std::vector<std::uint8_t>(1, 2));
                    if (!item.cycles.empty()) {
                        for (std::size_t index = 0;
                             index < item.cycles.front().drive.size() && index < ir.signals.size();
                             ++index) {
                            const std::uint8_t value =
                                item.cycles.front().drive[index] == sim::Logic4::One ? 1 : 0;
                            if (index < chains) {
                                chain_in[index][0] = value;
                            }
                        }
                    }
                }
                compress::CompressedVector vector;
                std::string compress_error;
                const bool encoded =
                    compress::compress_inputs(network, chain_in, length, vector, compress_error);
                std::vector<std::uint8_t> expect;
                std::vector<std::uint8_t> mask;
                std::string compact_error;
                const bool compacted =
                    encoded && compress::compact_outputs(network, chain_out, length, expect, mask,
                                                         compact_error);
                json << "{\"id\":" << item.id << ",\"input_bits\":" << chains * length
                     << ",\"channel_bits\":" << network.channels * length << ",\"status\":\"";
                if (compacted) {
                    ++compressed_ok;
                    json << "compressed\",\"channels\":[";
                    for (std::size_t i = 0; i < vector.channels.size(); ++i) {
                        if (i != 0) {
                            json << ',';
                        }
                        json << static_cast<int>(vector.channels[i]);
                    }
                    json << "],\"expect\":[";
                    for (std::size_t i = 0; i < expect.size(); ++i) {
                        if (i != 0) {
                            json << ',';
                        }
                        json << static_cast<int>(expect[i]);
                    }
                    json << "],\"mask\":[";
                    for (std::size_t i = 0; i < mask.size(); ++i) {
                        if (i != 0) {
                            json << ',';
                        }
                        json << static_cast<int>(mask[i]);
                    }
                    json << "]}";
                } else {
                    json << (encoded ? "compact-error" : "encode-error")
                         << "\",\"detail\":" << json_quote(encoded ? compact_error : compress_error)
                         << '}';
                }
            }
            json << "],\"compressed\":" << compressed_ok << ",\"total\":" << ir.patterns.size()
                 << '}';
            compression_path = std::filesystem::path(report_directory) / "compression.json";
            compression_text = json.str();
            const db::Status compression_status =
                report::write_text(compression_path.string(), compression_text);
            if (!compression_status.ok()) {
                err << "gmax: cannot write compression report '" << compression_path.string()
                    << "': " << compression_status.message() << "\n";
                return ExitCode::Design;
            }
            out << "compressed patterns: " << compressed_ok << '/' << ir.patterns.size() << "\n";
        }

        report::RunManifest manifest;
        manifest.tool_version = std::string(version());
        manifest.design = database.design().top;
        manifest.design_path = design_path;
        manifest.faults_path = faults_path;
        manifest.coverage_path = coverage_path.string();
        manifest.netlist_hash = faults.header.netlist_hash;
        manifest.fault_list_hash = faults.header.fault_list_hash;
        manifest.coverage_hash = db::crc32(coverage_text);
        manifest.patterns_path = patterns_path.string();
        manifest.patterns_hash = db::crc32(patterns_text);
        manifest.pattern_count = pattern_set.patterns.size();
        manifest.pattern_frames = pattern_frame_count;
        if (!stil_path.empty()) {
            manifest.stil_path = stil_path.string();
            manifest.stil_hash = db::crc32(stil_text);
            manifest.stil_count = pattern_set.patterns.size();
        }
        manifest.wgl_path = wgl_path.string();
        manifest.wgl_hash = db::crc32(wgl_text);
        manifest.tester_path = tester_path.string();
        manifest.tester_hash = db::crc32(tester_text);
        manifest.faultsim_path = faultsim_path.string();
        manifest.faultsim_hash = db::crc32(faultsim_text);
        manifest.uncovered_path = uncovered_path.string();
        manifest.uncovered_hash = db::crc32(uncovered_text);
        if (!compression_path.empty()) {
            manifest.compression_path = compression_path.string();
            manifest.compression_hash = db::crc32(compression_text);
        }
        // ADR-012: constraints are a run input with their own identity. The SDC
        // path is provenance only and is never part of the hash.
        manifest.constraints_status = constraints_status;
        manifest.constraints_hash = constraints_hash_value;
        manifest.profile_path = profile.path;
        manifest.profile_hash = profile.hash;
        manifest.chain_map_hash = scan::chain_map_hash(chain_map);
        manifest.chain_map_derived = chain_map.derived;
        manifest.capture = capture_report;
        manifest.false_paths = false_path_warnings;
        manifest.gates = database.flat().gate_count();
        manifest.nets = database.flat().net_count();
        manifest.budget = budget;
        manifest.threads = static_cast<std::uint32_t>(worker_count);
        manifest.summary = summary;
        const db::Status manifest_status =
            report::write_text(manifest_path.string(), report::manifest_json(manifest));
        if (!manifest_status.ok()) {
            err << "gmax: cannot write run manifest '" << manifest_path.string()
                << "': " << manifest_status.message() << '\n';
            return ExitCode::Design;
        }
        out << "pattern report: '" << patterns_path.generic_string() << "'" << "\n";
        if (!stil_path.empty()) {
            out << "pattern STIL: '" << stil_path.generic_string() << "'" << "\n";
        }
        out << "pattern WGL: '" << wgl_path.generic_string() << "'\n";
        out << "tester cycles: '" << tester_path.generic_string() << "'\n";
        out << "fault simulation: '" << faultsim_path.generic_string() << "' detected "
            << faultsim.detected_faults << '/' << faultsim.total_faults << "\n";
        out << "uncovered faults: '" << uncovered_path.generic_string() << "' count "
            << faultsim.uncovered.size() << "\n";
        if (!compression_path.empty()) {
            out << "compression report: '" << compression_path.generic_string() << "'\n";
        }
        out << "coverage report: '" << coverage_path.generic_string() << "'\n";
        out << "run manifest: '" << manifest_path.generic_string() << "'\n";
    }

    return aborted == 0 ? ExitCode::Success : ExitCode::AtpgIncomplete;
}

ExitCode sat_smoke_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::vector<std::string>& positionals = invocation.positionals;
    const std::string& design_path = positionals[0];
    const std::string& faults_path = positionals[1];
    const std::string& report_path = positionals[2];

    sim::Fault sat_fault;
    sim::Fault unsat_fault;
    std::string parse_error;
    if (!parse_fault_spec(positionals[3], sat_fault, parse_error) ||
        !parse_fault_spec(positionals[4], unsat_fault, parse_error)) {
        err << "gmax: " << parse_error << "\n";
        return ExitCode::Usage;
    }

    db::DesignDb database;
    const db::Status loaded = db::DesignDb::load(design_path, database);
    if (!loaded.ok()) {
        err << "gmax: cannot load design '" << design_path << "': " << loaded.message() << "\n";
        return ExitCode::Design;
    }

    std::string primary_output_error;
    const std::vector<db::NetId> observables = primary_outputs(database, primary_output_error);
    if (!primary_output_error.empty()) {
        err << "gmax: " << primary_output_error << "\n";
        return ExitCode::Design;
    }

    atpg::FaultListFile faults;
    const db::Status read = atpg::read_faults(faults_path, database, faults);
    if (!read.ok()) {
        err << "gmax: cannot read faults '" << faults_path << "': " << read.message() << "\n";
        return ExitCode::Design;
    }

    for (const sim::Fault& fault : {sat_fault, unsat_fault}) {
        if (std::find(faults.collapsed.begin(), faults.collapsed.end(), fault) ==
            faults.collapsed.end()) {
            err << "gmax: fault " << fault.net << ' '
                << (fault.stuck == sim::StuckValue::One ? '1' : '0')
                << " is not in the collapsed fault list\n";
            return ExitCode::Design;
        }
    }

    report::SatSmokeReport smoke;
    smoke.design = database.design().top;
    smoke.netlist_hash = faults.header.netlist_hash;
    smoke.fault_list_hash = faults.header.fault_list_hash;

    const std::pair<sim::Fault, std::string> cases[] = {
        {sat_fault, "sat"},
        {unsat_fault, "unsat"},
    };
    for (const auto& [fault, expected] : cases) {
        const atpg::SatFaultResult result = atpg::check_fault(database.flat(), fault, observables);
        report::SatSmokeCase item;
        item.fault = fault;
        item.net_name = net_name(database, fault.net);
        item.expected = expected;
        item.status = result.status;
        item.conflicts = result.conflicts;
        item.variables = result.variables;
        item.clauses = result.clauses;
        item.solver_timed_out = result.solver_timed_out;
        smoke.cases.push_back(std::move(item));

        const bool expected_match =
            (expected == "sat" && result.status == atpg::SatFaultStatus::Detected) ||
            (expected == "unsat" && result.status == atpg::SatFaultStatus::Untestable);
        if (!expected_match) {
            err << "gmax: SAT smoke case " << fault.net << ' '
                << (fault.stuck == sim::StuckValue::One ? '1' : '0') << " was not " << expected
                << "\n";
            return ExitCode::AtpgIncomplete;
        }
    }

    const std::filesystem::path path(report_path);
    if (path.has_parent_path()) {
        std::error_code directory_error;
        std::filesystem::create_directories(path.parent_path(), directory_error);
        if (directory_error) {
            err << "gmax: cannot create report directory '" << path.parent_path().string()
                << "': " << directory_error.message() << '\n';
            return ExitCode::Design;
        }
    }
    const db::Status written = report::write_text(report_path, report::sat_smoke_json(smoke));
    if (!written.ok()) {
        err << "gmax: cannot write SAT smoke report '" << report_path << "': " << written.message()
            << '\n';
        return ExitCode::Design;
    }

    out << "sat smoke cases: " << smoke.cases.size() << '\n';
    out << "sat smoke report: '" << report_path << "'\n";
    return ExitCode::Success;
}

ExitCode read_sdc_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& sdc_path = invocation.positionals[0];
    const frontend::SdcResult result = frontend::read_sdc_file(sdc_path);
    if (!result.diagnostics.empty()) {
        print_diagnostics(result.diagnostics, err);
    }
    if (!result.ok) {
        if (result.diagnostics.empty()) {
            err << "gmax: the SDC frontend failed without a diagnostic\n";
        }
        return ExitCode::Design;
    }

    const frontend::SdcConstraints& constraints = result.constraints;
    std::size_t warnings = 0;
    for (const frontend::Diagnostic& diagnostic : result.diagnostics) {
        if (!diagnostic.is_error()) {
            ++warnings;
        }
    }
    std::size_t input_delays = 0;
    std::size_t output_delays = 0;
    for (const frontend::SdcDelay& delay : constraints.delays) {
        if (delay.kind == frontend::SdcDelayKind::Input) {
            ++input_delays;
        } else {
            ++output_delays;
        }
    }

    out << "sdc: " << sdc_path << '\n';
    out << "clocks: " << constraints.clocks.size() << '\n';
    for (const frontend::SdcClock& clock : constraints.clocks) {
        out << "  clock " << clock.name << " period=" << clock.period << " source=" << clock.source;
        if (clock.generated) {
            out << " generated master=" << clock.master_clock << " source_pin=" << clock.source_pin;
            if (clock.divide_by != 0) {
                out << " divide_by=" << clock.divide_by;
            }
            if (clock.multiply_by != 0) {
                out << " multiply_by=" << clock.multiply_by;
            }
        }
        out << '\n';
        // ADR-012 section 4: a generated clock's master is checked against the
        // declared clocks and the clock's -source, and an implicit link is
        // checked for an ambiguous source. A finding is annotated here and
        // counted in `warnings`; the clock keeps its recorded master.
        if (clock.generated) {
            const frontend::SdcGeneratedClockIssues issues =
                frontend::sdc_generated_clock_issues(constraints, clock);
            for (const std::string& master : issues.unknown) {
                out << "  unknown master " << master << '\n';
            }
            for (const std::string& master : issues.conflicting) {
                out << "  conflicting master " << master << '\n';
            }
            if (!issues.ambiguous.empty()) {
                out << "  ambiguous source " << clock.source_pin << " (";
                for (std::size_t i = 0; i < issues.ambiguous.size(); ++i) {
                    if (i != 0) {
                        out << ' ';
                    }
                    out << issues.ambiguous[i];
                }
                out << ")" << '\n';
            }
            for (const std::string& cycle : issues.cycles) {
                out << "  master cycle " << cycle << '\n';
            }
        }
    }
    out << "clock groups: " << constraints.clock_groups.size() << '\n';
    for (const frontend::SdcClockGroup& group : constraints.clock_groups) {
        out << "  group " << frontend::sdc_clock_group_kind_name(group.kind);
        for (const std::vector<std::string>& clocks : group.groups) {
            out << " [";
            for (std::size_t i = 0; i < clocks.size(); ++i) {
                if (i != 0) {
                    out << ' ';
                }
                out << clocks[i];
            }
            out << ']';
        }
        out << '\n';
        // ADR-012 section 4: the members are checked against the declared clock
        // names. A finding is annotated here and counted in `warnings`; the
        // member stays in the group and the set keeps its status.
        const frontend::SdcClockGroupIssues issues =
            frontend::sdc_clock_group_issues(constraints, group);
        for (const std::string& member : issues.unknown) {
            out << "  unknown member " << member << '\n';
        }
        for (const std::string& member : issues.conflicting) {
            out << "  conflicting member " << member << '\n';
        }
    }
    out << "case analysis: " << constraints.case_analysis.size() << '\n';
    for (const frontend::SdcCaseAnalysis& item : constraints.case_analysis) {
        out << "  case " << item.object << '=' << (item.value ? '1' : '0') << '\n';
    }
    out << "false paths: " << constraints.false_paths.size() << '\n';
    for (const frontend::SdcFalsePath& path : constraints.false_paths) {
        out << "  false_path from=";
        for (std::size_t i = 0; i < path.from.size(); ++i) {
            out << (i == 0 ? "" : ",") << path.from[i];
        }
        out << " to=";
        for (std::size_t i = 0; i < path.to.size(); ++i) {
            out << (i == 0 ? "" : ",") << path.to[i];
        }
        out << '\n';
    }
    out << "input delays: " << input_delays << '\n';
    out << "output delays: " << output_delays << '\n';
    out << "driving cells: " << constraints.driving_cells.size() << '\n';
    out << "loads: " << constraints.loads.size() << '\n';
    out << "warnings: " << warnings << '\n';

    // ADR-012 decision 1: report-only stays the default. Attachment needs both
    // --design and --output, and read_sdc never overwrites its input database.
    std::string design_option;
    std::string output_option;
    for (const OptionValue& option : invocation.options) {
        if (option.name == "design") {
            design_option = option.value;
        } else if (option.name == "output") {
            output_option = option.value;
        }
    }
    if (design_option.empty() != output_option.empty()) {
        err << "gmax: read_sdc needs --design and --output together\n";
        return ExitCode::Usage;
    }

    db::Constraints attached = frontend::to_constraints(constraints, result.diagnostics);
    db::ClockDomains domains;
    bool have_domains = false;

    if (!design_option.empty()) {
        std::error_code equivalent_error;
        if (design_option == output_option ||
            (std::filesystem::exists(design_option, equivalent_error) &&
             std::filesystem::equivalent(design_option, output_option, equivalent_error))) {
            err << "gmax: --output must differ from --design; read_sdc never overwrites its "
                   "input database\n";
            return ExitCode::Usage;
        }

        db::DesignDb database;
        const db::Status loaded = db::DesignDb::load(design_option, database);
        if (!loaded.ok()) {
            err << "gmax: cannot load design '" << design_option << "': " << loaded.message()
                << '\n';
            return ExitCode::Design;
        }

        // A resolved case value is enforceable only on a net that is a top-level
        // input port. An object that names nothing is an error; one that resolves
        // to something else marks the whole set incomplete rather than being
        // silently dropped while its supported companions are kept.
        for (const db::ConstraintCaseAnalysis& item : attached.case_analysis) {
            db::NetId net = db::kInvalidId;
            if (!resolve_net(database, item.object, net)) {
                err << "gmax: case-analysis object '" << item.object
                    << "' does not resolve unambiguously\n";
                return ExitCode::Design;
            }
            if (database.flat().driver[net] != db::kPrimaryInput) {
                attached.complete = false;
            }
        }
        // Clock sources are the other object references this engine resolves;
        // every remaining record is retained for reporting and scan DRC, not
        // enforced, so its names are carried without resolution. A clock that
        // resolves somewhere other than a top-level input port is reported and
        // kept: clocks change no fault outcome, so refusing the set would say
        // more than the engine can back up.
        for (const db::ConstraintClock& clock : attached.clocks) {
            if (clock.source.empty()) {
                continue;
            }
            db::NetId net = db::kInvalidId;
            if (!resolve_net(database, clock.source, net)) {
                err << "gmax: clock source '" << clock.source
                    << "' does not resolve unambiguously\n";
                return ExitCode::Design;
            }
            if (database.flat().driver[net] != db::kPrimaryInput) {
                err << "gmax: clock source '" << clock.source << "' is not a top-level input\n";
            }
        }

        // A false path is retained, not enforced, so an endpoint that resolves
        // nowhere is reported and the set is kept whole. Clock endpoints were
        // checked against the declared names when the file was read; the rest
        // name a port, pin or net, which only the design can resolve.
        const auto report_unresolved = [&](const std::vector<std::string>& endpoints,
                                           const std::string_view option) {
            for (const std::string& endpoint : endpoints) {
                if (constraints.find_clock(endpoint) != nullptr) {
                    continue;
                }
                db::NetId net = db::kInvalidId;
                if (!resolve_net(database, endpoint, net)) {
                    err << "gmax: false path " << option << " '" << endpoint
                        << "' does not resolve to a port, pin or net\n";
                }
            }
        };
        for (const frontend::SdcFalsePath& path : constraints.false_paths) {
            report_unresolved(path.from, "-from");
            report_unresolved(path.through, "-through");
            report_unresolved(path.to, "-to");
        }

        database.constraints() = attached;
        domains = db::clock_domains(attached, database.flat(), database.strings());
        have_domains = true;
        const db::Status saved = database.save(output_option);
        if (!saved.ok()) {
            err << "gmax: cannot write '" << output_option << "': " << saved.message() << '\n';
            return ExitCode::Design;
        }
        out << "attached: " << output_option << '\n';
    }

    out << "constraints status: " << db::constraints_status_name(db::constraints_status(attached))
        << '\n';
    out << "constraints hash: " << report::hex32(db::constraints_hash(attached)) << '\n';
    if (have_domains) {
        // The declared clocks that actually clock a state-holding gate. The
        // report-only form has no netlist to count against, so it omits the
        // line rather than printing a zero it did not measure.
        out << "clock domains: " << domains.domains << " (" << domains.flops << " flops)\n";
    }
    return ExitCode::Success;
}

// WP-106: read a STIL 1.1 subset file or an SPF procedure file into the
// canonical pattern IR, report its counts and canonical hash, and write the IR
// JSON. A parse error names the line and column and writes no report.
ExitCode read_stil_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& stil_path = invocation.positionals[0];
    const std::string& report_path = invocation.positionals[1];

    std::ifstream file(stil_path, std::ios::binary);
    if (!file) {
        err << "gmax: cannot read STIL '" << stil_path << "'\n";
        return ExitCode::Design;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    const pattern::StilReadResult result = pattern::read_stil(buffer.str());
    if (!result.ok) {
        err << "gmax: " << stil_path << ':' << result.line << '.' << result.column << ": "
            << result.error << '\n';
        return ExitCode::Design;
    }
    const db::Status written = report::write_text(report_path, pattern::ir_json(result.ir));
    if (!written.ok()) {
        err << "gmax: cannot write pattern IR '" << report_path << "': " << written.message()
            << '\n';
        return ExitCode::Design;
    }
    out << "kind: " << pattern::document_kind_name(result.kind) << '\n';
    out << "signals: " << result.ir.signals.size() << '\n';
    out << "timing sets: " << result.ir.timing_sets.size() << '\n';
    out << "scan chains: " << result.ir.scan_chains.size() << '\n';
    out << "patterns: " << result.ir.patterns.size() << '\n';
    out << "pattern hash: " << report::hex32(pattern::canonical_hash(result.ir)) << '\n';
    return ExitCode::Success;
}

// WP-103: run the DRC rule set over a design database. The human table goes to
// stdout and the JSON report to the given path. An expired or malformed waiver
// file fails the run before any report is written (G1.2), with exit code 3; an
// unwaived Error finding also exits 3, and a clean or fully waived run exits 0.
ExitCode run_drc_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& design_path = invocation.positionals[0];
    const std::string& report_path = invocation.positionals[1];

    db::DesignDb database;
    const db::Status loaded = db::DesignDb::load(design_path, database);
    if (!loaded.ok()) {
        err << "gmax: cannot load design '" << design_path << "': " << loaded.message() << '\n';
        return ExitCode::Design;
    }

    const db::FlatNetlist& flat = database.flat();
    const db::StringTable& strings = database.strings();

    scan::ChainMap map;
    const scan::ChainMap* map_pointer = nullptr;
    if (const OptionValue* option = find_option(invocation, "scan-map")) {
        const scan::ChainMapReadResult read =
            scan::read_chain_map_file(option->value, flat, strings);
        if (!read.ok) {
            print_document_diagnostics(read.diagnostics, err);
            return ExitCode::Design;
        }
        map = read.map;
        map_pointer = &map;
    }

    std::vector<drc::Waiver> waivers;
    if (const OptionValue* option = find_option(invocation, "waivers")) {
        const drc::WaiverLoadResult result =
            drc::load_waivers_file(option->value, drc::utc_today());
        if (!result.ok) {
            for (const std::string& error : result.errors) {
                err << "gmax: " << option->value << ": " << error << '\n';
            }
            return ExitCode::Drc;
        }
        waivers = result.waivers;
    }

    const drc::Report drc_report = drc::run_drc(flat, strings, database.constraints(), map_pointer,
                                                &database.design(), waivers, drc::Options{});
    const db::Status written = report::write_text(report_path, drc::report_json(drc_report));
    if (!written.ok()) {
        err << "gmax: cannot write DRC report '" << report_path << "': " << written.message()
            << '\n';
        return ExitCode::Design;
    }
    out << drc::report_table(drc_report);
    return drc_report.errors == 0 ? ExitCode::Success : ExitCode::Drc;
}

std::vector<std::string> split_comma(const std::string& text) {
    std::vector<std::string> parts;
    std::size_t begin = 0;
    while (begin <= text.size()) {
        const std::size_t comma = text.find(',', begin);
        const std::size_t end = comma == std::string::npos ? text.size() : comma;
        if (end > begin) {
            parts.push_back(text.substr(begin, end - begin));
        }
        if (comma == std::string::npos) {
            break;
        }
        begin = comma + 1;
    }
    return parts;
}

bool load_library_set(const std::string& paths, frontend::Library& out, std::string& error) {
    out = frontend::Library{};
    for (const std::string& path : split_comma(paths)) {
        frontend::Library one;
        const db::Status status = frontend::read_library_file(path, one);
        if (!status.ok()) {
            error = "cannot read Liberty set '" + path + "': " + status.message();
            return false;
        }
        if (out.name.empty()) {
            out.name = one.name;
        }
        for (frontend::Cell& cell : one.cells) {
            if (out.find_cell(cell.name) != nullptr) {
                error = "Liberty cell '" + cell.name + "' appears in more than one library file";
                return false;
            }
            cell.index = static_cast<std::uint32_t>(out.cells.size());
            out.cells.push_back(std::move(cell));
        }
    }
    if (out.cells.empty()) {
        error = "the Liberty set has no cells";
        return false;
    }
    return true;
}

bool same_path(const std::string& a, const std::string& b) {
    if (a == b) {
        return true;
    }
    std::error_code error;
    return std::filesystem::exists(a, error) && std::filesystem::equivalent(a, b, error) && !error;
}

// WP-101/WP-102: scan replacement and chain stitching. The design input is a
// flattened .dfdb database or a Verilog netlist (Yosys is run when --top is
// given). The Liberty set, scan-cell mapping table and scan specification drive
// the pass; every output path is explicit and the input is never overwritten.
ExitCode insert_scan_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::vector<std::string>& positionals = invocation.positionals;
    const std::string& design_input = positionals[0];
    const std::string& library_paths = positionals[1];
    const std::string& mapping_path = positionals[2];
    const std::string& spec_path = positionals[3];
    const std::string& report_path = positionals[4];

    const OptionValue* design_option = find_option(invocation, "design");
    const OptionValue* map_option = find_option(invocation, "scan-map");
    const OptionValue* netlist_option = find_option(invocation, "netlist");
    const OptionValue* def_option = find_option(invocation, "def");
    if (design_option == nullptr || map_option == nullptr || netlist_option == nullptr ||
        def_option == nullptr) {
        err << "gmax: insert_scan needs --design, --scan-map, --netlist and --def output paths\n";
        return ExitCode::Usage;
    }
    const std::string& design_out = design_option->value;
    const std::string& map_out = map_option->value;
    const std::string& netlist_out = netlist_option->value;
    const std::string& def_out = def_option->value;
    if (same_path(design_input, design_out) || same_path(design_input, map_out) ||
        same_path(design_input, report_path) || same_path(design_input, netlist_out) ||
        same_path(design_input, def_out)) {
        err << "gmax: insert_scan never overwrites its input design\n";
        return ExitCode::Usage;
    }

    frontend::Library library;
    std::string library_error;
    if (!load_library_set(library_paths, library, library_error)) {
        err << "gmax: " << library_error << '\n';
        return ExitCode::Design;
    }

    const dft::ScanMappingReadResult mapping_result = dft::read_scan_mapping_file(mapping_path);
    if (!mapping_result.ok) {
        for (const std::string& message : mapping_result.errors) {
            err << "gmax: " << mapping_path << ": " << message << '\n';
        }
        return ExitCode::Design;
    }
    const dft::ScanSpecReadResult spec_result = dft::read_scan_spec_file(spec_path);
    if (!spec_result.ok) {
        for (const std::string& message : spec_result.errors) {
            err << "gmax: " << spec_path << ": " << message << '\n';
        }
        return ExitCode::Design;
    }

    db::DesignDb database;
    const bool is_dfdb = std::filesystem::path(design_input).extension() == ".dfdb";
    if (is_dfdb) {
        const db::Status loaded = db::DesignDb::load(design_input, database);
        if (!loaded.ok()) {
            err << "gmax: cannot load design '" << design_input << "': " << loaded.message()
                << '\n';
            return ExitCode::Design;
        }
    } else {
        const OptionValue* top_option = find_option(invocation, "top");
        if (top_option == nullptr || top_option->value.empty()) {
            err << "gmax: insert_scan on a Verilog netlist needs --top <module>\n";
            return ExitCode::Usage;
        }
        frontend::YosysOptions options;
        options.netlist = design_input;
        options.top = top_option->value;
        options.liberty_files = split_comma(library_paths);
        options.proc = true;
        const db::Status decomposed = frontend::decompose_library(library, options.library_design);
        if (!decomposed.ok()) {
            err << "gmax: cannot decompose the Liberty set: " << decomposed.message() << '\n';
            return ExitCode::Design;
        }
        const frontend::YosysResult result = frontend::elaborate_with_yosys(options);
        if (!result.ok) {
            print_diagnostics(result.diagnostics, err);
            return ExitCode::Design;
        }
        database.design() = result.design;
        const db::Status flattened = database.flatten();
        if (!flattened.ok()) {
            err << "gmax: cannot flatten the design: " << flattened.message() << '\n';
            return ExitCode::Design;
        }
    }

    if (const OptionValue* sdc_option = find_option(invocation, "sdc")) {
        const frontend::SdcResult sdc = frontend::read_sdc_file(sdc_option->value);
        if (!sdc.diagnostics.empty()) {
            print_diagnostics(sdc.diagnostics, err);
        }
        if (!sdc.ok) {
            return ExitCode::Design;
        }
        database.constraints() = frontend::to_constraints(sdc.constraints, sdc.diagnostics);
    }

    const dft::InsertResult result =
        dft::insert_scan(database, library, mapping_result.mapping, spec_result.spec);
    if (!result.ok) {
        for (const std::string& message : result.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }

    const db::Status saved = result.database.save(design_out);
    if (!saved.ok()) {
        err << "gmax: cannot write design '" << design_out << "': " << saved.message() << '\n';
        return ExitCode::Design;
    }
    const db::Status map_written = report::write_text(map_out, dft::scan_map_json(result));
    if (!map_written.ok()) {
        err << "gmax: cannot write scan map '" << map_out << "': " << map_written.message() << '\n';
        return ExitCode::Design;
    }
    const db::Status report_written =
        report::write_text(report_path, dft::scan_report_json(result.report));
    if (!report_written.ok()) {
        err << "gmax: cannot write scan report '" << report_path
            << "': " << report_written.message() << '\n';
        return ExitCode::Design;
    }
    const db::Status netlist_written =
        report::write_text(netlist_out, dft::scan_netlist_verilog(result));
    if (!netlist_written.ok()) {
        err << "gmax: cannot write scan netlist '" << netlist_out
            << "': " << netlist_written.message() << '\n';
        return ExitCode::Design;
    }
    const db::Status def_written = report::write_text(def_out, dft::scan_layout_def(result));
    if (!def_written.ok()) {
        err << "gmax: cannot write scan DEF '" << def_out << "': " << def_written.message() << '\n';
        return ExitCode::Design;
    }

    out << "scan style: " << result.report.scan_style << '\n';
    out << "scan enable: " << result.report.scan_enable << '\n';
    out << "flops: " << result.report.flops << '\n';
    out << "scan cells: " << result.report.scan_cells << " (mux_d " << result.report.mux_d_cells
        << ", dedicated " << result.report.dedicated_cells << ")\n";
    out << "chains: " << result.report.chain_count << " (length " << result.report.chain_length_min
        << ".." << result.report.chain_length_max << ", skew "
        << (result.report.achieved_skew * 100.0) << "%)\n";
    out << "lockups: " << result.report.lockups << '\n';
    out << "scan map hash: " << report::hex32(result.report.chain_map_hash) << '\n';
    out << "design: " << design_out << '\n';
    out << "scan map: " << map_out << '\n';
    out << "report: " << report_path << '\n';
    out << "netlist: " << netlist_out << '\n';
    out << "def: " << def_out << '\n';
    return ExitCode::Success;
}

bool load_march_argument(const std::string& argument, bist::MarchSequence& sequence,
                         std::ostream& err) {
    if (argument == "mats_plus") {
        sequence = bist::mats_plus();
        return true;
    }
    if (argument == "march_c_minus") {
        sequence = bist::march_c_minus();
        return true;
    }
    std::ifstream file(argument, std::ios::binary);
    if (!file) {
        err << "gmax: cannot read sequence '" << argument << "'\n";
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    if (file.bad()) {
        err << "gmax: cannot read sequence '" << argument << "'\n";
        return false;
    }
    const bist::SequenceParseResult parsed = bist::parse_sequence(text);
    if (!parsed.ok) {
        for (const std::string& message : parsed.errors) {
            err << "gmax: " << argument << ": " << message << '\n';
        }
        return false;
    }
    sequence = parsed.sequence;
    return true;
}

// WP-514: analyze injected defects against a macro's spares and write the BIRA
// repair report. Usage/configuration errors exit 1; input or unrepairable cases
// exit 2 and do not leave a report when the input was refused.
ExitCode analyze_repair_handler(const Invocation& invocation, std::ostream& out,
                                std::ostream& err) {
    const std::string& macro_path = invocation.positionals[0];
    const std::string& defect_path = invocation.positionals[1];
    const std::string& report_path = invocation.positionals[2];
    const bist::MacroIntakeResult macro = bist::read_macro_file(macro_path);
    if (!macro.ok) {
        for (const std::string& message : macro.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    const bist::DefectParseResult defects = bist::read_defects_file(defect_path);
    if (!defects.ok) {
        for (const std::string& message : defects.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    bist::RepairConfig config;
    if (const OptionValue* option = find_option(invocation, "rows")) {
        std::uint64_t value = 0;
        if (!parse_u64(option->value, value) || value > 16) {
            err << "gmax: invalid --rows '" << option->value << "', expected 0..16\n";
            return ExitCode::Usage;
        }
        config.redundant_rows = static_cast<std::uint32_t>(value);
    }
    if (const OptionValue* option = find_option(invocation, "columns")) {
        std::uint64_t value = 0;
        if (!parse_u64(option->value, value) || value > 16) {
            err << "gmax: invalid --columns '" << option->value << "', expected 0..16\n";
            return ExitCode::Usage;
        }
        config.redundant_columns = static_cast<std::uint32_t>(value);
    }
    if (const OptionValue* option = find_option(invocation, "fuse-word-bits")) {
        std::uint64_t value = 0;
        if (!parse_u64(option->value, value) || value < 1 || value > 63) {
            err << "gmax: invalid --fuse-word-bits '" << option->value << "', expected 1..63\n";
            return ExitCode::Usage;
        }
        config.fuse_word_bits = static_cast<std::uint32_t>(value);
    }
    const bist::RepairPlan plan = bist::analyze_repair(macro.macro.shape, defects.defects, config);
    if (!plan.ok) {
        err << "gmax: " << plan.error << '\n';
        return ExitCode::Design;
    }
    const std::string report_text = bist::repair_report_json(macro.macro.name, macro.macro.shape,
                                                             defects.defects, plan, config);
    const db::Status written = report::write_text(report_path, report_text);
    if (!written.ok()) {
        err << "gmax: cannot write repair report '" << report_path << "': " << written.message()
            << '\n';
        return ExitCode::Design;
    }
    out << "macro: " << macro.macro.name << '\n'
        << "repair: " << (plan.repairable ? "repairable" : "unrepairable") << '\n'
        << "repair: rows " << plan.repaired_rows.size() << " columns "
        << plan.repaired_columns.size() << '\n';
    if (plan.has_fuse) {
        std::ostringstream fuse;
        fuse << std::hex << std::setw(8) << std::setfill('0') << plan.fuse_signature;
        out << "repair: fuse bits " << plan.fuse_bit_count << " words " << plan.fuse_words.size()
            << " signature " << fuse.str() << '\n';
    }
    out << "report: " << report_path << '\n';
    return plan.repairable ? ExitCode::Success : ExitCode::Design;
}

// WP-515: integrate one muxed BIST controller over every SRAM instance, run
// the BIST mode DRC, and insert the collars and shared controller into the
// design database. The output RTL includes the shared controller and the
// collars; the report carries the instance map, DRC issues and insertion
// counts. The input database is updated in place unless --output-design names a
// different output database.
ExitCode insert_bist_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& design_path = invocation.positionals[0];
    const std::string& rtl_path = invocation.positionals[1];
    const std::string& report_path = invocation.positionals[2];
    std::string design_out = design_path;
    if (const OptionValue* option = find_option(invocation, "output-design")) {
        if (option->value.empty()) {
            err << "gmax: --output-design path must not be empty\n";
            return ExitCode::Usage;
        }
        design_out = option->value;
    }
    db::DesignDb database;
    const db::Status loaded = db::DesignDb::load(design_path, database);
    if (!loaded.ok()) {
        err << "gmax: cannot load design '" << design_path << "': " << loaded.message() << '\n';
        return ExitCode::Design;
    }
    bist::DesignBistOptions options;
    if (const OptionValue* option = find_option(invocation, "sequence")) {
        if (!load_march_argument(option->value, options.sequence, err)) {
            return ExitCode::Design;
        }
    }
    if (const OptionValue* option = find_option(invocation, "module-name")) {
        options.module_name = option->value;
    }
    if (const OptionValue* option = find_option(invocation, "controller-module")) {
        options.controller_module = option->value;
    }
    if (const OptionValue* option = find_option(invocation, "pipeline-stages")) {
        std::uint64_t value = 0;
        if (!parse_u64(option->value, value) || value > bist::kMaxWrapperPipelineStages) {
            err << "gmax: invalid --pipeline-stages '" << option->value << "', expected 0.."
                << bist::kMaxWrapperPipelineStages << '\n';
            return ExitCode::Usage;
        }
        options.pipeline_stages = static_cast<std::uint32_t>(value);
    }
    const bist::BistNetlistInsertResult inserted = bist::insert_bist_netlist(database, options);
    if (!inserted.ok) {
        for (const std::string& message : inserted.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    const bist::DesignBistRtl& rtl = inserted.rtl;
    const db::Status saved = inserted.database.save(design_out);
    if (!saved.ok()) {
        err << "gmax: cannot write BIST design '" << design_out << "': " << saved.message() << '\n';
        return ExitCode::Design;
    }
    const std::string report_text = bist::design_bist_report_json(rtl, inserted.database);
    const db::Status rtl_written = report::write_text(rtl_path, rtl.text);
    if (!rtl_written.ok()) {
        err << "gmax: cannot write BIST RTL '" << rtl_path << "': " << rtl_written.message()
            << '\n';
        return ExitCode::Design;
    }
    const db::Status report_written = report::write_text(report_path, report_text);
    if (!report_written.ok()) {
        err << "gmax: cannot write BIST report '" << report_path
            << "': " << report_written.message() << '\n';
        return ExitCode::Design;
    }
    out << "bist: sequence " << options.sequence.name << '\n'
        << "bist: instances " << rtl.plan.instances.size() << '\n'
        << "bist: max shape " << rtl.plan.max_address_bits << " address bits x "
        << rtl.plan.max_data_bits << " data bits\n"
        << "bist: select bits " << rtl.plan.select_bits << '\n'
        << "bist: drc " << (rtl.drc.clean() ? "clean" : "failed") << " (errors " << rtl.drc.errors
        << ", warnings " << rtl.drc.warnings << ")\n"
        << "bist: netlist controller " << options.controller_module << " instances "
        << inserted.controller_instances << " collars " << inserted.collar_instances
        << " inserted gates " << inserted.inserted_gates << '\n'
        << "bist: netlist controller implementation primitive gates "
           "(bus port widths stored in design metadata)\n"
        << "bist: design written to " << design_out << '\n'
        << "bist: controller " << options.controller_module << " written to " << rtl_path << '\n'
        << "report: written to " << report_path << '\n';
    return ExitCode::Success;
}

// WP-516: run defect-injected verification over every SRAM instance, report
// memory coverage as its own pool, and export the BIST-mode ATE vectors.
ExitCode verify_bist_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& design_path = invocation.positionals[0];
    const std::string& report_directory = invocation.positionals[1];
    db::DesignDb database;
    const db::Status loaded = db::DesignDb::load(design_path, database);
    if (!loaded.ok()) {
        err << "gmax: cannot load design '" << design_path << "': " << loaded.message() << '\n';
        return ExitCode::Design;
    }
    bist::BistVerificationOptions options;
    if (const OptionValue* option = find_option(invocation, "sequence")) {
        if (!load_march_argument(option->value, options.sequence, err)) {
            return ExitCode::Design;
        }
    }
    if (const OptionValue* option = find_option(invocation, "target")) {
        char* end = nullptr;
        const double target = std::strtod(option->value.c_str(), &end);
        if (end == option->value.c_str() || *end != '\0' || !(target > 0.0) || target > 1.0) {
            err << "gmax: invalid --target '" << option->value << "', expected 0..1\n";
            return ExitCode::Usage;
        }
        options.coverage_target = target;
    }
    const bist::DesignBistPlan plan = bist::plan_design_bist(database, options.sequence);
    const bist::BistVerificationReport report = bist::verify_bist_design(plan, options);
    if (!report.ok) {
        for (const std::string& message : report.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    std::error_code dir_error;
    std::filesystem::create_directories(report_directory, dir_error);
    if (dir_error || !std::filesystem::is_directory(report_directory)) {
        err << "gmax: cannot create report directory '" << report_directory << "'\n";
        return ExitCode::Design;
    }
    const std::filesystem::path directory(report_directory);
    const auto write_file = [&](const std::string& name, const std::string& text) {
        const db::Status written = report::write_text((directory / name).string(), text);
        if (!written.ok()) {
            err << "gmax: cannot write '" << (directory / name).string()
                << "': " << written.message() << '\n';
            return false;
        }
        return true;
    };
    if (!write_file("bist_verification.json", bist::bist_verification_report_json(report)) ||
        !write_file("bist_vectors.stil", pattern::write_stil(report.vectors)) ||
        !write_file("bist_vectors.wgl", pattern::write_wgl(report.vectors)) ||
        !write_file("bist_vectors.tester", pattern::write_tester_cycles(report.vectors))) {
        return ExitCode::Design;
    }
    std::ostringstream coverage;
    coverage << std::fixed << std::setprecision(2) << (report.memory_coverage * 100.0) << '%';
    out << "bist: sequence " << report.sequence << '\n'
        << "bist: instances " << report.instances.size() << '\n'
        << "bist: memory cells " << report.memory_cells << '\n'
        << "bist: memory coverage " << report.detected << "/" << report.injected << " = "
        << coverage.str() << '\n'
        << "bist: coverage " << (report.coverage_met ? "met" : "below target") << '\n'
        << "bist: ate vectors " << report.vectors.patterns.size() << " hash "
        << report::hex32(report.vector_hash) << '\n'
        << "bist: warning closure " << (report.warning_closure ? "clean" : "open") << '\n'
        << "report: " << report_directory << '\n';
    return (report.ok && report.coverage_met) ? ExitCode::Success : ExitCode::Design;
}

// WP-513: run a March sequence over the built-in array memory model and write
// the generated BIST controller RTL. The sequence argument is either a built-in
// name (`mats_plus` or `march_c_minus`) or the path of a programmable sequence
// file. The CLI bounds the model to a small memory: 1..16 address bits and
// 1..64 data bits, default 4 x 8.
ExitCode run_bist_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& sequence_arg = invocation.positionals[0];
    const std::string& rtl_path = invocation.positionals[1];

    std::uint64_t address_bits = 4;
    std::uint64_t data_bits = 8;
    std::string module_name = "sram_bist_controller";
    if (const OptionValue* option = find_option(invocation, "address-bits")) {
        if (!parse_u64(option->value, address_bits) || address_bits < 1 || address_bits > 24) {
            err << "gmax: invalid --address-bits '" << option->value << "', expected 1..24\n";
            return ExitCode::Usage;
        }
    }
    if (const OptionValue* option = find_option(invocation, "data-bits")) {
        if (!parse_u64(option->value, data_bits) || data_bits < 1 || data_bits > 256) {
            err << "gmax: invalid --data-bits '" << option->value << "', expected 1..256\n";
            return ExitCode::Usage;
        }
    }
    if (const OptionValue* option = find_option(invocation, "module-name")) {
        module_name = option->value;
    }

    bist::MarchSequence sequence;
    if (sequence_arg == "mats_plus") {
        sequence = bist::mats_plus();
    } else if (sequence_arg == "march_c_minus") {
        sequence = bist::march_c_minus();
    } else {
        std::ifstream file(sequence_arg, std::ios::binary);
        if (!file) {
            err << "gmax: cannot read sequence '" << sequence_arg << "'\n";
            return ExitCode::Design;
        }
        const std::string text((std::istreambuf_iterator<char>(file)),
                               std::istreambuf_iterator<char>());
        if (file.bad()) {
            err << "gmax: cannot read sequence '" << sequence_arg << "'\n";
            return ExitCode::Design;
        }
        const bist::SequenceParseResult parsed = bist::parse_sequence(text);
        if (!parsed.ok) {
            for (const std::string& message : parsed.errors) {
                err << "gmax: " << sequence_arg << ": " << message << '\n';
            }
            return ExitCode::Design;
        }
        sequence = parsed.sequence;
    }

    const bist::MemoryShape shape{static_cast<std::uint32_t>(address_bits),
                                  static_cast<std::uint32_t>(data_bits)};
    bist::ControllerOptions options;
    options.module_name = module_name;
    const bist::ControllerRtl rtl = bist::generate_controller(sequence, shape, options);
    if (!rtl.ok) {
        for (const std::string& message : rtl.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Usage;
    }

    bist::ArrayMemory memory(shape);
    const bist::MarchResult result = bist::run_march(sequence, shape, memory);
    if (!result.ok) {
        err << "gmax: " << result.error << '\n';
        return ExitCode::Design;
    }

    const db::Status written = report::write_text(rtl_path, rtl.text);
    if (!written.ok()) {
        err << "gmax: cannot write controller RTL '" << rtl_path << "': " << written.message()
            << '\n';
        return ExitCode::Design;
    }

    out << "bist: sequence " << sequence.name << '\n'
        << "bist: memory " << shape.address_bits << " address bits x " << shape.data_bits
        << " data bits\n"
        << "bist: operations " << result.operations << '\n'
        << "bist: reads " << result.read_operations << '\n'
        << "bist: read path synchronous\n"
        << "bist: signature " << report::hex32(result.signature) << '\n'
        << "bist: " << (result.passed ? "pass" : "fail") << '\n'
        << "bist: controller " << module_name << " written to " << rtl_path << '\n';
    return result.passed ? ExitCode::Success : ExitCode::Design;
}

// WP-512: write the collar wrapper RTL for one SRAM macro and its per-macro
// gate-count report. The shape bounds match run_bist: 1..16 address bits and
// 1..64 data bits, default 4 x 8. Pipeline stages are 0..4, default 0.
// `--macro` reads the shape and name through the WP-511 SRAM intake instead of
// the shape options; the two forms cannot be combined.
ExitCode write_collar_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& rtl_path = invocation.positionals[0];
    const std::string& report_path = invocation.positionals[1];

    const OptionValue* macro_option = find_option(invocation, "macro");
    const OptionValue* address_option = find_option(invocation, "address-bits");
    const OptionValue* data_option = find_option(invocation, "data-bits");
    if (macro_option != nullptr && (address_option != nullptr || data_option != nullptr)) {
        err << "gmax: --macro cannot be combined with --address-bits or --data-bits\n";
        return ExitCode::Usage;
    }

    std::uint64_t address_bits = 4;
    std::uint64_t data_bits = 8;
    std::uint64_t pipeline_stages = 0;
    bist::MemoryShape shape;
    std::string macro_name;
    if (macro_option != nullptr) {
        const bist::MacroIntakeResult intake = bist::read_macro_file(macro_option->value);
        if (!intake.ok) {
            for (const std::string& message : intake.errors) {
                err << "gmax: " << message << '\n';
            }
            return ExitCode::Design;
        }
        shape = intake.macro.shape;
        macro_name = intake.macro.name;
        if (!shape.valid()) {
            err << "gmax: macro '" << macro_name << "' shape " << shape.address_bits << " x "
                << shape.data_bits
                << " is outside the write_collar bounds (address bits 1..24, data bits 1..256)\n";
            return ExitCode::Usage;
        }
    } else {
        if (address_option != nullptr) {
            if (!parse_u64(address_option->value, address_bits) || address_bits < 1 ||
                address_bits > 24) {
                err << "gmax: invalid --address-bits '" << address_option->value
                    << "', expected 1..24\n";
                return ExitCode::Usage;
            }
        }
        if (data_option != nullptr) {
            if (!parse_u64(data_option->value, data_bits) || data_bits < 1 || data_bits > 256) {
                err << "gmax: invalid --data-bits '" << data_option->value
                    << "', expected 1..256\n";
                return ExitCode::Usage;
            }
        }
        shape = {static_cast<std::uint32_t>(address_bits), static_cast<std::uint32_t>(data_bits)};
    }
    bist::WrapperOptions options;
    if (const OptionValue* option = find_option(invocation, "pipeline-stages")) {
        if (!parse_u64(option->value, pipeline_stages) ||
            pipeline_stages > bist::kMaxWrapperPipelineStages) {
            err << "gmax: invalid --pipeline-stages '" << option->value << "', expected 0.."
                << bist::kMaxWrapperPipelineStages << '\n';
            return ExitCode::Usage;
        }
    }
    if (const OptionValue* option = find_option(invocation, "module-name")) {
        options.module_name = option->value;
    }
    if (const OptionValue* option = find_option(invocation, "controller-module")) {
        options.controller_module = option->value;
    }
    options.pipeline_stages = static_cast<std::uint32_t>(pipeline_stages);

    const bist::WrapperRtl wrapper = bist::generate_wrapper(shape, options);
    if (!wrapper.ok) {
        for (const std::string& message : wrapper.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Usage;
    }
    const bist::CollarGateCount gates = bist::collar_gate_count(shape, options.pipeline_stages);
    const std::string report_text = bist::collar_gate_report(gates);

    const db::Status rtl_written = report::write_text(rtl_path, wrapper.text);
    if (!rtl_written.ok()) {
        err << "gmax: cannot write collar RTL '" << rtl_path << "': " << rtl_written.message()
            << '\n';
        return ExitCode::Design;
    }
    const db::Status report_written = report::write_text(report_path, report_text);
    if (!report_written.ok()) {
        err << "gmax: cannot write collar report '" << report_path
            << "': " << report_written.message() << '\n';
        return ExitCode::Design;
    }

    if (macro_option != nullptr) {
        out << "macro: " << macro_name << '\n';
    }
    out << report_text << "wrapper: " << options.module_name << " written to " << rtl_path << '\n'
        << "report: written to " << report_path << '\n';
    return ExitCode::Success;
}

// WP-511: read one SRAM macro metadata document. With --design and --output it
// attaches the metadata to the design database, replacing the macro module's
// BLACKBOX gates with MEMORY gates. Report-only is the default; attachment never
// overwrites its input database.
ExitCode read_macro_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& macro_path = invocation.positionals[0];
    const bist::MacroIntakeResult intake = bist::read_macro_file(macro_path);
    if (!intake.ok) {
        for (const std::string& message : intake.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    const bist::SramMacro& macro = intake.macro;
    out << "macro: " << macro.name << '\n';
    out << "shape: " << macro.shape.address_bits << " address bits x " << macro.shape.data_bits
        << " data bits\n";
    out << "pins: " << macro.pins.clock << ' ' << macro.pins.enable << ' '
        << macro.pins.write_enable << ' ' << macro.pins.address << ' ' << macro.pins.write_data
        << ' ' << macro.pins.read_data << '\n';

    const OptionValue* design_option = find_option(invocation, "design");
    const OptionValue* output_option = find_option(invocation, "output");
    if ((design_option == nullptr) != (output_option == nullptr)) {
        err << "gmax: read_macro needs --design and --output together\n";
        return ExitCode::Usage;
    }
    if (design_option == nullptr) {
        return ExitCode::Success;
    }

    std::error_code equivalent_error;
    if (design_option->value == output_option->value ||
        (std::filesystem::exists(design_option->value, equivalent_error) &&
         std::filesystem::equivalent(design_option->value, output_option->value,
                                     equivalent_error))) {
        err << "gmax: --output must differ from --design; read_macro never overwrites its "
               "input database\n";
        return ExitCode::Usage;
    }

    db::DesignDb database;
    const db::Status loaded = db::DesignDb::load(design_option->value, database);
    if (!loaded.ok()) {
        err << "gmax: cannot load design '" << design_option->value << "': " << loaded.message()
            << '\n';
        return ExitCode::Design;
    }
    const bist::MemoryAttachResult attached = bist::attach_memory(database, macro);
    if (!attached.ok) {
        for (const std::string& message : attached.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    const db::Status saved = database.save(output_option->value);
    if (!saved.ok()) {
        err << "gmax: cannot write design '" << output_option->value << "': " << saved.message()
            << '\n';
        return ExitCode::Design;
    }
    out << "instances: " << attached.instances << '\n';
    out << "memory gates: " << attached.gates << '\n';
    out << "wrote '" << output_option->value << "'\n";
    return ExitCode::Success;
}

ExitCode run_transition_atpg_handler(const Invocation& invocation, std::ostream& out,
                                     std::ostream& err) {
    const std::vector<std::string>& positionals = invocation.positionals;
    const std::string& design_path = positionals[0];
    const bool write_reports = positionals.size() > 1;
    const std::string report_directory = write_reports ? positionals[1] : std::string();

    atpg::LaunchMode mode = atpg::LaunchMode::Loc;
    std::string clock_name;
    double period = 10.0;
    std::size_t max_conflicts = 1000000;
    std::uint64_t max_time_ms = 0;
    std::size_t threads = 0;
    std::string threads_error;
    if (!parse_threads(invocation, threads, threads_error)) {
        err << "gmax: " << threads_error << "\n";
        return ExitCode::Usage;
    }
    if (threads == 0) {
        threads = std::thread::hardware_concurrency();
        if (threads == 0) {
            threads = 1;
        }
        threads = std::min(threads, kMaxThreads);
    }
    if (const OptionValue* option = find_option(invocation, "mode")) {
        if (option->value == "loc") {
            mode = atpg::LaunchMode::Loc;
        } else if (option->value == "los") {
            mode = atpg::LaunchMode::Los;
        } else {
            err << "gmax: invalid --mode '" << option->value << "', expected loc or los\n";
            return ExitCode::Usage;
        }
    }
    if (const OptionValue* option = find_option(invocation, "clock")) {
        clock_name = option->value;
    }
    if (const OptionValue* option = find_option(invocation, "period")) {
        char* end = nullptr;
        period = std::strtod(option->value.c_str(), &end);
        if (end == option->value.c_str() || *end != '\0' || !(period > 0.0)) {
            err << "gmax: invalid --period '" << option->value << "'\n";
            return ExitCode::Usage;
        }
    }
    if (const OptionValue* option = find_option(invocation, "max-conflicts")) {
        std::uint64_t value = 0;
        if (!parse_u64(option->value, value) ||
            value > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
            err << "gmax: invalid --max-conflicts '" << option->value << "'\n";
            return ExitCode::Usage;
        }
        max_conflicts = static_cast<std::size_t>(value);
    }
    if (const OptionValue* option = find_option(invocation, "max-time-ms")) {
        if (!parse_u64(option->value, max_time_ms)) {
            err << "gmax: invalid --max-time-ms '" << option->value << "'\n";
            return ExitCode::Usage;
        }
    }

    db::DesignDb database;
    const db::Status loaded = db::DesignDb::load(design_path, database);
    if (!loaded.ok()) {
        err << "gmax: cannot load design '" << design_path << "': " << loaded.message() << "\n";
        return ExitCode::Design;
    }
    const db::ConstraintsStatus constraints_status = db::constraints_status(database.constraints());
    if (constraints_status == db::ConstraintsStatus::Incomplete) {
        err << "gmax: design constraints are incomplete; refusing to grade\n";
        return ExitCode::Design;
    }
    std::vector<db::CaseAssignment> case_assignments;
    if (constraints_status == db::ConstraintsStatus::Complete) {
        const std::string resolve_error = resolve_case_assignments(database, case_assignments);
        if (!resolve_error.empty()) {
            err << "gmax: " << resolve_error << '\n';
            return ExitCode::Design;
        }
    }
    if (clock_name.empty()) {
        clock_name = database.constraints().clocks.empty()
                         ? std::string("clk")
                         : database.constraints().clocks.front().name;
        if (!database.constraints().clocks.empty() &&
            database.constraints().clocks.front().period > 0.0) {
            period = database.constraints().clocks.front().period;
        }
    }
    const atpg::LaunchCapture procedure = atpg::make_launch_capture(mode, clock_name, "", period);

    std::string primary_output_error;
    std::vector<db::NetId> observables = primary_outputs(database, primary_output_error);
    if (!primary_output_error.empty()) {
        err << "gmax: " << primary_output_error << "\n";
        return ExitCode::Design;
    }
    const atpg::MemoryCut memory_cut = atpg::find_memory_cut(database.flat(), database.memories());
    for (const db::NetId net : memory_cut.pin_observables) {
        observables.push_back(net);
    }
    std::vector<db::NetId> ppi_nets = memory_cut.read_data;
    {
        const scan::ChainMap chain_map = scan::derive_chain_map(database.flat());
        scan::ScanView view;
        if (scan::build_scan_view(chain_map, database.flat(), view).ok()) {
            for (const scan::ScanCellView& cell : view.cells) {
                ppi_nets.push_back(cell.q_net);
                observables.push_back(cell.d_net);
            }
        }
    }

    // Transition faults are built from every logic site in the flattened
    // netlist, not from the collapsed stuck-at list. Each site contributes one
    // slow-to-rise and one slow-to-fall fault.
    const std::vector<atpg::TransitionFault> transition_faults =
        atpg::transition_faults(database.flat());

    std::size_t detected = 0;
    std::size_t untestable = 0;
    std::size_t aborted = 0;
    std::vector<pattern::IrPattern> patterns;
    pattern::PatternIr ir;
    ir.pin_map = std::string(pattern::kPinMapVersion);
    std::string top_error;
    const std::vector<db::NetId> inputs = primary_inputs(database, top_error);
    if (!top_error.empty()) {
        err << "gmax: " << top_error << "\n";
        return ExitCode::Design;
    }
    const db::Module* top = db::find_module(database.design(), database.design().top);
    // The transition patterns drive the design inputs and the cut-point
    // pseudo-inputs (memory read data and scan-cell Q) they depend on. The
    // export records both as input signals so the vectors can be simulated
    // without consulting ATPG state.
    std::vector<db::NetId> drive_nets;
    std::vector<std::string> signal_names;
    const auto add_input_signal = [&](const db::NetId net) {
        if (net >= database.flat().net_count()) {
            return;
        }
        const std::string name = net_name(database, net);
        if (std::find(signal_names.begin(), signal_names.end(), name) != signal_names.end()) {
            return;
        }
        ir.signals.push_back({name, pattern::SignalDirection::Input, name});
        signal_names.push_back(name);
        drive_nets.push_back(net);
    };
    for (const db::NetId net : inputs) {
        add_input_signal(net);
    }
    for (const db::NetId net : ppi_nets) {
        add_input_signal(net);
    }
    std::vector<db::NetId> output_nets;
    if (top != nullptr) {
        for (const std::string& name : top->outputs) {
            ir.signals.push_back({name, pattern::SignalDirection::Output, name});
            db::NetId output_net = db::kInvalidId;
            for (db::NetId net = 0; net < database.flat().net_count(); ++net) {
                if (net_name(database, net) == name) {
                    output_net = net;
                    break;
                }
            }
            output_nets.push_back(output_net);
        }
    }
    pattern::TimingSet launch_timing;
    launch_timing.name = "wft_launch";
    launch_timing.period = procedure.period;
    launch_timing.rise = procedure.launch_edge;
    launch_timing.fall = procedure.launch_edge;
    launch_timing.strobe = procedure.launch_edge;
    launch_timing.clocks = {procedure.launch_clock};
    pattern::TimingSet capture_timing;
    capture_timing.name = "wft_capture";
    capture_timing.period = procedure.period;
    capture_timing.rise = procedure.capture_edge;
    capture_timing.fall = procedure.capture_edge;
    capture_timing.strobe = procedure.capture_edge;
    capture_timing.clocks = {procedure.capture_clock};
    ir.timing_sets = {launch_timing, capture_timing};

    std::ostringstream json;
    json << "{\"schema\":\"gmax-transition-1\",\"design\":" << json_quote(database.design().top)
         << ",\"mode\":\"" << atpg::launch_mode_name(procedure.mode)
         << "\",\"launch_clock\":" << json_quote(procedure.launch_clock)
         << ",\"capture_clock\":" << json_quote(procedure.capture_clock)
         << ",\"period\":" << procedure.period << ",\"launch_edge\":" << procedure.launch_edge
         << ",\"capture_edge\":" << procedure.capture_edge << ",\"faults\":[";

    // Each transition fault owns a fresh deterministic SAT miter. Grade faults
    // across worker threads, store each result at its fault index, then build
    // patterns and reports in the original order.
    std::vector<atpg::TransitionResult> transition_results(transition_faults.size());
    const std::size_t worker_count =
        transition_faults.empty() ? 1 : std::min(threads, transition_faults.size());
    std::atomic<std::size_t> next_fault{0};
    const auto grade_worker = [&]() {
        for (;;) {
            const std::size_t index = next_fault.fetch_add(1);
            if (index >= transition_faults.size()) {
                return;
            }
            transition_results[index] = atpg::run_transition(
                database.flat(), transition_faults[index], observables, procedure, max_conflicts,
                max_time_ms, case_assignments, ppi_nets);
        }
    };
    if (worker_count == 1) {
        grade_worker();
    } else {
        std::vector<std::thread> workers;
        workers.reserve(worker_count - 1);
        for (std::size_t worker = 1; worker < worker_count; ++worker) {
            workers.emplace_back(grade_worker);
        }
        grade_worker();
        for (std::thread& worker : workers) {
            worker.join();
        }
    }

    for (std::size_t index = 0; index < transition_faults.size(); ++index) {
        const atpg::TransitionFault& transition = transition_faults[index];
        const db::NetId fault_net = transition.net;
        const bool stuck_one = transition.kind == atpg::TransitionKind::SlowToFall;
        const atpg::TransitionResult& result = transition_results[index];
        const bool ok = result.status == atpg::TransitionStatus::Detected;
        if (ok) {
            ++detected;
        } else if (result.status == atpg::TransitionStatus::Untestable) {
            ++untestable;
        } else {
            ++aborted;
        }
        out << "fault " << fault_net << ' ' << (stuck_one ? '1' : '0') << " "
            << atpg::transition_kind_name(transition.kind) << ": "
            << atpg::transition_status_name(result.status) << '\n';
        if (index != 0) {
            json << ',';
        }
        json << "{\"net\":" << fault_net
             << ",\"name\":" << json_quote(net_name(database, fault_net)) << ",\"kind\":\""
             << atpg::transition_kind_name(transition.kind) << "\",\"status\":\""
             << atpg::transition_status_name(result.status) << "\"}";
        if (ok) {
            const std::string name = net_name(database, fault_net);
            pattern::IrPattern item;
            item.id = static_cast<std::uint32_t>(index);
            item.detects.push_back({name, static_cast<std::uint8_t>(stuck_one ? 1 : 0)});
            item.coverage = 1;
            pattern::Cycle launch_cycle;
            launch_cycle.timing_set = launch_timing.name;
            launch_cycle.group = 0;
            pattern::Cycle capture_cycle;
            capture_cycle.timing_set = capture_timing.name;
            capture_cycle.group = 0;
            const std::size_t width = ir.signals.size();
            launch_cycle.drive.assign(width, sim::Logic4::X);
            launch_cycle.expected.assign(width, sim::Logic4::X);
            launch_cycle.compare.assign(width, 0);
            launch_cycle.mask.assign(width, 0);
            launch_cycle.high_z.assign(width, 0);
            capture_cycle = launch_cycle;
            for (std::size_t signal_index = 0; signal_index < drive_nets.size(); ++signal_index) {
                const db::NetId net = drive_nets[signal_index];
                if (net < result.launch_values.size()) {
                    launch_cycle.drive[signal_index] = result.launch_values[net];
                }
                if (net < result.capture_values.size()) {
                    capture_cycle.drive[signal_index] = result.capture_values[net];
                }
            }
            for (std::size_t output_index = 0; output_index < output_nets.size(); ++output_index) {
                const std::size_t signal_index = drive_nets.size() + output_index;
                const db::NetId output_net = output_nets[output_index];
                capture_cycle.compare[signal_index] = 1;
                if (output_net < result.capture_values.size()) {
                    capture_cycle.expected[signal_index] = result.capture_values[output_net];
                }
            }
            item.cycles = {launch_cycle, capture_cycle};
            ir.patterns.push_back(std::move(item));
        }
    }
    // Independent fault simulation over the exported two-cycle patterns. The
    // report is derived from the pattern vectors, not from ATPG outcomes.
    std::vector<sim::TransitionFaultSpec> fault_specs;
    fault_specs.reserve(transition_faults.size());
    for (const atpg::TransitionFault& fault : transition_faults) {
        fault_specs.push_back(
            sim::TransitionFaultSpec{fault.net, fault.kind == atpg::TransitionKind::SlowToFall});
    }
    sim::FaultSimulationReport faultsim = sim::simulate_transition_patterns(
        database.flat(), database.strings(), observables, ir, fault_specs);
    faultsim.design = database.design().top;

    const double percent = transition_faults.empty()
                               ? 0.0
                               : (100.0 * static_cast<double>(detected)) /
                                     static_cast<double>(transition_faults.size());
    json << "],\"counts\":{\"total\":" << transition_faults.size() << ",\"detected\":" << detected
         << ",\"untestable\":" << untestable << ",\"aborted\":" << aborted
         << "},\"coverage\":{\"detected\":" << detected
         << ",\"denominator\":" << transition_faults.size() << ",\"percent\":" << percent
         << "},\"uncovered\":[";
    for (std::size_t index = 0; index < faultsim.uncovered.size(); ++index) {
        if (index != 0) {
            json << ',';
        }
        const sim::UncoveredFault& entry = faultsim.uncovered[index];
        json << "{\"net\":" << entry.net << ",\"name\":" << json_quote(entry.name)
             << ",\"stuck\":" << (entry.stuck_one ? 1 : 0)
             << ",\"reason\":" << json_quote(entry.reason) << ",\"kind\":" << json_quote(entry.kind)
             << '}';
    }
    json << "]}";

    out << "mode: " << atpg::launch_mode_name(procedure.mode) << '\n';
    out << "launch clock: " << procedure.launch_clock << " edge " << procedure.launch_edge << '\n';
    out << "capture clock: " << procedure.capture_clock << " edge " << procedure.capture_edge
        << '\n';
    out << "transition faults: " << transition_faults.size() << '\n';
    out << "detected: " << detected << '\n';
    out << "untestable: " << untestable << '\n';
    out << "aborted: " << aborted << '\n';
    out << "transition coverage: " << detected << '/' << transition_faults.size() << '\n';
    out << "transition coverage percent: " << percent << '\n';
    out << "fault simulation detected: " << faultsim.detected_faults << '/' << faultsim.total_faults
        << '\n';
    out << "fault simulation uncovered: " << faultsim.uncovered.size() << '\n';

    if (write_reports) {
        std::error_code directory_error;
        std::filesystem::create_directories(report_directory, directory_error);
        if (directory_error || !std::filesystem::is_directory(report_directory, directory_error)) {
            err << "gmax: cannot use report directory '" << report_directory << "'\n";
            return ExitCode::Design;
        }
        const auto write = [&](const std::string& name, const std::string& text) -> bool {
            const db::Status written =
                report::write_text((std::filesystem::path(report_directory) / name).string(), text);
            if (!written.ok()) {
                err << "gmax: cannot write '" << name << "': " << written.message() << '\n';
                return false;
            }
            return true;
        };
        if (!write("transition.json", json.str()) ||
            !write("patterns.stil", pattern::write_stil(ir)) ||
            !write("patterns.wgl", pattern::write_wgl(ir, {database.design().top})) ||
            !write("patterns.tester", pattern::write_tester_cycles(ir)) ||
            !write("faultsim.json", sim::fault_simulation_json(faultsim)) ||
            !write("uncovered.txt", sim::uncovered_faults_text(faultsim))) {
            return ExitCode::Design;
        }
        out << "transition report: '"
            << (std::filesystem::path(report_directory) / "transition.json").generic_string()
            << "'\n";
        out << "pattern STIL: '"
            << (std::filesystem::path(report_directory) / "patterns.stil").generic_string()
            << "'\n";
        out << "pattern WGL: '"
            << (std::filesystem::path(report_directory) / "patterns.wgl").generic_string() << "'\n";
        out << "tester cycles: '"
            << (std::filesystem::path(report_directory) / "patterns.tester").generic_string()
            << "'\n";
        out << "fault simulation: '"
            << (std::filesystem::path(report_directory) / "faultsim.json").generic_string()
            << "'\n";
        out << "uncovered faults: '"
            << (std::filesystem::path(report_directory) / "uncovered.txt").generic_string()
            << "'\n";
    }
    return aborted == 0 ? ExitCode::Success : ExitCode::AtpgIncomplete;
}

}  // namespace

bool register_commands(Cli& cli, std::string& error) {
    CommandSpec read_spec;
    read_spec.name = "read_verilog";
    read_spec.summary = "run Yosys and write a flattened .dfdb design database";
    read_spec.positionals = {
        {"netlist", "gate-level Verilog netlist", true},
        {"design", "output .dfdb design database", true},
        {"top", "top module name", true},
    };
    if (!cli.add_command(std::move(read_spec), read_verilog_handler, error)) {
        return false;
    }

    CommandSpec sdc_spec;
    sdc_spec.name = "read_sdc";
    sdc_spec.summary =
        "parse a restricted SDC subset; report it, or attach it to a design database";
    sdc_spec.positionals = {
        {"sdc", "SDC constraints file", true},
    };
    sdc_spec.options = {
        {"design", "input.dfdb", "attach the parsed constraints to this design database"},
        {"output", "output.dfdb", "write the attached database here (requires --design)"},
    };
    if (!cli.add_command(std::move(sdc_spec), read_sdc_handler, error)) {
        return false;
    }

    CommandSpec write_spec;
    write_spec.name = "write_faults";
    write_spec.summary = "write a .faults fault list from a flattened .dfdb";
    write_spec.positionals = {
        {"design", "flattened .dfdb design database", true},
        {"faults", "output .faults file", true},
    };
    if (!cli.add_command(std::move(write_spec), write_faults_handler, error)) {
        return false;
    }

    CommandSpec run_spec;
    run_spec.name = "run_atpg";
    run_spec.summary = "run PODEM and the SAT closer over the collapsed faults in a .faults list";
    run_spec.positionals = {
        {"design", "flattened .dfdb design database", true},
        {"faults", "read .faults file", true},
        {"max-backtracks", "per-fault backtrack limit", false},
        {"max-time-ms", "per-fault wall-clock limit; 0 disables", false},
        {"report-dir", "directory for coverage.json and manifest.json", false},
    };
    run_spec.options = {
        {"profile", "capture.json", "capture procedure declaration; derived when absent"},
        {"scan-map", "map.json", "scan chain map; derived from the scan cells when absent"},
        {"threads", "N", "worker threads; 1 (the default) stays single-threaded"},
        {"compression", "illinois|xor|network.json",
         "write a test-compression report for the exported patterns"},
        {"compression-channels", "N", "compressed input channels for --compression (default 1)"},
        {"compression-outputs", "N", "compaction output channels for --compression (default 1)"},
    };
    if (!cli.add_command(std::move(run_spec), run_atpg_handler, error)) {
        return false;
    }

    CommandSpec transition_spec;
    transition_spec.name = "run_transition_atpg";
    transition_spec.summary =
        "run two-frame transition-delay ATPG with launch/capture clocking and write reports";
    transition_spec.positionals = {
        {"design", "flattened .dfdb design database", true},
        {"report-dir", "directory for transition, pattern and fault-simulation reports", false},
    };
    transition_spec.options = {
        {"mode", "loc|los", "launch mode: launch-off-capture or launch-off-shift (default loc)"},
        {"clock", "NAME", "launch clock name (default from SDC or clk)"},
        {"period", "NS", "clock period in time units (default from SDC or 10)"},
        {"max-conflicts", "N", "per-fault SAT conflict limit (default 1000000)"},
        {"max-time-ms", "N", "per-fault wall-clock limit; 0 disables"},
        {"threads", "N", "worker threads; default uses the hardware thread count"},
    };
    if (!cli.add_command(std::move(transition_spec), run_transition_atpg_handler, error)) {
        return false;
    }

    CommandSpec stil_spec;
    stil_spec.name = "read_stil";
    stil_spec.summary = "parse a STIL 1.1 or SPF pattern file into the canonical pattern IR";
    stil_spec.positionals = {
        {"stil", "STIL 1.1 subset or SPF procedure file", true},
        {"ir", "output pattern IR JSON", true},
    };
    if (!cli.add_command(std::move(stil_spec), read_stil_handler, error)) {
        return false;
    }

    CommandSpec smoke_spec;
    smoke_spec.name = "sat_smoke";
    smoke_spec.summary = "run one SAT and one UNSAT case through the SAT solver boundary";
    smoke_spec.positionals = {
        {"design", "flattened .dfdb design database", true},
        {"faults", "read .faults file", true},
        {"report", "output sat_smoke.json", true},
        {"sat-fault", "testable fault as <net>:<sa0|sa1>", true},
        {"unsat-fault", "redundant fault as <net>:<sa0|sa1>", true},
    };

    CommandSpec drc_spec;
    drc_spec.name = "run_drc";
    drc_spec.summary = "run the scan DRC rule set DFT001-DFT020 and write a JSON report";
    drc_spec.positionals = {
        {"design", "flattened .dfdb design database", true},
        {"report", "output drc.json report", true},
    };
    drc_spec.options = {
        {"waivers", "waivers.json", "waiver file; an expired or malformed entry fails the run"},
        {"scan-map", "map.json", "scan chain map; derived from the scan cells when absent"},
    };
    if (!cli.add_command(std::move(drc_spec), run_drc_handler, error)) {
        return false;
    }

    CommandSpec macro_spec;
    macro_spec.name = "read_macro";
    macro_spec.summary = "read SRAM macro metadata and optionally attach it to a design database";
    macro_spec.positionals = {
        {"macro", "macro metadata JSON file from the SRAM intake", true},
    };
    macro_spec.options = {
        {"design", "input.dfdb", "attach the metadata to this design database"},
        {"output", "output.dfdb", "write the updated database here (requires --design)"},
    };
    if (!cli.add_command(std::move(macro_spec), read_macro_handler, error)) {
        return false;
    }

    CommandSpec bist_spec;
    bist_spec.name = "run_bist";
    bist_spec.summary =
        "run a March sequence on the built-in memory model and write the BIST controller RTL";
    bist_spec.positionals = {
        {"sequence", "mats_plus, march_c_minus or a programmable sequence file", true},
        {"rtl", "output Verilog controller file", true},
    };
    bist_spec.options = {
        {"address-bits", "N", "memory address bits, 1..24 (default 4)"},
        {"data-bits", "N", "memory data bits, 1..256 (default 8)"},
        {"module-name", "NAME", "controller module name (default sram_bist_controller)"},
    };
    if (!cli.add_command(std::move(bist_spec), run_bist_handler, error)) {
        return false;
    }

    CommandSpec collar_spec;
    collar_spec.name = "write_collar";
    collar_spec.summary =
        "write the collar wrapper RTL and per-macro gate-count report for one SRAM macro";
    collar_spec.positionals = {
        {"rtl", "output Verilog wrapper file", true},
        {"report", "output gate-count report file", true},
    };
    collar_spec.options = {
        {"macro", "macro.json",
         "macro metadata file from the SRAM intake; replaces --address-bits and --data-bits"},
        {"address-bits", "N", "memory address bits, 1..24 (default 4)"},
        {"data-bits", "N", "memory data bits, 1..256 (default 8)"},
        {"module-name", "NAME", "wrapper module name (default sram_bist_wrapper)"},
        {"controller-module", "NAME", "BIST controller module name (default sram_bist_controller)"},
        {"pipeline-stages", "N", "functional pipeline stages, 0..4 (default 0)"},
    };
    if (!cli.add_command(std::move(collar_spec), write_collar_handler, error)) {
        return false;
    }

    CommandSpec repair_spec;
    repair_spec.name = "analyze_repair";
    repair_spec.summary =
        "analyze injected SRAM row/column defects and emit a BIRA fuse map and signature";
    repair_spec.positionals = {
        {"macro", "macro metadata JSON file from the SRAM intake", true},
        {"defects", "defect list JSON file", true},
        {"report", "output repair report JSON file", true},
    };
    repair_spec.options = {
        {"rows", "N", "redundant row spares, 0..16 (default 1)"},
        {"columns", "N", "redundant column spares, 0..16 (default 1)"},
        {"fuse-word-bits", "N", "bits per fuse word, 1..63 (default 32)"},
    };
    if (!cli.add_command(std::move(repair_spec), analyze_repair_handler, error)) {
        return false;
    }

    CommandSpec integrate_spec;
    integrate_spec.name = "insert_bist";
    integrate_spec.summary =
        "integrate one muxed BIST controller and collars over every SRAM instance and run mode DRC";
    integrate_spec.positionals = {
        {"design", "input .dfdb database with attached SRAM instances", true},
        {"rtl", "output Verilog BIST subsystem file", true},
        {"report", "output integration and DRC report JSON file", true},
    };
    integrate_spec.options = {
        {"sequence", "mats_plus, march_c_minus or a programmable sequence file",
         "March sequence (default march_c_minus)"},
        {"output-design", "out.dfdb",
         "write the BIST-inserted database here (default: update the input design)"},
        {"module-name", "NAME", "subsystem module name (default sram_bist_subsystem)"},
        {"controller-module", "NAME", "controller module name (default sram_bist_controller)"},
        {"pipeline-stages", "N", "functional pipeline stages, 0..4 (default 0)"},
    };
    if (!cli.add_command(std::move(integrate_spec), insert_bist_handler, error)) {
        return false;
    }

    CommandSpec verify_spec;
    verify_spec.name = "verify_bist";
    verify_spec.summary =
        "run defect-injected BIST verification, memory coverage and ATE vector export";
    verify_spec.positionals = {
        {"design", "input .dfdb database with attached SRAM instances", true},
        {"report-dir", "output directory for verification report and ATE vectors", true},
    };
    verify_spec.options = {
        {"sequence", "mats_plus, march_c_minus or a programmable sequence file",
         "March sequence (default march_c_minus)"},
        {"target", "0..1", "memory fault coverage target (default 0.95)"},
    };
    if (!cli.add_command(std::move(verify_spec), verify_bist_handler, error)) {
        return false;
    }

    CommandSpec insert_spec;
    insert_spec.name = "insert_scan";
    insert_spec.summary =
        "replace flip-flops with scan cells, stitch chains and write the scan map, report, "
        "netlist and DEF";
    insert_spec.positionals = {
        {"design", "input .dfdb database or Verilog netlist", true},
        {"liberty", "Liberty file, or comma-separated Liberty files", true},
        {"scan_cells", "scan-cell mapping table JSON (G0 section 6.2 columns)", true},
        {"scan_spec", "scan specification JSON (TBD-03 fields)", true},
        {"report", "output scan report JSON", true},
    };
    insert_spec.options = {
        {"design", "out.dfdb", "output scan-inserted design database"},
        {"scan-map", "map.json", "output scan chain map JSON"},
        {"netlist", "out.v", "output scan-inserted Verilog netlist"},
        {"def", "out.def", "output scan DEF"},
        {"top", "NAME", "top module name for a Verilog netlist input"},
        {"sdc", "constraints.sdc", "SDC constraints to attach to the output database"},
    };
    if (!cli.add_command(std::move(insert_spec), insert_scan_handler, error)) {
        return false;
    }
    if (!cli.add_command(std::move(smoke_spec), sat_smoke_handler, error)) {
        return false;
    }
    return register_bscan_commands(cli, error);
}

}  // namespace gmax::shell
