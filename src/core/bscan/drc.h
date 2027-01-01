#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "core/bscan/cells.h"
#include "core/bscan/tap.h"
#include "core/db/design.h"
#include "core/dft/drc.h"

namespace gmax::bscan {

// WP-505: boundary-scan DRC. Four rules cover TAP pin conflicts, BSR
// reachability, chain integrity and instruction coverage. Waivers use the WP-103
// JSON shape and the same owner/reason/expiry/expiry-date rules, with BSC rule
// ids in place of the DFT ids.

const std::vector<drc::RuleInfo>& rule_table();
const drc::RuleInfo* find_rule(std::string_view id);

drc::WaiverLoadResult load_waivers(std::string_view text, std::string_view today);
drc::WaiverLoadResult load_waivers_file(const std::string& path, std::string_view today);

struct Report {
    std::vector<drc::Finding> findings;
    std::vector<drc::Finding> waived;
    std::size_t errors = 0;
    std::size_t warnings = 0;
    bool clean = true;
};

Report run_drc(const db::Design& design, const PackageMap& package, const TapConfig& tap,
               const std::vector<drc::Waiver>& waivers);
std::string report_json(const Report& report);
std::string report_table(const Report& report);

}  // namespace gmax::bscan
