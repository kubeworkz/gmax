// ADR-010/ADR-013: the smallest pattern IR slice -- cycle, group, drive, mask and
// observation -- as a masked run records it. Library only: the report text is what
// a replay reads, so its shape, its mask placement and its determinism are what
// this pins.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

#include "core/pattern/pattern.h"
#include "core/report/report.h"

namespace pattern = gmax::pattern;
namespace report = gmax::report;
namespace sim = gmax::sim;

namespace {

int failures = 0;

void expect(const bool ok, const std::string_view what) {
    if (!ok) {
        std::cerr << "FAIL " << what << std::endl;
        ++failures;
    }
}

pattern::PatternSet make_set() {
    pattern::Pattern detected;
    detected.id = 1;
    detected.fault = sim::Fault{21, sim::StuckValue::Zero};
    detected.fault_name = "n_b";
    detected.cycle = 1;
    detected.group = 0;
    detected.drive = {{"clk_a", sim::Logic4::X}, {"d", sim::Logic4::One}};
    detected.observations = {{"q_a0", sim::Logic4::X, 0},
                             {"q_b", sim::Logic4::One, pattern::kNoMaskCycle}};

    pattern::PatternSet set;
    set.capture_hash = "5cbba349";
    set.masked_domains = {"clk_a"};
    set.patterns = {detected};
    return set;
}

}  // namespace

int main() {
    const pattern::PatternSet set = make_set();
    const std::string json = report::patterns_json(set);

    expect(json.find(R"J("schema":"gmax-patterns-1")J") != std::string::npos,
           "the pattern report names its schema");
    expect(json.find(R"J("masked_domains":["clk_a"])J") != std::string::npos,
           "the masked domain is recorded with the procedure hash");
    expect(json.find(R"J("id":1,"fault":{"net":21,"name":"n_b","stuck":0})J") != std::string::npos,
           "the pattern is keyed by the collapsed-fault index it proves");
    expect(json.find(R"J("cycle":1,"group":0)J") != std::string::npos,
           "the pattern names the cycle and group it compares in");
    expect(json.find(R"J({"name":"clk_a","value":"x"})J") != std::string::npos,
           "an unassigned input is a don't-care, never a substituted 0 or 1");
    expect(json.find(R"J({"name":"q_a0","expected":"x","masked":{"cycle":0}})J") !=
               std::string::npos,
           "a masked observation keeps the cycle that masked it");
    expect(json.find(R"J({"name":"q_b","expected":"1","masked":null})J") != std::string::npos,
           "an unmasked observation carries its expected value and no mask");
    expect(report::patterns_json(set) == json, "the report is deterministic");

    pattern::PatternSet empty;
    expect(report::patterns_json(empty).find(R"J("patterns":[])J") != std::string::npos,
           "a run with no pattern writes an empty list, not a missing field");

    if (failures != 0) {
        std::cerr << failures << " failure(s)" << std::endl;
        return 1;
    }
    std::cout << "pattern: all tests passed" << std::endl;
    return 0;
}
