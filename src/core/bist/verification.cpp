#include "core/bist/verification.h"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#include "core/bist/sram.h"
#include "core/pattern/ir.h"

namespace gmax::bist {
namespace {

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

std::vector<std::string> kinds() { return {"stuck-at", "transition", "coupling", "word-line"}; }

std::vector<MemoryFault> faults_for_class(const MemoryShape shape, const std::string& kind) {
    std::vector<MemoryFault> faults;
    if (!shape.valid()) {
        return faults;
    }
    if (kind == "stuck-at") {
        faults.push_back(stuck_at_fault(0, 0, 0));
        faults.push_back(stuck_at_fault(0, 0, 1));
    } else if (kind == "transition") {
        faults.push_back(transition_fault(0, 0, 0));
        faults.push_back(transition_fault(0, 0, 1));
    } else if (kind == "coupling") {
        const bool have_victim = shape.words() > 1 || shape.data_bits > 1;
        if (have_victim) {
            const std::uint32_t victim_address = shape.words() > 1 ? 1u : 0u;
            const std::uint32_t victim_bit = shape.data_bits > 1 ? 1u : 0u;
            faults.push_back(
                coupling_fault(0, 0, victim_address, victim_bit, CouplingEffect::Inversion));
        }
    } else if (kind == "word-line") {
        faults.push_back(word_line_fault(0, WordLineMode::StuckOpen));
        if (shape.words() > 1) {
            faults.push_back(word_line_fault(1, WordLineMode::StuckHigh));
        }
    }
    return faults;
}

bool detected_by(const MarchResult& clean, const MarchResult& faulty) {
    if (!faulty.ok) {
        return false;
    }
    return !faulty.passed || faulty.signature != clean.signature;
}

pattern::Signal input_signal(const std::string& name) {
    return {name, pattern::SignalDirection::Input, name};
}

pattern::Signal output_signal(const std::string& name) {
    return {name, pattern::SignalDirection::Output, name};
}

pattern::Cycle make_cycle(const std::string& timing, const std::size_t width) {
    pattern::Cycle cycle;
    cycle.timing_set = timing;
    cycle.drive.assign(width, sim::Logic4::X);
    cycle.expected.assign(width, sim::Logic4::X);
    cycle.compare.assign(width, 0);
    cycle.mask.assign(width, 0);
    cycle.high_z.assign(width, 0);
    return cycle;
}

}  // namespace

BistVerificationReport verify_bist_design(const DesignBistPlan& plan,
                                          const BistVerificationOptions& options) {
    BistVerificationReport report;
    report.sequence = options.sequence.name;
    report.coverage_target = options.coverage_target;
    if (!plan.ok) {
        report.errors = plan.errors;
        return report;
    }
    report.ok = true;

    std::vector<InstanceBistResult> clean_results;
    for (const BistInstance& instance : plan.instances) {
        InstanceVerification item;
        item.instance = instance;
        report.memory_cells += instance.shape.words() * instance.shape.data_bits;
        SramMemory clean_memory(SramMacro{instance.macro, instance.shape, instance.pins});
        const MarchResult clean = run_march(options.sequence, instance.shape, clean_memory);
        if (!clean.ok) {
            report.errors.push_back(instance.path + ": " + clean.error);
            report.ok = false;
            continue;
        }
        item.clean_passed = clean.passed;
        item.clean_signature = clean.signature;
        clean_results.push_back(InstanceBistResult{
            instance.path, instance.macro, instance.shape, true, clean.passed, clean.signature,
            clean.operations, clean.read_operations, clean.mismatches});
        if (!clean.passed) {
            report.errors.push_back(instance.path + ": clean run failed");
            report.ok = false;
        }
        for (const std::string& kind : kinds()) {
            FaultClassCoverage coverage;
            coverage.kind = kind;
            const std::vector<MemoryFault> faults = faults_for_class(instance.shape, kind);
            for (const MemoryFault& fault : faults) {
                SramMemory memory(SramMacro{instance.macro, instance.shape, instance.pins});
                memory.add_fault(fault);
                const MarchResult result = run_march(options.sequence, instance.shape, memory);
                ++coverage.injected;
                if (detected_by(clean, result)) {
                    ++coverage.detected;
                }
            }
            item.injected += coverage.injected;
            item.detected += coverage.detected;
            report.injected += coverage.injected;
            report.detected += coverage.detected;
            if (coverage.injected > 0 &&
                static_cast<double>(coverage.detected) <
                    options.coverage_target * static_cast<double>(coverage.injected)) {
                std::ostringstream message;
                message << instance.path << ": " << kind << " coverage " << coverage.detected << "/"
                        << coverage.injected << " is below " << options.coverage_target;
                report.warnings.push_back(message.str());
            }
            item.classes.push_back(std::move(coverage));
        }
        report.instances.push_back(std::move(item));
    }
    if (report.injected > 0) {
        report.memory_coverage =
            static_cast<double>(report.detected) / static_cast<double>(report.injected);
    } else if (report.ok) {
        report.memory_coverage = 1.0;
    }
    report.coverage_met = report.ok && report.warnings.empty();
    report.warning_closure = report.warnings.empty();

    if (options.include_ate_vectors) {
        report.vectors = build_bist_ate_patterns(plan, options.sequence, clean_results);
        std::string reason;
        report.vectors_valid = pattern::valid_ir(report.vectors, reason);
        if (!report.vectors_valid) {
            report.vector_error = reason;
            report.errors.push_back("BIST ATE vectors are invalid: " + reason);
            report.ok = false;
        } else {
            report.vector_hash = pattern::canonical_hash(report.vectors);
        }
    }
    return report;
}

pattern::PatternIr build_bist_ate_patterns(const DesignBistPlan& plan,
                                           const MarchSequence& sequence,
                                           const std::vector<InstanceBistResult>& results) {
    (void)sequence;
    pattern::PatternIr ir;
    ir.capture_hash = "bist-ate-1";
    std::vector<std::string> names;
    const auto add_input = [&](const std::string& name) {
        ir.signals.push_back(input_signal(name));
        names.push_back(name);
    };
    const auto add_output = [&](const std::string& name) {
        ir.signals.push_back(output_signal(name));
        names.push_back(name);
    };
    add_input("clk");
    add_input("rst_n");
    add_input("bist_en");
    add_input("bist_start");
    for (std::uint32_t bit = 0; bit < plan.select_bits; ++bit) {
        add_input("bist_sel[" + std::to_string(bit) + "]");
    }
    add_output("bist_done");
    add_output("bist_fail");
    for (std::uint32_t bit = 0; bit < 32; ++bit) {
        add_output("bist_signature[" + std::to_string(bit) + "]");
    }
    const auto signal_index = [&](const std::string& name) -> std::size_t {
        for (std::size_t index = 0; index < names.size(); ++index) {
            if (names[index] == name) {
                return index;
            }
        }
        return names.size();
    };
    pattern::TimingSet timing;
    timing.name = "bist_cycle";
    timing.period = 100.0;
    timing.rise = 0.0;
    timing.fall = 50.0;
    timing.strobe = 70.0;
    timing.clocks = {"clk"};
    ir.timing_sets = {timing};

    const std::size_t width = ir.signals.size();
    for (std::size_t instance_index = 0; instance_index < plan.instances.size(); ++instance_index) {
        pattern::IrPattern item;
        item.id = static_cast<std::uint32_t>(instance_index + 1);
        item.coverage = 0;
        const auto make = [&](const sim::Logic4 clk, const sim::Logic4 rst_n, const sim::Logic4 en,
                              const sim::Logic4 start, const std::uint32_t select) {
            pattern::Cycle cycle = make_cycle(timing.name, width);
            cycle.drive[signal_index("clk")] = clk;
            cycle.drive[signal_index("rst_n")] = rst_n;
            cycle.drive[signal_index("bist_en")] = en;
            cycle.drive[signal_index("bist_start")] = start;
            for (std::uint32_t bit = 0; bit < plan.select_bits; ++bit) {
                cycle.drive[signal_index("bist_sel[" + std::to_string(bit) + "]")] =
                    ((select >> bit) & 1u) != 0 ? sim::Logic4::One : sim::Logic4::Zero;
            }
            return cycle;
        };
        item.cycles.push_back(
            make(sim::Logic4::Zero, sim::Logic4::Zero, sim::Logic4::Zero, sim::Logic4::Zero, 0));
        item.cycles.push_back(
            make(sim::Logic4::One, sim::Logic4::Zero, sim::Logic4::Zero, sim::Logic4::Zero, 0));
        item.cycles.push_back(make(sim::Logic4::Zero, sim::Logic4::One, sim::Logic4::One,
                                   sim::Logic4::Zero, static_cast<std::uint32_t>(instance_index)));
        item.cycles.push_back(make(sim::Logic4::One, sim::Logic4::One, sim::Logic4::One,
                                   sim::Logic4::One, static_cast<std::uint32_t>(instance_index)));
        item.cycles.push_back(make(sim::Logic4::Zero, sim::Logic4::One, sim::Logic4::One,
                                   sim::Logic4::Zero, static_cast<std::uint32_t>(instance_index)));

        std::uint32_t cycles = 4;
        if (instance_index < results.size()) {
            cycles = static_cast<std::uint32_t>(results[instance_index].operations +
                                                results[instance_index].read_operations + 2);
        }
        for (std::uint32_t step = 0; step < cycles; ++step) {
            item.cycles.push_back(make(sim::Logic4::Zero, sim::Logic4::One, sim::Logic4::One,
                                       sim::Logic4::Zero,
                                       static_cast<std::uint32_t>(instance_index)));
            item.cycles.push_back(make(sim::Logic4::One, sim::Logic4::One, sim::Logic4::One,
                                       sim::Logic4::Zero,
                                       static_cast<std::uint32_t>(instance_index)));
        }
        // Final compare cycle: done high, fail low, clean signature on the output pins.
        pattern::Cycle final_cycle =
            make(sim::Logic4::One, sim::Logic4::One, sim::Logic4::One, sim::Logic4::Zero,
                 static_cast<std::uint32_t>(instance_index));
        const auto compare_output = [&](const std::string& name, const sim::Logic4 value) {
            const std::size_t index = signal_index(name);
            final_cycle.expected[index] = value;
            final_cycle.compare[index] = 1;
        };
        compare_output("bist_done", sim::Logic4::One);
        compare_output("bist_fail", sim::Logic4::Zero);
        const std::uint32_t signature =
            instance_index < results.size() ? results[instance_index].signature : 0u;
        for (std::uint32_t bit = 0; bit < 32; ++bit) {
            compare_output("bist_signature[" + std::to_string(bit) + "]",
                           ((signature >> bit) & 1u) != 0 ? sim::Logic4::One : sim::Logic4::Zero);
        }
        item.cycles.push_back(std::move(final_cycle));
        ir.patterns.push_back(std::move(item));
    }
    return ir;
}

std::string bist_verification_report_json(const BistVerificationReport& report) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax-bist-verification-1\""
        << ",\"ok\":" << (report.ok ? "true" : "false") << ",\"sequence\":\""
        << escape_json(report.sequence) << "\""
        << ",\"instances\":[";
    for (std::size_t index = 0; index < report.instances.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        const InstanceVerification& item = report.instances[index];
        out << "{\"path\":\"" << escape_json(item.instance.path) << "\",\"macro\":\""
            << escape_json(item.instance.macro)
            << "\",\"address_bits\":" << item.instance.shape.address_bits
            << ",\"data_bits\":" << item.instance.shape.data_bits
            << ",\"clean_passed\":" << (item.clean_passed ? "true" : "false")
            << ",\"clean_signature\":\"" << hex32(item.clean_signature) << "\",\"classes\":[";
        for (std::size_t class_index = 0; class_index < item.classes.size(); ++class_index) {
            if (class_index != 0) {
                out << ',';
            }
            const FaultClassCoverage& coverage = item.classes[class_index];
            out << "{\"kind\":\"" << coverage.kind << "\",\"injected\":" << coverage.injected
                << ",\"detected\":" << coverage.detected << "}";
        }
        out << "],\"injected\":" << item.injected << ",\"detected\":" << item.detected << "}";
    }
    out << "],\"memory_coverage\":{\"pool\":\"memory\",\"cells\":" << report.memory_cells
        << ",\"injected\":" << report.injected << ",\"detected\":" << report.detected
        << ",\"coverage\":" << report.memory_coverage << ",\"target\":" << report.coverage_target
        << ",\"met\":" << (report.coverage_met ? "true" : "false") << "},\"logic_coverage\":null"
        << ",\"warnings\":[";
    for (std::size_t index = 0; index < report.warnings.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        out << '"' << escape_json(report.warnings[index]) << '"';
    }
    out << "],\"warning_closure\":" << (report.warning_closure ? "true" : "false")
        << ",\"ate_vectors\":{\"patterns\":" << report.vectors.patterns.size()
        << ",\"signals\":" << report.vectors.signals.size()
        << ",\"valid\":" << (report.vectors_valid ? "true" : "false") << ",\"hash\":\""
        << hex32(report.vector_hash) << "\"}";
    if (!report.errors.empty()) {
        out << ",\"errors\":[";
        for (std::size_t index = 0; index < report.errors.size(); ++index) {
            if (index != 0) {
                out << ',';
            }
            out << '"' << escape_json(report.errors[index]) << '"';
        }
        out << "]";
    }
    out << "}\n";
    return out.str();
}

}  // namespace gmax::bist
