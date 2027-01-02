// WP-106: the canonical pattern IR, its canonical hash, the STIL 1.1 writer and
// the STIL/SPF reader. Library only: the IR round trip, structural equality,
// hash sensitivity and reader rejection cases are pinned here.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/db/db.h"
#include "core/db/flat.h"
#include "core/db/ids.h"
#include "core/dft/capture.h"
#include "core/dft/scan_frame.h"
#include "core/dft/scan_map.h"
#include "core/pattern/ir.h"
#include "core/pattern/ir_build.h"
#include "core/pattern/pattern.h"
#include "core/pattern/stil.h"

namespace db = gmax::db;
namespace dft = gmax::dft;
namespace pattern = gmax::pattern;
namespace scan = gmax::scan;
namespace sim = gmax::sim;

namespace {

int failures = 0;

void expect(const bool ok, const std::string_view what) {
    if (!ok) {
        std::cerr << "FAIL " << what << std::endl;
        ++failures;
    }
}

db::Gate gate(db::GateType type, std::string name, std::vector<std::string> fanins,
              std::string out) {
    db::Gate result;
    result.type = type;
    result.name = std::move(name);
    result.fanins = std::move(fanins);
    result.out = std::move(out);
    return result;
}

db::NetId net_named(const db::DesignDb& database, const std::string_view name) {
    const db::FlatNetlist& flat = database.flat();
    for (db::NetId net = 0; net < flat.net_count(); ++net) {
        if (database.strings().at(flat.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

db::GateId gate_named(const db::DesignDb& database, const std::string_view name) {
    const db::FlatNetlist& flat = database.flat();
    for (db::GateId gate_id = 0; gate_id < flat.gate_count(); ++gate_id) {
        if (database.strings().at(flat.name_id[flat.out_net[gate_id]]) == name) {
            return gate_id;
        }
    }
    return db::kInvalidId;
}

// One scan cell on clk_a feeding a primary output, with a masked clk_a domain in
// a two-cycle sequential procedure so the frames carry a mask as well as a load
// and unload sequence.
db::DesignDb make_database() {
    db::Design source;
    source.top = "top";
    db::Module top;
    top.name = "top";
    top.inputs = {"d", "clk_a"};
    top.outputs = {"q_b"};
    top.gates = {
        gate(db::GateType::ScanCell, "ff_b", {"d", "clk_a"}, "n_b"),
        gate(db::GateType::Buf, "g_b", {"n_b"}, "q_b"),
    };
    source.modules = {top};

    db::DesignDb database;
    database.design() = std::move(source);
    (void)database.flatten();
    return database;
}

pattern::PatternIr make_ir(const bool multiple_detects = false) {
    const db::DesignDb database = make_database();

    scan::ChainMap map;
    map.scan_enable = "se";
    scan::ScanChain chain;
    chain.name = "chain0";
    chain.scan_in = "si";
    chain.scan_out = "so";
    chain.cells = {gate_named(database, "n_b")};
    map.chains = {chain};

    scan::ScanView view;
    (void)scan::build_scan_view(map, database.flat(), view);

    dft::CaptureProcedure procedure;
    procedure.kind = dft::CaptureKind::Sequential;
    procedure.derived = false;
    dft::CaptureGroup first;
    first.timing.clocks = {"clk_a"};
    first.timing.period = 10.0;
    first.timing.rise = 0.0;
    first.timing.fall = 5.0;
    first.timing.edge = 0.0;
    first.timing.has_waveform = true;
    dft::CaptureCycle cycle0;
    cycle0.groups = {first};
    cycle0.intermediate = {{"clk_a", dft::CaptureIntermediateState::Masked}};
    dft::CaptureCycle cycle1;
    cycle1.groups = {first};
    procedure.cycles = {cycle0, cycle1};

    const std::vector<scan::FrameClock> clocks = {
        {"clk_a", net_named(database, "clk_a")},
    };
    const std::vector<scan::ScanFrame> frames = scan::build_frames(procedure, view, clocks);
    const std::vector<db::NetId> outputs = {net_named(database, "q_b")};
    const scan::FrameObservables observables = scan::frame_observables(frames, outputs);

    pattern::PatternSet set;
    set.capture_hash = "5cbba349";
    set.masked_domains = {"clk_a"};
    pattern::Pattern item;
    item.id = 0;
    item.fault = sim::Fault{net_named(database, "n_b"), sim::StuckValue::Zero};
    item.fault_name = "n_b";
    item.covers =
        multiple_detects ? std::vector<std::uint32_t>{0, 1} : std::vector<std::uint32_t>{0};
    item.cycle = 1;
    item.group = 0;
    item.drive = {{"d", sim::Logic4::One}, {"clk_a", sim::Logic4::X}};
    item.observations.push_back({"n_b", sim::Logic4::X, 0});
    for (const scan::FrameObservation& observation : observables.capture) {
        const std::string name(database.strings().at(database.flat().name_id[observation.net]));
        if (name != "n_b") {
            item.observations.push_back({name, sim::Logic4::One, pattern::kNoMaskCycle});
        }
    }
    set.patterns = {item};
    const std::vector<sim::Fault> faults = {
        item.fault, sim::Fault{net_named(database, "q_b"), sim::StuckValue::One}};
    return pattern::build_pattern_ir(database, procedure, map, frames, set, faults);
}

void test_multiple_detects() {
    const pattern::PatternIr ir = make_ir(true);
    expect(ir.patterns.size() == 1, "the multi-fault IR has one pattern");
    if (ir.patterns.size() != 1) {
        return;
    }
    const pattern::IrPattern& item = ir.patterns[0];
    expect(item.detects.size() == 2 && item.coverage == 2,
           "annotations name every fault in covers and coverage counts them");
    expect(item.detects.size() == 2 && item.detects[0].name == "n_b" &&
               item.detects[0].stuck == 0 && item.detects[1].name == "q_b" &&
               item.detects[1].stuck == 1,
           "each covered fault keeps its net name and stuck value");
    const pattern::StilReadResult read = pattern::read_stil(pattern::write_stil(ir));
    expect(read.ok && read.ir == ir, "multiple annotations survive the STIL round trip");
}

void test_build() {
    const pattern::PatternIr ir = make_ir();
    expect(ir.pin_map == "logical-1", "the IR names the logical-1 pin map");
    expect(ir.signals.size() == 3, "the signal map holds the top-level ports");
    expect(ir.signals.size() == 3 && ir.signals[0].name == "d" &&
               ir.signals[0].direction == pattern::SignalDirection::Input &&
               ir.signals[0].pin == "d",
           "an input signal keeps its name and pin");
    expect(ir.signals.size() == 3 && ir.signals[2].name == "q_b" &&
               ir.signals[2].direction == pattern::SignalDirection::Output,
           "an output signal keeps its direction");

    expect(ir.timing_sets.size() == 2, "one timing set per capture group");
    expect(ir.timing_sets.size() == 2 && ir.timing_sets[0].name == "wft_0_0" &&
               ir.timing_sets[0].period == 10.0 && ir.timing_sets[0].rise == 0.0 &&
               ir.timing_sets[0].fall == 5.0 &&
               ir.timing_sets[0].clocks == std::vector<std::string>{"clk_a"},
           "a timing set carries the group's times and clock pulses");

    expect(ir.scan_chains.size() == 1 && ir.scan_chains[0].name == "chain0" &&
               ir.scan_chains[0].scan_in == "si" && ir.scan_chains[0].scan_out == "so" &&
               ir.scan_chains[0].cells == std::vector<std::string>{"n_b"},
           "the scan structure carries the chain and bit order");
    expect(ir.capture_hash == "5cbba349" && ir.masked_domains == std::vector<std::string>{"clk_a"},
           "the capture identity is carried");

    expect(ir.patterns.size() == 1, "one pattern is recorded");
    if (ir.patterns.size() == 1) {
        const pattern::IrPattern& item = ir.patterns[0];
        expect(item.id == 0 && item.coverage == 1 && item.detects.size() == 1 &&
                   item.detects[0].name == "n_b" && item.detects[0].stuck == 0,
               "the pattern annotation names its detected fault");
        expect(item.cycles.size() == 1, "the pattern records its graded cycle");
        if (item.cycles.size() == 1) {
            const pattern::Cycle& cycle = item.cycles[0];
            expect(cycle.timing_set == "wft_1_0" && cycle.group == 0,
                   "the cycle references the procedure's timing set");
            expect(cycle.drive[0] == sim::Logic4::One && cycle.drive[1] == sim::Logic4::X,
                   "input drive follows the recorded vector");
            expect(cycle.compare[2] == 1 && cycle.expected[2] == sim::Logic4::One &&
                       cycle.mask[2] == 0,
                   "a primary output is compared with its expected value");
        }
        expect(!item.frames.empty(), "the pattern carries the frame sequence");
        bool saw_load = false;
        bool saw_capture = false;
        bool saw_unload = false;
        for (const pattern::ScanFrame& frame : item.frames) {
            if (frame.phase == pattern::FramePhase::Load) {
                saw_load = true;
                expect(frame.bits == std::vector<std::string>{"n_b"},
                       "the load frame lists the PPI net in chain order");
            }
            if (frame.phase == pattern::FramePhase::Capture) {
                saw_capture = true;
                expect(frame.bits == std::vector<std::string>{"d"} && frame.mask[0] == 1 &&
                           frame.values[0] == sim::Logic4::X,
                       "a masked capture observation is X with its mask set");
            }
            if (frame.phase == pattern::FramePhase::Unload) {
                saw_unload = true;
                expect(frame.bits == std::vector<std::string>{"d"} && frame.mask[0] == 1,
                       "a masked unload bit is X with its mask set");
            }
        }
        expect(saw_load && saw_capture && saw_unload,
               "the frame sequence has load, capture and unload");
    }
}

void test_seeded_load_frame() {
    // A load frame carries the PPI values the pattern seeded, so its bits are not
    // all X, and the value survives the STIL round trip.
    const db::DesignDb database = make_database();
    scan::ChainMap map;
    scan::ScanChain chain;
    chain.name = "chain0";
    chain.cells = {gate_named(database, "n_b")};
    map.chains = {chain};
    scan::ScanView view;
    (void)scan::build_scan_view(map, database.flat(), view);

    dft::CaptureProcedure procedure;
    procedure.kind = dft::CaptureKind::Grouped;
    procedure.derived = false;
    dft::CaptureGroup group;
    group.timing.clocks = {"clk_a"};
    group.timing.period = 10.0;
    group.timing.edge = 0.0;
    group.timing.has_waveform = true;
    dft::CaptureCycle cycle;
    cycle.groups = {group};
    procedure.cycles = {cycle};
    const std::vector<scan::FrameClock> clocks = {
        {"clk_a", net_named(database, "clk_a")},
    };
    const std::vector<scan::ScanFrame> frames = scan::build_frames(procedure, view, clocks);
    pattern::PatternSet set;
    set.capture_hash = "5cbba349";
    pattern::Pattern item;
    item.id = 0;
    item.fault = sim::Fault{net_named(database, "n_b"), sim::StuckValue::Zero};
    item.fault_name = "n_b";
    item.ppi = {{"n_b", sim::Logic4::One}};
    item.observations = {{"q_b", sim::Logic4::One, pattern::kNoMaskCycle}};
    set.patterns = {item};
    const std::vector<sim::Fault> faults = {item.fault};

    const pattern::PatternIr ir =
        pattern::build_pattern_ir(database, procedure, map, frames, set, faults);
    expect(!ir.patterns.empty() && !ir.patterns[0].frames.empty(), "the seeded IR has frames");
    if (!ir.patterns.empty() && !ir.patterns[0].frames.empty()) {
        const pattern::ScanFrame& load = ir.patterns[0].frames[0];
        expect(load.phase == pattern::FramePhase::Load, "the first frame is the load frame");
        expect(load.values == std::vector<sim::Logic4>{sim::Logic4::One} && load.mask[0] == 0,
               "the load frame carries the recorded PPI value, not X");
    }
    const pattern::StilReadResult read = pattern::read_stil(pattern::write_stil(ir));
    expect(read.ok && read.ir == ir, "the seeded load frame survives the STIL round trip");
}

void test_round_trip() {
    const pattern::PatternIr ir = make_ir();
    const std::string text = pattern::write_stil(ir);
    expect(text.find("STIL 1.1;") == 0, "the writer starts with a STIL 1.1 header");
    expect(text.find("Signals {") != std::string::npos, "the STIL has a Signals block");
    expect(text.find("ScanChain chain0 {") != std::string::npos,
           "the STIL has the ScanStructures chain");
    expect(text.find("Pattern patterns {") != std::string::npos, "the STIL has a Pattern block");
    expect(text.find("V {") != std::string::npos && text.find("C {") != std::string::npos,
           "the STIL has drive and compare vectors");

    const pattern::StilReadResult read = pattern::read_stil(text);
    expect(read.ok, "the written STIL parses back");
    if (!read.ok) {
        std::cerr << "  reader error: " << read.line << '.' << read.column << ": " << read.error
                  << std::endl;
        return;
    }
    expect(read.kind == pattern::DocumentKind::Stil, "the document is STIL");
    expect(read.ir.capture_hash == ir.capture_hash, "the parsed IR keeps the capture hash");
    expect(read.ir.masked_domains == ir.masked_domains, "the parsed IR keeps the masked domains");
    expect(read.ir == ir, "the parsed IR is structurally equal to the source");
    expect(pattern::canonical_hash(read.ir) == pattern::canonical_hash(ir),
           "the canonical hash survives the round trip");
    expect(pattern::write_stil(read.ir) == text, "the second write is byte-identical");
}

void test_capture_identity_round_trip() {
    // The capture identity survives write_stil and read_stil with several
    // masked domains, names that need annotation escaping, and an empty hash,
    // and the parsed IR keeps the source's canonical hash.
    pattern::PatternIr ir = make_ir();
    ir.capture_hash = "";
    ir.masked_domains = {"clk_a", "clk-b", "clk c"};
    const pattern::PatternIr source = ir;
    const pattern::StilReadResult read = pattern::read_stil(pattern::write_stil(ir));
    expect(read.ok, "the escaped capture identity parses back");
    if (read.ok) {
        expect(read.ir.capture_hash == source.capture_hash,
               "an empty capture hash survives the round trip");
        expect(read.ir.masked_domains == source.masked_domains,
               "all masked domains survive the round trip");
        expect(read.ir == source, "the capture identity round trip is structurally equal");
        expect(pattern::canonical_hash(read.ir) == pattern::canonical_hash(source),
               "the parsed capture identity gives the source canonical hash");
    }

    pattern::PatternIr empty = make_ir();
    empty.masked_domains.clear();
    const pattern::StilReadResult empty_read = pattern::read_stil(pattern::write_stil(empty));
    expect(empty_read.ok && empty_read.ir.masked_domains.empty() && empty_read.ir == empty,
           "an empty masked-domain list survives the round trip");

    pattern::PatternIr changed_hash = source;
    changed_hash.capture_hash = "deadbeef";
    expect(pattern::canonical_hash(changed_hash) != pattern::canonical_hash(source),
           "a changed capture hash changes the canonical hash");
    pattern::PatternIr changed_domains = source;
    changed_domains.masked_domains = {"clk_a"};
    expect(pattern::canonical_hash(changed_domains) != pattern::canonical_hash(source),
           "changed masked domains change the canonical hash");
}

void test_hash_and_equality() {
    pattern::PatternIr a = make_ir();
    pattern::PatternIr b = a;
    expect(a == b, "a copy is structurally equal");
    expect(pattern::canonical_hash(a) == pattern::canonical_hash(b),
           "equal IRs share the canonical hash");

    b.patterns[0].cycles[0].drive[0] = sim::Logic4::Zero;
    expect(a != b, "a changed drive value breaks structural equality");
    expect(pattern::canonical_hash(a) != pattern::canonical_hash(b),
           "a changed drive value changes the canonical hash");

    pattern::PatternIr c = a;
    c.patterns[0].cycles[0].mask[0] = 1;
    expect(pattern::canonical_hash(a) != pattern::canonical_hash(c),
           "a changed mask changes the canonical hash");

    pattern::PatternIr d = a;
    d.timing_sets[0].strobe = 4.0;
    expect(pattern::canonical_hash(a) != pattern::canonical_hash(d),
           "a changed timing set changes the canonical hash");

    pattern::PatternIr e = a;
    e.signals[0].pin = "P1";
    expect(pattern::canonical_hash(a) != pattern::canonical_hash(e),
           "a changed pin map changes the canonical hash");

    pattern::PatternIr f = a;
    f.patterns[0].frames.back().mask.push_back(0);
    f.patterns[0].frames.back().bits.push_back({});
    f.patterns[0].frames.back().values.push_back(sim::Logic4::X);
    expect(pattern::canonical_hash(a) != pattern::canonical_hash(f),
           "a changed frame changes the canonical hash");
}

void test_validation() {
    pattern::PatternIr ir = make_ir();
    std::string reason;
    expect(pattern::valid_ir(ir, reason), "a built IR is valid");
    ir.patterns[0].cycles[0].compare.pop_back();
    expect(!pattern::valid_ir(ir, reason), "a short cycle vector is not valid");
}

void test_merged_patterns_round_trip() {
    // A compacted pattern set carries several patterns, each with several covered
    // faults, several cycles and a high-Z drive point. The whole set survives the
    // STIL round trip with structural equality and the same canonical hash.
    pattern::PatternIr ir = make_ir(true);
    pattern::IrPattern second = ir.patterns[0];
    second.id = 1;
    second.detects = {{std::string("q_b"), 1}};
    second.coverage = 1;
    pattern::Cycle second_cycle = second.cycles[0];
    second_cycle.drive[0] = sim::Logic4::Z;
    second_cycle.high_z[0] = 1;
    second_cycle.mask[1] = 1;
    second_cycle.expected[1] = sim::Logic4::X;
    second.cycles.push_back(second_cycle);
    ir.patterns.push_back(second);

    const std::string text = pattern::write_stil(ir);
    const pattern::StilReadResult read = pattern::read_stil(text);
    expect(read.ok, "a pattern set with several patterns parses back");
    if (!read.ok) {
        std::cerr << "  reader error: " << read.line << '.' << read.column << ": " << read.error
                  << std::endl;
        return;
    }
    expect(read.ir.patterns.size() == 2, "both patterns survive the round trip");
    expect(read.ir.patterns.size() == 2 && read.ir.patterns[0].detects.size() == 2 &&
               read.ir.patterns[0].coverage == 2,
           "the merged pattern keeps both covered faults and its coverage");
    expect(read.ir.patterns.size() == 2 && read.ir.patterns[1].cycles.size() == 2 &&
               read.ir.patterns[1].cycles[1].drive[0] == sim::Logic4::Z &&
               read.ir.patterns[1].cycles[1].high_z[0] == 1 &&
               read.ir.patterns[1].cycles[1].mask[1] == 1,
           "the masked cycle and high-Z flag survive the round trip");
    expect(read.ir == ir, "the parsed pattern set is structurally equal to the source");
    expect(pattern::canonical_hash(read.ir) == pattern::canonical_hash(ir),
           "the canonical hash survives the multi-pattern round trip");
    expect(pattern::write_stil(read.ir) == text,
           "the second write of the pattern set is byte-identical");
}

void test_spf() {
    const std::string spf = "STIL 1.1;\n"
                            "Signals {\n  a In;\n  y Out;\n}\n"
                            "Timing {\n  WaveformTable wft {\n    Period '10ns';\n"
                            "    Waveforms { }\n  }\n}\n"
                            "Procedures {\n  load { }\n}\n";
    const pattern::StilReadResult read = pattern::read_stil(spf);
    expect(read.ok, "a procedure file parses");
    expect(read.ok && read.kind == pattern::DocumentKind::Spf,
           "a document without a Pattern block is SPF");
    expect(read.ok && read.ir.signals.size() == 2, "the SPF signals parse");
    expect(read.ok && read.ir.patterns.empty(), "an SPF carries no patterns");
    const pattern::StilReadResult spf_only = pattern::read_spf(spf);
    expect(spf_only.ok && spf_only.kind == pattern::DocumentKind::Spf,
           "read_spf reads a procedure file");
    const pattern::StilReadResult refused = pattern::read_spf(pattern::write_stil(make_ir()));
    expect(!refused.ok, "read_spf refuses a document with a Pattern block");
}

void test_reader_errors() {
    {
        const pattern::StilReadResult result = pattern::read_stil("not stil\n");
        expect(!result.ok && !result.error.empty(), "a missing header is an error");
    }
    {
        const pattern::StilReadResult result =
            pattern::read_stil("STIL 1.1;\nSignals {\n  a In;\n");
        expect(!result.ok, "an unterminated Signals block is an error");
    }
    {
        const pattern::StilReadResult result =
            pattern::read_stil("STIL 1.1;\nSignals {\n  a Sideways;\n}\n");
        expect(!result.ok, "an unknown signal direction is an error");
    }
    {
        const pattern::StilReadResult result = pattern::read_stil(
            "STIL 1.1;\nSignals {\n  a In;\n}\nPattern p {\n  V { z = 0; }\n}\n");
        expect(!result.ok, "a vector naming an unknown signal is an error");
    }
    {
        const pattern::StilReadResult result =
            pattern::read_stil("STIL 1.1;\nSignals {\n  a In;\n  a Out;\n}\n");
        expect(!result.ok, "a duplicate signal is an error");
    }
    {
        const pattern::StilReadResult result = pattern::read_stil(
            "STIL 1.1;\nSignals {\n  a In;\n}\nPattern p {\n  C { a = 1; }\n}\n");
        expect(!result.ok, "a C block without a V block is an error");
    }
    {
        const pattern::StilReadResult result =
            pattern::read_stil("STIL 1.1;\nSignals {\n  a In;\n}\n/* open");
        expect(!result.ok, "an unterminated comment is an error");
    }
    {
        const pattern::StilReadResult result = pattern::read_stil("STIL 1.1;\nPattern");
        expect(!result.ok, "a truncated Pattern block is an error");
    }
}

void test_plain_stil() {
    // A hand-written STIL file without gmax annotations still yields an IR: the
    // vectors give the cycle, the waveform table gives the timing set name and
    // period, and a compare of X is a mask.
    const std::string text =
        "STIL 1.1;\n"
        "Signals {\n  a In;\n  y Out;\n  z Out;\n}\n"
        "Timing {\n  WaveformTable wft {\n    Period '20ns';\n    Waveforms { }\n  }\n}\n"
        "Pattern plain {\n  W wft;\n  V { a = 1; y = X; z = X; }\n"
        "  C { y = 0; z = X; }\n}\n";
    const pattern::StilReadResult read = pattern::read_stil(text);
    expect(read.ok, "a plain STIL subset parses");
    if (!read.ok) {
        std::cerr << "  reader error: " << read.line << '.' << read.column << ": " << read.error
                  << std::endl;
        return;
    }
    expect(read.kind == pattern::DocumentKind::Stil, "it is STIL");
    expect(read.ir.signals.size() == 3 && read.ir.signals[0].pin == "a",
           "a signal without a pin annotation uses its logical name");
    expect(read.ir.timing_sets.size() == 1 && read.ir.timing_sets[0].name == "wft" &&
               read.ir.timing_sets[0].period == 20.0,
           "the waveform table gives the timing set");
    expect(read.ir.patterns.size() == 1 && read.ir.patterns[0].cycles.size() == 1,
           "the Pattern block gives one pattern and one cycle");
    if (read.ir.patterns.size() == 1 && read.ir.patterns[0].cycles.size() == 1) {
        const pattern::Cycle& cycle = read.ir.patterns[0].cycles[0];
        expect(cycle.timing_set == "wft", "the cycle inherits the block's waveform table");
        expect(cycle.drive[0] == sim::Logic4::One, "the drive vector is read");
        expect(cycle.compare[1] == 1 && cycle.expected[1] == sim::Logic4::Zero &&
                   cycle.mask[1] == 0,
               "a compared known value is not masked");
        expect(cycle.compare[2] == 1 && cycle.mask[2] == 1 && cycle.expected[2] == sim::Logic4::X,
               "a compared X value is a mask");
    }
}

}  // namespace

int main() {
    test_build();
    test_multiple_detects();
    test_seeded_load_frame();
    test_round_trip();
    test_merged_patterns_round_trip();
    test_capture_identity_round_trip();
    test_hash_and_equality();
    test_validation();
    test_spf();
    test_reader_errors();
    test_plain_stil();
    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "stil: all cases passed" << std::endl;
    return 0;
}
