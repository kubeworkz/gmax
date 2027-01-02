#include "shell/bscan_commands.h"

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/bscan/bsdl.h"
#include "core/bscan/cells.h"
#include "core/bscan/drc.h"
#include "core/bscan/insert.h"
#include "core/bscan/tap.h"
#include "core/bscan/vectors.h"
#include "core/bscan/verify.h"
#include "core/db/db.h"
#include "core/pattern/ir.h"
#include "core/pattern/stil.h"
#include "core/report/report.h"
#include "shell/cli.h"

namespace gmax::shell {
namespace {

const OptionValue* find_option(const Invocation& invocation, const std::string_view name) {
    for (const OptionValue& option : invocation.options) {
        if (option.name == name) {
            return &option;
        }
    }
    return nullptr;
}

bool parse_u32_option(const std::string& text, std::uint32_t& value) {
    if (text.empty()) {
        return false;
    }
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}

bool parse_idcode(const std::string& text, std::uint32_t& value) {
    std::string_view view = text;
    if (view.size() > 2 && view[0] == '0' && (view[1] == 'x' || view[1] == 'X')) {
        view.remove_prefix(2);
    }
    if (view.empty() || view.size() > 8) {
        return false;
    }
    value = 0;
    for (const char c : view) {
        std::uint32_t digit = 0;
        if (c >= '0' && c <= '9') {
            digit = static_cast<std::uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            digit = static_cast<std::uint32_t>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            digit = static_cast<std::uint32_t>(c - 'A' + 10);
        } else {
            return false;
        }
        value = (value << 4) | digit;
    }
    return true;
}

// Parses --ir-length, --idcode and --instructions into a TAP configuration.
bool parse_tap_options(const Invocation& invocation, bscan::TapConfig& tap, std::string& error) {
    if (const OptionValue* option = find_option(invocation, "ir-length")) {
        std::uint32_t length = 0;
        if (!parse_u32_option(option->value, length) || length < 4 || length > 31) {
            error = "invalid --ir-length '" + option->value + "', expected 4..31";
            return false;
        }
        tap.ir_length = length;
    }
    if (const OptionValue* option = find_option(invocation, "idcode")) {
        std::uint32_t idcode = 0;
        if (!parse_idcode(option->value, idcode)) {
            error = "invalid --idcode '" + option->value + "', expected up to 8 hex digits";
            return false;
        }
        tap.idcode = idcode;
    }
    if (const OptionValue* option = find_option(invocation, "instructions")) {
        tap.has_intest = false;
        tap.has_clamp = false;
        tap.has_highz = false;
        std::size_t begin = 0;
        while (begin <= option->value.size()) {
            const std::size_t comma = option->value.find(',', begin);
            const std::size_t end = comma == std::string::npos ? option->value.size() : comma;
            const std::string name = option->value.substr(begin, end - begin);
            if (name == "intest") {
                tap.has_intest = true;
            } else if (name == "clamp") {
                tap.has_clamp = true;
            } else if (name == "highz") {
                tap.has_highz = true;
            } else if (name == "none" || name.empty()) {
                // No optional instruction.
            } else {
                error = "invalid --instructions entry '" + name +
                        "', expected intest, clamp, highz or none";
                return false;
            }
            if (comma == std::string::npos) {
                break;
            }
            begin = comma + 1;
        }
    }
    error = tap.error();
    return error.empty();
}

bool load_design(const std::string& path, db::DesignDb& database, std::ostream& err) {
    const db::Status loaded = db::DesignDb::load(path, database);
    if (!loaded.ok()) {
        err << "gmax: cannot load design '" << path << "': " << loaded.message() << '\n';
        return false;
    }
    return true;
}

bool load_package(const std::string& path, bscan::PackageMap& package, std::ostream& err) {
    bscan::PackageReadResult read = bscan::read_package_map_file(path);
    if (!read.ok) {
        for (const std::string& message : read.errors) {
            err << "gmax: " << message << '\n';
        }
        return false;
    }
    package = std::move(read.map);
    return true;
}

// WP-501: read the package/pad map, build the BSR map and write the JSON
// report; the optional --bsr path receives the BSR map itself.
ExitCode insert_bsr_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& design_path = invocation.positionals[0];
    const std::string& package_path = invocation.positionals[1];
    const std::string& report_path = invocation.positionals[2];
    db::DesignDb database;
    if (!load_design(design_path, database, err)) {
        return ExitCode::Design;
    }
    bscan::PackageMap package;
    if (!load_package(package_path, package, err)) {
        return ExitCode::Design;
    }
    const bscan::BsrResult result = bscan::insert_bsr(database.design(), package);
    const db::Status written =
        report::write_text(report_path, bscan::bsr_report_json(result, package));
    if (!written.ok()) {
        err << "gmax: cannot write BSR report '" << report_path << "': " << written.message()
            << '\n';
        return ExitCode::Design;
    }
    if (!result.ok) {
        for (const std::string& message : result.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    if (const OptionValue* option = find_option(invocation, "bsr")) {
        const db::Status map_written =
            report::write_text(option->value, bscan::bsr_json(result.bsr));
        if (!map_written.ok()) {
            err << "gmax: cannot write BSR map '" << option->value << "': " << map_written.message()
                << '\n';
            return ExitCode::Design;
        }
        out << "bsr: " << option->value << '\n';
    }
    out << "package: " << result.bsr.package << '\n';
    out << "boundary cells: " << result.bsr.cells.size() << '\n';
    out << "boundary hash: " << report::hex32(bscan::bsr_hash(result.bsr)) << '\n';
    out << "report: " << report_path << '\n';
    return ExitCode::Success;
}

bool same_path(const std::string& left, const std::string& right) {
    if (left == right) {
        return true;
    }
    std::error_code error;
    return std::filesystem::exists(left, error) && std::filesystem::exists(right, error) &&
           std::filesystem::equivalent(left, right, error) && !error;
}

// WP-501: insert boundary-scan cells into the design database and write the
// inserted .dfdb, the BSR map and the insertion report. The input design is
// never overwritten.
ExitCode insert_bscan_netlist_handler(const Invocation& invocation, std::ostream& out,
                                      std::ostream& err) {
    const std::string& design_path = invocation.positionals[0];
    const std::string& package_path = invocation.positionals[1];
    const std::string& output_path = invocation.positionals[2];
    const std::string& report_path = invocation.positionals[3];
    const OptionValue* bsr_option = find_option(invocation, "bsr");
    if (same_path(design_path, output_path) || same_path(design_path, report_path) ||
        (bsr_option != nullptr && same_path(design_path, bsr_option->value))) {
        err << "gmax: insert_bscan_netlist never overwrites its input design\n";
        return ExitCode::Usage;
    }
    db::DesignDb database;
    if (!load_design(design_path, database, err)) {
        return ExitCode::Design;
    }
    bscan::PackageMap package;
    if (!load_package(package_path, package, err)) {
        return ExitCode::Design;
    }
    bscan::BsrInsertOptions options;
    std::string error;
    if (!parse_tap_options(invocation, options.tap, error)) {
        err << "gmax: " << error << '\n';
        return ExitCode::Usage;
    }
    const bscan::NetlistInsertResult result = bscan::insert_bsr_netlist(database, package, options);
    if (!result.ok) {
        for (const std::string& message : result.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    const db::Status saved = result.database.save(output_path);
    if (!saved.ok()) {
        err << "gmax: cannot write design '" << output_path << "': " << saved.message() << '\n';
        return ExitCode::Design;
    }
    const db::Status report_written =
        report::write_text(report_path, bscan::insert_report_json(result, package));
    if (!report_written.ok()) {
        err << "gmax: cannot write insertion report '" << report_path
            << "': " << report_written.message() << '\n';
        return ExitCode::Design;
    }
    if (bsr_option != nullptr) {
        const db::Status map_written =
            report::write_text(bsr_option->value, bscan::bsr_json(result.bsr));
        if (!map_written.ok()) {
            err << "gmax: cannot write BSR map '" << bsr_option->value
                << "': " << map_written.message() << '\n';
            return ExitCode::Design;
        }
        out << "bsr: " << bsr_option->value << '\n';
    }
    out << "package: " << package.package << '\n';
    out << "boundary cells: " << result.cells << '\n';
    out << "boundary hash: " << report::hex32(result.bsr_hash) << '\n';
    out << "tap: inserted (IR length " << result.ir_length << ")\n";
    out << "design: " << output_path << '\n';
    out << "report: " << report_path << '\n';
    return ExitCode::Success;
}

// WP-503: write a BSDL file and release it only after lint and round trip parse
// pass.
ExitCode write_bsdl_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& design_path = invocation.positionals[0];
    const std::string& package_path = invocation.positionals[1];
    const std::string& bsdl_path = invocation.positionals[2];
    db::DesignDb database;
    if (!load_design(design_path, database, err)) {
        return ExitCode::Design;
    }
    bscan::PackageMap package;
    if (!load_package(package_path, package, err)) {
        return ExitCode::Design;
    }
    bscan::BsdlOptions options;
    std::string error;
    if (!parse_tap_options(invocation, options.tap, error)) {
        err << "gmax: " << error << '\n';
        return ExitCode::Usage;
    }
    if (const OptionValue* option = find_option(invocation, "entity")) {
        options.entity = option->value;
    }
    options.package = package.package;
    const bscan::BsrResult bsr = bscan::insert_bsr(database.design(), package);
    if (!bsr.ok) {
        for (const std::string& message : bsr.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    const bscan::BsdlResult result = bscan::write_bsdl(database.design(), bsr.bsr, options);
    if (!result.ok) {
        for (const std::string& message : result.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    const db::Status written = report::write_text(bsdl_path, result.text);
    if (!written.ok()) {
        err << "gmax: cannot write BSDL '" << bsdl_path << "': " << written.message() << '\n';
        return ExitCode::Design;
    }
    out << "entity: " << (options.entity.empty() ? database.design().top : options.entity) << '\n';
    out << "package: " << bsr.bsr.package << '\n';
    out << "boundary length: " << bsr.bsr.cells.size() << '\n';
    out << "bsdl: " << bsdl_path << '\n';
    return ExitCode::Success;
}

// WP-504: generate EXTEST and SAMPLE/PRELOAD vectors over the pattern IR and
// write STIL, with optional WGL and IR JSON outputs.
ExitCode write_bscan_vectors_handler(const Invocation& invocation, std::ostream& out,
                                     std::ostream& err) {
    const std::string& design_path = invocation.positionals[0];
    const std::string& package_path = invocation.positionals[1];
    const std::string& board_path = invocation.positionals[2];
    const std::string& stil_path = invocation.positionals[3];
    db::DesignDb database;
    if (!load_design(design_path, database, err)) {
        return ExitCode::Design;
    }
    bscan::PackageMap package;
    if (!load_package(package_path, package, err)) {
        return ExitCode::Design;
    }
    const bscan::BoardReadResult board = bscan::read_board_model_file(board_path);
    if (!board.ok) {
        for (const std::string& message : board.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    const bscan::BsrResult bsr = bscan::insert_bsr(database.design(), package);
    if (!bsr.ok) {
        for (const std::string& message : bsr.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    bscan::TapConfig tap;
    std::string error;
    if (!parse_tap_options(invocation, tap, error)) {
        err << "gmax: " << error << '\n';
        return ExitCode::Usage;
    }
    const bscan::BscanVectorResult result =
        bscan::generate_bscan_vectors(bsr.bsr, board.board, tap);
    if (!result.ok) {
        for (const std::string& message : result.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    const db::Status stil_written = report::write_text(stil_path, pattern::write_stil(result.ir));
    if (!stil_written.ok()) {
        err << "gmax: cannot write STIL '" << stil_path << "': " << stil_written.message() << '\n';
        return ExitCode::Design;
    }
    if (const OptionValue* option = find_option(invocation, "wgl")) {
        const std::string module = find_option(invocation, "module-name") != nullptr
                                       ? find_option(invocation, "module-name")->value
                                       : std::string("bscan");
        const db::Status written =
            report::write_text(option->value, bscan::write_bscan_wgl(result.ir, module));
        if (!written.ok()) {
            err << "gmax: cannot write WGL '" << option->value << "': " << written.message()
                << '\n';
            return ExitCode::Design;
        }
        out << "wgl: " << option->value << '\n';
    }
    if (const OptionValue* option = find_option(invocation, "ir")) {
        const db::Status written = report::write_text(option->value, pattern::ir_json(result.ir));
        if (!written.ok()) {
            err << "gmax: cannot write pattern IR '" << option->value << "': " << written.message()
                << '\n';
            return ExitCode::Design;
        }
        out << "ir: " << option->value << '\n';
    }
    out << "extest patterns: " << result.extest_patterns << '\n';
    out << "sample patterns: " << result.sample_patterns << '\n';
    out << "faults detected: " << result.detected_faults << '/' << board.board.faults.size()
        << '\n';
    out << "stil: " << stil_path << '\n';
    return ExitCode::Success;
}

bool load_bscan_waivers(const Invocation& invocation, std::vector<drc::Waiver>& waivers,
                        std::ostream& err) {
    if (const OptionValue* option = find_option(invocation, "waivers")) {
        const drc::WaiverLoadResult result =
            bscan::load_waivers_file(option->value, drc::utc_today());
        if (!result.ok) {
            for (const std::string& message : result.errors) {
                err << "gmax: " << option->value << ": " << message << '\n';
            }
            return false;
        }
        waivers = result.waivers;
    }
    return true;
}

// WP-505: run the boundary-scan DRC rule set and write the JSON report. A
// malformed or expired waiver file and any unwaived error exit 3.
ExitCode run_bscan_drc_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& design_path = invocation.positionals[0];
    const std::string& package_path = invocation.positionals[1];
    const std::string& report_path = invocation.positionals[2];
    db::DesignDb database;
    if (!load_design(design_path, database, err)) {
        return ExitCode::Design;
    }
    bscan::PackageMap package;
    if (!load_package(package_path, package, err)) {
        return ExitCode::Design;
    }
    bscan::TapConfig tap;
    std::string error;
    if (!parse_tap_options(invocation, tap, error)) {
        err << "gmax: " << error << '\n';
        return ExitCode::Usage;
    }
    std::vector<drc::Waiver> waivers;
    if (!load_bscan_waivers(invocation, waivers, err)) {
        return ExitCode::Drc;
    }
    const bscan::Report report = bscan::run_drc(database.design(), package, tap, waivers);
    const db::Status written = report::write_text(report_path, bscan::report_json(report));
    if (!written.ok()) {
        err << "gmax: cannot write DRC report '" << report_path << "': " << written.message()
            << '\n';
        return ExitCode::Design;
    }
    out << bscan::report_table(report);
    return report.errors == 0 ? ExitCode::Success : ExitCode::Drc;
}

// WP-506: run the TAP, BSDL, vector, board-fault and DRC verification and write
// the JSON report.
ExitCode verify_bscan_handler(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    const std::string& design_path = invocation.positionals[0];
    const std::string& package_path = invocation.positionals[1];
    const std::string& board_path = invocation.positionals[2];
    const std::string& report_path = invocation.positionals[3];
    db::DesignDb database;
    if (!load_design(design_path, database, err)) {
        return ExitCode::Design;
    }
    bscan::PackageMap package;
    if (!load_package(package_path, package, err)) {
        return ExitCode::Design;
    }
    const bscan::BoardReadResult board = bscan::read_board_model_file(board_path);
    if (!board.ok) {
        for (const std::string& message : board.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    bscan::TapConfig tap;
    std::string error;
    if (!parse_tap_options(invocation, tap, error)) {
        err << "gmax: " << error << '\n';
        return ExitCode::Usage;
    }
    std::vector<drc::Waiver> waivers;
    if (!load_bscan_waivers(invocation, waivers, err)) {
        return ExitCode::Drc;
    }
    const bscan::BsrResult bsr = bscan::insert_bsr(database.design(), package);
    if (!bsr.ok) {
        for (const std::string& message : bsr.errors) {
            err << "gmax: " << message << '\n';
        }
        return ExitCode::Design;
    }
    const bscan::Report drc_report = bscan::run_drc(database.design(), package, tap, waivers);
    bscan::BsdlOptions options;
    options.tap = tap;
    options.package = package.package;
    if (const OptionValue* option = find_option(invocation, "entity")) {
        options.entity = option->value;
    }
    const bscan::VerifyReport report = bscan::verify_bscan(database.design(), bsr.bsr, board.board,
                                                           options, {tap}, drc_report, &package);
    const db::Status written = report::write_text(report_path, bscan::verify_json(report));
    if (!written.ok()) {
        err << "gmax: cannot write verification report '" << report_path
            << "': " << written.message() << '\n';
        return ExitCode::Design;
    }
    if (const OptionValue* option = find_option(invocation, "bsdl")) {
        const bscan::BsdlResult bsdl = bscan::write_bsdl(database.design(), bsr.bsr, options);
        if (!bsdl.ok) {
            for (const std::string& message : bsdl.errors) {
                err << "gmax: " << message << '\n';
            }
            return ExitCode::Design;
        }
        const db::Status bsdl_written = report::write_text(option->value, bsdl.text);
        if (!bsdl_written.ok()) {
            err << "gmax: cannot write BSDL '" << option->value << "': " << bsdl_written.message()
                << '\n';
            return ExitCode::Design;
        }
        out << "bsdl: " << option->value << '\n';
    }
    for (const bscan::VerifyCheck& check : report.checks) {
        out << (check.ok ? "ok " : "FAIL ") << check.name << ": " << check.detail << '\n';
    }
    out << "verification: " << (report.ok ? "pass" : "fail") << " (faults "
        << report.detected_faults << '/' << report.faults << ")\n";
    return report.ok ? ExitCode::Success : ExitCode::Drc;
}

}  // namespace

bool register_bscan_commands(Cli& cli, std::string& error) {
    CommandSpec insert_spec;
    insert_spec.name = "insert_bsr";
    insert_spec.summary =
        "build the IEEE 1149.1 boundary-scan register map from a design and package map";
    insert_spec.positionals = {
        {"design", "input .dfdb database", true},
        {"package", "package/pad map JSON", true},
        {"report", "output boundary-scan report JSON", true},
    };
    insert_spec.options = {
        {"bsr", "bsr.json", "output BSR map JSON"},
    };
    if (!cli.add_command(std::move(insert_spec), insert_bsr_handler, error)) {
        return false;
    }

    CommandSpec netlist_spec;
    netlist_spec.name = "insert_bscan_netlist";
    netlist_spec.summary =
        "insert IEEE 1149.1 boundary-scan cells into a design database and write the BSR ";
    netlist_spec.positionals = {
        {"design", "input .dfdb database", true},
        {"package", "package/pad map JSON", true},
        {"output-design", "output boundary-inserted .dfdb database", true},
        {"report", "output insertion report JSON", true},
    };
    netlist_spec.options = {
        {"bsr", "map.json", "output BSR map JSON"},
        {"ir-length", "N", "instruction register length, 4..31 (default 4)"},
        {"idcode", "HEX", "32-bit IDCODE value (default 1b9362cf)"},
        {"instructions", "LIST", "optional instructions: intest, clamp, highz or none"},
    };
    if (!cli.add_command(std::move(netlist_spec), insert_bscan_netlist_handler, error)) {
        return false;
    }

    CommandSpec bsdl_spec;
    bsdl_spec.name = "write_bsdl";
    bsdl_spec.summary = "write and validate an IEEE 1149.1 BSDL file for a boundary-scan design";
    bsdl_spec.positionals = {
        {"design", "input .dfdb database", true},
        {"package", "package/pad map JSON", true},
        {"bsdl", "output BSDL file", true},
    };
    bsdl_spec.options = {
        {"entity", "NAME", "BSDl entity name (default: top module name)"},
        {"ir-length", "N", "instruction register length, 4..31 (default 4)"},
        {"idcode", "HEX", "32-bit IDCODE value (default 1b9362cf)"},
        {"instructions", "LIST", "optional instructions: intest, clamp, highz or none"},
    };
    if (!cli.add_command(std::move(bsdl_spec), write_bsdl_handler, error)) {
        return false;
    }

    CommandSpec vectors_spec;
    vectors_spec.name = "write_bscan_vectors";
    vectors_spec.summary =
        "generate EXTEST and SAMPLE/PRELOAD boundary-scan vectors and write STIL";
    vectors_spec.positionals = {
        {"design", "input .dfdb database", true},
        {"package", "package/pad map JSON", true},
        {"board", "board/interconnect model JSON", true},
        {"stil", "output STIL file", true},
    };
    vectors_spec.options = {
        {"wgl", "out.wgl", "optional WGL subset output"},
        {"ir", "ir.json", "optional pattern IR JSON output"},
        {"module-name", "NAME", "WGL module name (default bscan)"},
        {"ir-length", "N", "instruction register length, 4..31 (default 4)"},
        {"idcode", "HEX", "32-bit IDCODE value"},
        {"instructions", "LIST", "optional instructions: intest, clamp, highz or none"},
    };
    if (!cli.add_command(std::move(vectors_spec), write_bscan_vectors_handler, error)) {
        return false;
    }

    CommandSpec drc_spec;
    drc_spec.name = "run_bscan_drc";
    drc_spec.summary = "run the boundary-scan DRC rules and write the JSON report";
    drc_spec.positionals = {
        {"design", "input .dfdb database", true},
        {"package", "package/pad map JSON", true},
        {"report", "output boundary-scan DRC report JSON", true},
    };
    drc_spec.options = {
        {"waivers", "waivers.json", "waiver file"},
        {"ir-length", "N", "instruction register length, 4..31 (default 4)"},
        {"idcode", "HEX", "32-bit IDCODE value"},
        {"instructions", "LIST", "optional instructions: intest, clamp, highz or none"},
    };
    if (!cli.add_command(std::move(drc_spec), run_bscan_drc_handler, error)) {
        return false;
    }

    CommandSpec verify_spec;
    verify_spec.name = "verify_bscan";
    verify_spec.summary =
        "verify the TAP, BSDL, boundary-scan vectors, injected board faults and DRC";
    verify_spec.positionals = {
        {"design", "input .dfdb database", true},
        {"package", "package/pad map JSON", true},
        {"board", "board/interconnect model JSON", true},
        {"report", "output verification report JSON", true},
    };
    verify_spec.options = {
        {"waivers", "waivers.json", "waiver file"},
        {"bsdl", "out.bsdl", "optional validated BSDL output"},
        {"entity", "NAME", "BSDl entity name (default: top module name)"},
        {"ir-length", "N", "instruction register length, 4..31 (default 4)"},
        {"idcode", "HEX", "32-bit IDCODE value"},
        {"instructions", "LIST", "optional instructions: intest, clamp, highz or none"},
    };
    return cli.add_command(std::move(verify_spec), verify_bscan_handler, error);
}

}  // namespace gmax::shell
