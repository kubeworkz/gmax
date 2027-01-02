#pragma once

#include <string>

#include "core/pattern/ir.h"

namespace gmax::pattern {

// WP-211 slice: deterministic tester cycle/timing writer over the canonical
// pattern IR. The format is a stable text table for a generic tester: pin map,
// timing sets, cycle rows and scan frames. It adds no IR semantics.
struct TesterOptions {
    std::string header = "gmax-tester-1";
    std::string time_unit = "ns";
};

std::string write_tester_cycles(const PatternIr& ir, const TesterOptions& options = {});

}  // namespace gmax::pattern
