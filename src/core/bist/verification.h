#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/bist/integration.h"
#include "core/bist/march.h"
#include "core/bist/sram.h"
#include "core/pattern/ir.h"

namespace gmax::bist {

// WP-516: BIST verification and BIST-mode ATE vectors. The verifier runs the
// selected March sequence over every instance with stuck-at, transition,
// coupling and word-line faults injected one at a time, compares the faulty
// signature and fail result with the clean run, and reports memory fault
// coverage as its own pool, separate from logic coverage. It also builds a
// canonical BIST-mode ATE pattern IR for the shared controller.

struct FaultClassCoverage {
    std::string kind;
    std::uint64_t injected = 0;
    std::uint64_t detected = 0;
};

struct InstanceVerification {
    BistInstance instance;
    bool clean_passed = false;
    std::uint32_t clean_signature = 0;
    std::vector<FaultClassCoverage> classes;
    std::uint64_t injected = 0;
    std::uint64_t detected = 0;
};

struct BistVerificationOptions {
    MarchSequence sequence = march_c_minus();
    double coverage_target = 0.95;
    bool include_ate_vectors = true;
};

struct BistVerificationReport {
    bool ok = false;
    std::vector<std::string> errors;
    std::string sequence;
    std::vector<InstanceVerification> instances;
    std::uint64_t memory_cells = 0;
    std::uint64_t injected = 0;
    std::uint64_t detected = 0;
    double memory_coverage = 0.0;
    double coverage_target = 0.95;
    bool coverage_met = false;
    std::vector<std::string> warnings;
    bool warning_closure = true;
    pattern::PatternIr vectors;
    std::uint32_t vector_hash = 0;
    bool vectors_valid = false;
    std::string vector_error;
};

BistVerificationReport verify_bist_design(const DesignBistPlan& plan,
                                          const BistVerificationOptions& options = {});

// Builds deterministic BIST-mode ATE patterns: reset, select one instance,
// start it, clock until the controller is done, and compare done/fail/signature
// on the final cycle. `results` must be the clean run for the same plan.
pattern::PatternIr build_bist_ate_patterns(const DesignBistPlan& plan,
                                           const MarchSequence& sequence,
                                           const std::vector<InstanceBistResult>& results);

std::string bist_verification_report_json(const BistVerificationReport& report);

}  // namespace gmax::bist
