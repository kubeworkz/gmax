#include "core/dft/drc.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/dft/capture.h"
#include "core/dft/capture_crossing.h"
#include "core/dft/scan_map.h"

namespace gmax::drc {
namespace {

using db::ConstraintClock;
using db::ConstraintFalsePath;
using db::FlatNetlist;
using db::GateId;
using db::GateType;
using db::NetId;
using db::StringTable;

bool is_state(const GateType type) {
    return type == GateType::Dff || type == GateType::Dlat || type == GateType::ScanCell;
}

bool is_edge_state(const GateType type) {
    return type == GateType::Dff || type == GateType::ScanCell;
}

// Combinational gates are the nodes Tarjan and the cone walks traverse.
// Sequential elements, black boxes, memory macros and the port markers are
// boundaries.
bool is_comb(const GateType type) {
    return type != GateType::Dff && type != GateType::Dlat && type != GateType::ScanCell &&
           type != GateType::Pi && type != GateType::Po && type != GateType::Blackbox &&
           type != GateType::Memory;
}

bool is_buffer(const GateType type) { return type == GateType::Buf || type == GateType::Not; }

std::string net_name(const FlatNetlist& flat, const StringTable& strings, const NetId net) {
    if (net == db::kInvalidId || net >= flat.net_count()) {
        return std::string();
    }
    const std::uint32_t name = flat.name_id[net];
    if (name >= strings.size()) {
        return std::string();
    }
    return std::string(strings.at(name));
}

db::NetId net_named(const FlatNetlist& flat, const StringTable& strings,
                    const std::string_view name) {
    if (name.empty()) {
        return db::kInvalidId;
    }
    for (NetId net = 0; net < flat.net_count(); ++net) {
        if (flat.name_id[net] < strings.size() && strings.at(flat.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

// A gate has no name in the flattened view, so the subject is its output net.
std::string gate_label(const FlatNetlist& flat, const StringTable& strings, const GateId gate) {
    if (flat.out_net[gate] != db::kInvalidId) {
        std::string name = net_name(flat, strings, flat.out_net[gate]);
        if (!name.empty()) {
            return name;
        }
    }
    return "gate#" + std::to_string(gate);
}

std::string source_of(const FlatNetlist& flat, const StringTable& strings, const NetId net) {
    if (net == db::kInvalidId || net >= flat.net_count()) {
        return std::string();
    }
    const db::SourceId id = flat.source_loc[net];
    if (id == db::kInvalidId || id >= flat.source_table.size()) {
        return std::string();
    }
    const FlatNetlist::SourceLocation& location = flat.source_table[id];
    if (location.line == 0) {
        return std::string();
    }
    std::string file;
    if (location.file != db::kInvalidId && location.file < strings.size()) {
        file = std::string(strings.at(location.file));
    }
    if (file.empty()) {
        return std::string();
    }
    return file + ":" + std::to_string(location.line);
}

NetId data_input(const FlatNetlist& flat, const GateId gate) {
    const std::uint32_t begin = flat.fanin_begin[gate];
    return begin < flat.fanin_begin[gate + 1] ? flat.fanins[begin] : db::kInvalidId;
}

// A DFF's and a scan cell's second fanin is the clock, the order the lead's
// other passes already read (db::clock_gate_counts).
NetId sampled_clock(const FlatNetlist& flat, const GateId gate) {
    if (!is_edge_state(flat.type[gate])) {
        return db::kInvalidId;
    }
    const std::uint32_t begin = flat.fanin_begin[gate];
    return begin + 1 < flat.fanin_begin[gate + 1] ? flat.fanins[begin + 1] : db::kInvalidId;
}

// The clock identity of a net: buffers and inverters do not make a new clock, so
// the walk goes through them; the first other driver (a port, a gating gate or
// an undriven net) names the clock.
NetId clock_root(const FlatNetlist& flat, NetId net) {
    for (std::uint32_t steps = 0; steps <= flat.gate_count(); ++steps) {
        if (net == db::kInvalidId || net >= flat.net_count()) {
            return db::kInvalidId;
        }
        const std::uint32_t driver = flat.driver[net];
        if (driver == db::kPrimaryInput || driver == db::kInvalidId) {
            return net;
        }
        if (!is_buffer(flat.type[driver])) {
            return net;
        }
        const std::uint32_t begin = flat.fanin_begin[driver];
        if (begin >= flat.fanin_begin[driver + 1]) {
            return net;
        }
        net = flat.fanins[begin];
    }
    return net;
}

// Union-find over net ids, used to put clocks that the SDC treats as one domain
// into one set: the clocks of one set_clock_groups row's group, and a generated
// clock with its master (architecture 8.3).
class UnionFind {
  public:
    UnionFind() = default;

    explicit UnionFind(const std::size_t size) : parent_(size) {
        for (std::size_t i = 0; i < size; ++i) {
            parent_[i] = i;
        }
    }

    std::size_t find(std::size_t item) {
        while (parent_[item] != item) {
            parent_[item] = parent_[parent_[item]];
            item = parent_[item];
        }
        return item;
    }

    void unite(const std::size_t a, const std::size_t b) {
        const std::size_t root_a = find(a);
        const std::size_t root_b = find(b);
        if (root_a != root_b) {
            // Smaller id wins, so the representative is deterministic.
            if (root_a < root_b) {
                parent_[root_b] = root_a;
            } else {
                parent_[root_a] = root_b;
            }
        }
    }

  private:
    std::vector<std::size_t> parent_;
};

NetId clock_source_net(const db::Constraints& constraints, const FlatNetlist& flat,
                       const StringTable& strings, const std::string& clock) {
    for (const ConstraintClock& declared : constraints.clocks) {
        if (declared.name == clock) {
            const std::string& source = declared.source.empty() ? declared.name : declared.source;
            const NetId net = net_named(flat, strings, source);
            if (net != db::kInvalidId) {
                return clock_root(flat, net);
            }
            return net_named(flat, strings, declared.name);
        }
    }
    return db::kInvalidId;
}

class Engine {
  public:
    Engine(const FlatNetlist& flat, const StringTable& strings, const db::Constraints& constraints,
           const db::Design* design, const scan::ChainMap& map, const Options& options)
        : flat_(flat), strings_(strings), constraints_(constraints), design_(design), map_(map),
          options_(options) {
        cell_chain_.assign(flat_.gate_count(), -1);
        cell_bit_.assign(flat_.gate_count(), 0);
        for (std::size_t chain = 0; chain < map_.chains.size(); ++chain) {
            const scan::ScanChain& entry = map_.chains[chain];
            for (std::size_t bit = 0; bit < entry.cells.size(); ++bit) {
                const GateId cell = entry.cells[bit];
                if (cell < flat_.gate_count() && cell_chain_[cell] < 0) {
                    cell_chain_[cell] = static_cast<std::int32_t>(chain);
                    cell_bit_[cell] = static_cast<std::uint32_t>(bit);
                }
            }
        }
        domains_ = UnionFind(flat_.net_count());
        for (const db::ConstraintClockGroup& row : constraints_.clock_groups) {
            for (const std::vector<std::string>& group : row.groups) {
                NetId first = db::kInvalidId;
                for (const std::string& clock : group) {
                    const NetId net = clock_source_net(constraints_, flat_, strings_, clock);
                    if (net == db::kInvalidId) {
                        continue;
                    }
                    if (first == db::kInvalidId) {
                        first = net;
                    } else {
                        domains_.unite(first, net);
                    }
                }
            }
        }
        for (const ConstraintClock& clock : constraints_.clocks) {
            if (!clock.generated || clock.master_clock.empty()) {
                continue;
            }
            const NetId master =
                clock_source_net(constraints_, flat_, strings_, clock.master_clock);
            const NetId slave = clock_source_net(constraints_, flat_, strings_, clock.name);
            if (master != db::kInvalidId && slave != db::kInvalidId) {
                domains_.unite(master, slave);
            }
        }
    }

    void run() {
        rule001();
        rule002();
        rule003();
        rule004();
        rule005();
        rule006();
        rule007();
        rule008();
        rule009();
        rule010();
        rule011();
        rule012();
        rule013();
        rule014();
        rule015();
        rule016();
        rule017();
        rule018();
        rule019();
        rule020();
    }

    std::vector<Finding> findings() const { return findings_; }

  private:
    void add(const std::string_view rule, std::string subject, std::string message,
             std::string source = std::string()) {
        const RuleInfo* info = find_rule(rule);
        Finding finding;
        finding.rule = std::string(rule);
        finding.severity = info == nullptr ? Severity::Error : info->severity;
        finding.subject = std::move(subject);
        finding.message = std::move(message);
        finding.auto_fix = info == nullptr ? "None" : std::string(info->auto_fix);
        finding.source = std::move(source);
        findings_.push_back(std::move(finding));
    }

    std::string chain_label(const std::size_t index) const {
        const scan::ScanChain& chain = map_.chains[index];
        if (!chain.name.empty()) {
            return "chain '" + chain.name + "'";
        }
        return "chain #" + std::to_string(index);
    }

    NetId cell_clock_root(const GateId gate) const {
        return clock_root(flat_, sampled_clock(flat_, gate));
    }

    // True when the two clock roots may not share a chain. An explicit SDC clock
    // group row that puts them in different groups separates them; otherwise the
    // union-find domain decides, so clocks grouped together (or a generated
    // clock with its master) are compatible and everything else is not.
    bool clocks_incompatible(const NetId a, const NetId b) {
        if (a == db::kInvalidId || b == db::kInvalidId || a == b) {
            return false;
        }
        for (const db::ConstraintClockGroup& row : constraints_.clock_groups) {
            std::size_t group_a = static_cast<std::size_t>(-1);
            std::size_t group_b = static_cast<std::size_t>(-1);
            for (std::size_t g = 0; g < row.groups.size(); ++g) {
                for (const std::string& clock : row.groups[g]) {
                    const NetId net = clock_source_net(constraints_, flat_, strings_, clock);
                    if (net == a) {
                        group_a = g;
                    }
                    if (net == b) {
                        group_b = g;
                    }
                }
            }
            if (group_a != static_cast<std::size_t>(-1) &&
                group_b != static_cast<std::size_t>(-1) && group_a != group_b) {
                return true;
            }
        }
        return domains_.find(a) != domains_.find(b);
    }

    // A false path whose endpoints are both objects (not [get_clocks]) excuses a
    // crossing between the launch gate's output and the capture gate's data net.
    bool false_path_excuses(const GateId launch, const GateId capture) const {
        const std::string launch_name = net_name(flat_, strings_, flat_.out_net[launch]);
        const std::string capture_name = net_name(flat_, strings_, data_input(flat_, capture));
        for (const ConstraintFalsePath& path : constraints_.false_paths) {
            const bool from_object =
                std::find(path.from.begin(), path.from.end(), launch_name) != path.from.end() &&
                std::find(path.from_clocks.begin(), path.from_clocks.end(), launch_name) ==
                    path.from_clocks.end();
            const bool to_object =
                std::find(path.to.begin(), path.to.end(), capture_name) != path.to.end() &&
                std::find(path.to_clocks.begin(), path.to_clocks.end(), capture_name) ==
                    path.to_clocks.end();
            if (from_object && to_object) {
                return true;
            }
        }
        return false;
    }

    // DFT001: every scan cell must be in a chain.
    void rule001() {
        for (GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            if (flat_.type[gate] != GateType::ScanCell || cell_chain_[gate] >= 0) {
                continue;
            }
            const NetId out = flat_.out_net[gate];
            const std::string name = gate_label(flat_, strings_, gate);
            add("DFT001", name, "scan cell '" + name + "' is not assigned to a scan chain",
                source_of(flat_, strings_, out));
        }
    }

    // DFT002: chain length skew above the configured limit.
    void rule002() {
        if (map_.chains.size() < 2) {
            return;
        }
        std::size_t longest = 0;
        std::size_t shortest = static_cast<std::size_t>(-1);
        std::size_t longest_index = 0;
        std::size_t shortest_index = 0;
        for (std::size_t index = 0; index < map_.chains.size(); ++index) {
            const std::size_t length = map_.chains[index].cells.size();
            if (length > longest) {
                longest = length;
                longest_index = index;
            }
            if (length < shortest) {
                shortest = length;
                shortest_index = index;
            }
        }
        if (longest == 0) {
            return;
        }
        const double skew = static_cast<double>(longest - shortest) / static_cast<double>(longest);
        if (skew > options_.max_chain_skew + 1e-12) {
            const std::string label = chain_label(longest_index);
            add("DFT002", label,
                "chain length skew is " + std::to_string(skew * 100.0) + "% (" + label + " has " +
                    std::to_string(longest) + " cells, " + chain_label(shortest_index) + " has " +
                    std::to_string(shortest) + "), above the " +
                    std::to_string(options_.max_chain_skew * 100.0) + "% limit");
        }
    }

    // DFT003: an edge-triggered launch flop feeding a capture flop of another
    // clock domain through combinational logic with no DLAT on the path and no
    // object false path excusing it.
    void rule003() {
        std::vector<std::vector<GateId>> consumers(flat_.net_count());
        for (GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            for (std::uint32_t i = flat_.fanin_begin[gate]; i < flat_.fanin_begin[gate + 1]; ++i) {
                const NetId net = flat_.fanins[i];
                if (net < consumers.size()) {
                    consumers[net].push_back(gate);
                }
            }
        }
        std::vector<std::pair<NetId, NetId>> reported;
        std::vector<std::uint32_t> visited(flat_.gate_count(), 0);
        std::uint32_t stamp = 0;
        for (GateId launch = 0; launch < flat_.gate_count(); ++launch) {
            if (!is_edge_state(flat_.type[launch])) {
                continue;
            }
            const NetId launch_clock = cell_clock_root(launch);
            const NetId q = flat_.out_net[launch];
            if (launch_clock == db::kInvalidId || q == db::kInvalidId) {
                continue;
            }
            ++stamp;
            std::vector<NetId> pending;
            pending.push_back(q);
            while (!pending.empty()) {
                const NetId net = pending.back();
                pending.pop_back();
                if (net >= consumers.size()) {
                    continue;
                }
                for (const GateId capture : consumers[net]) {
                    if (capture == launch || visited[capture] == stamp) {
                        continue;
                    }
                    visited[capture] = stamp;
                    const GateType type = flat_.type[capture];
                    if (type == GateType::Dlat) {
                        // A lockup latch on the route makes the crossing legal.
                        continue;
                    }
                    if (is_edge_state(type)) {
                        const NetId capture_clock = cell_clock_root(capture);
                        if (capture_clock == db::kInvalidId || capture_clock == launch_clock ||
                            false_path_excuses(launch, capture)) {
                            continue;
                        }
                        const auto key = std::make_pair(launch_clock, capture_clock);
                        if (std::find(reported.begin(), reported.end(), key) != reported.end()) {
                            continue;
                        }
                        reported.push_back(key);
                        const std::string capture_name = gate_label(flat_, strings_, capture);
                        const std::string launch_name = gate_label(flat_, strings_, launch);
                        const std::string launch_clock_name =
                            net_name(flat_, strings_, launch_clock);
                        const std::string capture_clock_name =
                            net_name(flat_, strings_, capture_clock);
                        add("DFT003", capture_clock_name,
                            "clock-domain crossing from '" + launch_name + "' (" +
                                launch_clock_name + ") to '" + capture_name + "' (" +
                                capture_clock_name + ") has no lockup latch",
                            source_of(flat_, strings_, data_input(flat_, capture)));
                        continue;
                    }
                    if (is_comb(type) && flat_.out_net[capture] != db::kInvalidId) {
                        pending.push_back(flat_.out_net[capture]);
                    }
                }
            }
        }
    }

    // DFT004: an asynchronous clear or preset that is not directly controlled
    // by a primary input or a tie cell is unsafe in test mode.
    void rule004() {
        for (GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            if (!is_state(flat_.type[gate])) {
                continue;
            }
            const std::pair<const char*, NetId> controls[] = {{"clear", flat_.async_clear[gate]},
                                                              {"preset", flat_.async_preset[gate]}};
            for (const auto& [kind, net] : controls) {
                if (net == db::kInvalidId || net >= flat_.net_count()) {
                    continue;
                }
                const std::uint32_t driver = flat_.driver[net];
                const bool tied =
                    driver != db::kPrimaryInput && driver != db::kInvalidId &&
                    (flat_.type[driver] == GateType::Tie0 || flat_.type[driver] == GateType::Tie1);
                if (driver == db::kPrimaryInput || tied) {
                    continue;
                }
                const std::string control_name = net_name(flat_, strings_, net);
                const std::string gate_name = gate_label(flat_, strings_, gate);
                add("DFT004", control_name,
                    "async " + std::string(kind) + " '" + control_name + "' of '" + gate_name +
                        "' is not controlled by a primary input or tie cell",
                    source_of(flat_, strings_, net));
            }
        }
    }

    // DFT005: the clock of a state element comes from a combinational gating
    // gate (anything other than a buffer) and is not bypassed in test mode.
    void rule005() {
        std::vector<NetId> reported;
        for (GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            if (!is_edge_state(flat_.type[gate])) {
                continue;
            }
            const NetId root = cell_clock_root(gate);
            if (root == db::kInvalidId || root >= flat_.net_count()) {
                continue;
            }
            const std::uint32_t driver = flat_.driver[root];
            if (driver == db::kPrimaryInput || driver == db::kInvalidId) {
                continue;
            }
            const GateType type = flat_.type[driver];
            if (type == GateType::Tie0 || type == GateType::Tie1 || is_buffer(type)) {
                continue;
            }
            if (std::find(reported.begin(), reported.end(), root) != reported.end()) {
                continue;
            }
            reported.push_back(root);
            const std::string clock_name = net_name(flat_, strings_, root);
            const std::string gate_name = gate_label(flat_, strings_, gate);
            add("DFT005", clock_name,
                "gated clock '" + clock_name + "' of '" + gate_name +
                    "' is not bypassed in test mode",
                source_of(flat_, strings_, root));
        }
    }

    // DFT006: combinational loops, one finding per strongly connected component
    // of the combinational gate graph (iterative Tarjan, so deep cones do not
    // exhaust the stack).
    void rule006() {
        const std::size_t count = flat_.gate_count();
        std::vector<std::vector<GateId>> adj(count);
        for (GateId gate = 0; gate < count; ++gate) {
            if (!is_comb(flat_.type[gate])) {
                continue;
            }
            for (std::uint32_t i = flat_.fanin_begin[gate]; i < flat_.fanin_begin[gate + 1]; ++i) {
                const std::uint32_t driver = flat_.driver[flat_.fanins[i]];
                if (driver != db::kPrimaryInput && driver != db::kInvalidId &&
                    is_comb(flat_.type[driver])) {
                    adj[driver].push_back(gate);
                }
            }
            std::sort(adj[gate].begin(), adj[gate].end());
            adj[gate].erase(std::unique(adj[gate].begin(), adj[gate].end()), adj[gate].end());
        }
        std::vector<std::int32_t> index(count, -1);
        std::vector<std::int32_t> low(count, 0);
        std::vector<char> on_stack(count, 0);
        std::vector<GateId> stack;
        std::int32_t next_index = 0;
        struct Frame {
            GateId gate = 0;
            std::size_t edge = 0;
        };
        for (GateId start = 0; start < count; ++start) {
            if (!is_comb(flat_.type[start]) || index[start] != -1) {
                continue;
            }
            std::vector<Frame> frames;
            frames.push_back({start, 0});
            index[start] = next_index;
            low[start] = next_index++;
            stack.push_back(start);
            on_stack[start] = 1;
            while (!frames.empty()) {
                Frame& frame = frames.back();
                const GateId gate = frame.gate;
                if (frame.edge < adj[gate].size()) {
                    const GateId next = adj[gate][frame.edge++];
                    if (index[next] == -1) {
                        index[next] = next_index;
                        low[next] = next_index++;
                        stack.push_back(next);
                        on_stack[next] = 1;
                        frames.push_back({next, 0});
                    } else if (on_stack[next] != 0) {
                        low[gate] = std::min(low[gate], index[next]);
                    }
                    continue;
                }
                frames.pop_back();
                if (!frames.empty()) {
                    low[frames.back().gate] = std::min(low[frames.back().gate], low[gate]);
                }
                if (low[gate] != index[gate]) {
                    continue;
                }
                std::vector<GateId> component;
                while (!stack.empty()) {
                    const GateId member = stack.back();
                    stack.pop_back();
                    on_stack[member] = 0;
                    component.push_back(member);
                    if (member == gate) {
                        break;
                    }
                }
                const bool self_loop =
                    std::find(adj[gate].begin(), adj[gate].end(), gate) != adj[gate].end();
                if (component.size() < 2 && !self_loop) {
                    continue;
                }
                std::vector<std::string> labels;
                labels.reserve(component.size());
                for (const GateId member : component) {
                    labels.push_back(gate_label(flat_, strings_, member));
                }
                std::sort(labels.begin(), labels.end());
                std::string list;
                for (std::size_t i = 0; i < labels.size(); ++i) {
                    list += (i == 0 ? "" : ", ") + labels[i];
                }
                add("DFT006", labels.front(), "combinational loop through: " + list,
                    source_of(flat_, strings_, flat_.out_net[component.front()]));
            }
        }
    }

    // DFT007: a black box whose output is not marked X-bounded.
    void rule007() {
        for (GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            if (flat_.type[gate] != GateType::Blackbox) {
                continue;
            }
            if ((flat_.flags[gate] & db::kFlagXSource) != 0) {
                continue;
            }
            const std::string name = gate_label(flat_, strings_, gate);
            add("DFT007", name, "black box '" + name + "' is not X-bounded",
                source_of(flat_, strings_, flat_.out_net[gate]));
        }
    }

    // DFT008: a net used as a gate input or top output that has no driver.
    void rule008() {
        std::vector<char> seen(flat_.net_count(), 0);
        auto report = [&](const NetId net) {
            if (net == db::kInvalidId || net >= flat_.net_count() || seen[net] != 0) {
                return;
            }
            if (flat_.driver[net] != db::kInvalidId) {
                return;
            }
            seen[net] = 1;
            const std::string name = net_name(flat_, strings_, net);
            add("DFT008", name, "net '" + name + "' is undriven", source_of(flat_, strings_, net));
        };
        for (GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            for (std::uint32_t i = flat_.fanin_begin[gate]; i < flat_.fanin_begin[gate + 1]; ++i) {
                report(flat_.fanins[i]);
            }
        }
        if (design_ != nullptr) {
            const db::Module* top = db::find_module(*design_, design_->top);
            if (top != nullptr) {
                for (const std::string& name : top->outputs) {
                    report(net_named(flat_, strings_, name));
                }
            }
        }
    }

    // DFT009: two drivers on one net, or a gate driving a primary input. The
    // flattened view has one driver slot per net, so the check reads the
    // hierarchical module list, which is where the conflict is visible.
    void rule009() {
        if (design_ == nullptr) {
            return;
        }
        for (const db::Module& module : design_->modules) {
            std::map<std::string, std::string> driven;
            for (const db::Gate& gate : module.gates) {
                if (gate.out.empty()) {
                    continue;
                }
                const auto found = driven.find(gate.out);
                if (found == driven.end()) {
                    driven.emplace(gate.out, gate.name);
                    continue;
                }
                add("DFT009", gate.out,
                    "net '" + gate.out + "' in module '" + module.name +
                        "' has multiple drivers: '" + found->second + "' and '" + gate.name + "'");
            }
            if (module.name == design_->top) {
                for (const std::string& input : module.inputs) {
                    const auto found = driven.find(input);
                    if (found != driven.end()) {
                        add("DFT009", input,
                            "primary input '" + input + "' is also driven by gate '" +
                                found->second + "'");
                    }
                }
            }
        }
    }

    std::vector<std::vector<GateId>> consumers_by_net() const {
        std::vector<std::vector<GateId>> consumers(flat_.net_count());
        for (GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            for (std::uint32_t i = flat_.fanin_begin[gate]; i < flat_.fanin_begin[gate + 1]; ++i) {
                const NetId net = flat_.fanins[i];
                if (net < consumers.size()) {
                    consumers[net].push_back(gate);
                }
            }
        }
        return consumers;
    }

    // True when a combinational gate blocks an X on its output: an AND/NAND
    // with a tied-0 input or an OR/NOR with a tied-1 input forces a constant.
    bool masks_x(const GateId gate) const {
        const GateType type = flat_.type[gate];
        if (type != GateType::And2 && type != GateType::Nand2 && type != GateType::Or2 &&
            type != GateType::Nor2) {
            return false;
        }
        const GateType neutral =
            (type == GateType::And2 || type == GateType::Nand2) ? GateType::Tie0 : GateType::Tie1;
        for (std::uint32_t i = flat_.fanin_begin[gate]; i < flat_.fanin_begin[gate + 1]; ++i) {
            const std::uint32_t driver = flat_.driver[flat_.fanins[i]];
            if (driver != db::kPrimaryInput && driver != db::kInvalidId &&
                flat_.type[driver] == neutral) {
                return true;
            }
        }
        return false;
    }

    // DFT010: an X source (a gate marked kFlagXSource that is not a black box)
    // reaches a scan cell's data input without a masking gate in between.
    void rule010() {
        const std::vector<std::vector<GateId>> consumers = consumers_by_net();
        std::vector<GateId> reached;
        std::vector<std::uint32_t> visited(flat_.gate_count(), 0);
        std::uint32_t stamp = 0;
        for (GateId source = 0; source < flat_.gate_count(); ++source) {
            if ((flat_.flags[source] & db::kFlagXSource) == 0 ||
                flat_.type[source] == GateType::Blackbox) {
                continue;
            }
            const NetId start = flat_.out_net[source];
            if (start == db::kInvalidId) {
                continue;
            }
            ++stamp;
            reached.clear();
            std::vector<NetId> pending;
            pending.push_back(start);
            while (!pending.empty()) {
                const NetId net = pending.back();
                pending.pop_back();
                if (net >= consumers.size()) {
                    continue;
                }
                for (const GateId consumer : consumers[net]) {
                    if (visited[consumer] == stamp) {
                        continue;
                    }
                    visited[consumer] = stamp;
                    const GateType type = flat_.type[consumer];
                    if (type == GateType::ScanCell) {
                        if (data_input(flat_, consumer) == net) {
                            reached.push_back(consumer);
                        }
                        continue;
                    }
                    if (is_state(type) || !is_comb(type)) {
                        continue;
                    }
                    if (masks_x(consumer)) {
                        continue;
                    }
                    if (flat_.out_net[consumer] != db::kInvalidId) {
                        pending.push_back(flat_.out_net[consumer]);
                    }
                }
            }
            if (reached.empty()) {
                continue;
            }
            std::vector<std::string> names;
            names.reserve(reached.size());
            for (const GateId cell : reached) {
                names.push_back(gate_label(flat_, strings_, cell));
            }
            std::sort(names.begin(), names.end());
            const std::string source_name = gate_label(flat_, strings_, source);
            add("DFT010", source_name,
                "X source '" + source_name + "' reaches scan cell D input '" + names.front() +
                    "' unmasked (" + std::to_string(names.size()) + " scan cell input(s))",
                source_of(flat_, strings_, start));
        }
    }

    // DFT011: the scan-enable net drives something other than a scan cell or a
    // scan D-input mux.
    void rule011() {
        if (map_.scan_enable.empty()) {
            return;
        }
        const NetId se = net_named(flat_, strings_, map_.scan_enable);
        if (se == db::kInvalidId) {
            return;
        }
        const std::vector<std::vector<GateId>> consumers = consumers_by_net();
        const auto mux_feeds_scan = [&](const GateId mux) {
            std::vector<NetId> pending;
            std::vector<char> seen(flat_.gate_count(), 0);
            if (flat_.out_net[mux] != db::kInvalidId) {
                pending.push_back(flat_.out_net[mux]);
            }
            while (!pending.empty()) {
                const NetId net = pending.back();
                pending.pop_back();
                if (net >= consumers.size()) {
                    continue;
                }
                for (const GateId consumer : consumers[net]) {
                    const GateType type = flat_.type[consumer];
                    if (type == GateType::ScanCell) {
                        if (data_input(flat_, consumer) == net) {
                            return true;
                        }
                        continue;
                    }
                    if (seen[consumer] != 0 || !is_comb(type) || masks_x(consumer)) {
                        continue;
                    }
                    seen[consumer] = 1;
                    if (flat_.out_net[consumer] != db::kInvalidId) {
                        pending.push_back(flat_.out_net[consumer]);
                    }
                }
            }
            return false;
        };
        for (const GateId consumer : consumers[se]) {
            const GateType type = flat_.type[consumer];
            if (type == GateType::ScanCell) {
                continue;
            }
            if (type == GateType::Mux2 && mux_feeds_scan(consumer)) {
                continue;
            }
            const std::string label = gate_label(flat_, strings_, consumer);
            add("DFT011", map_.scan_enable,
                "scan enable '" + map_.scan_enable + "' reaches non-scan logic at '" + label + "'",
                source_of(flat_, strings_, se));
        }
    }

    // DFT012: no scan-enable control, or one that is not a primary input.
    void rule012() {
        bool has_scan_cells = !map_.chains.empty();
        for (GateId gate = 0; gate < flat_.gate_count() && !has_scan_cells; ++gate) {
            if (flat_.type[gate] == GateType::ScanCell) {
                has_scan_cells = true;
            }
        }
        if (map_.scan_enable.empty()) {
            if (has_scan_cells) {
                add("DFT012", "scan_enable", "no scan-enable control is defined");
            }
            return;
        }
        const NetId se = net_named(flat_, strings_, map_.scan_enable);
        if (se == db::kInvalidId) {
            add("DFT012", map_.scan_enable,
                "scan enable '" + map_.scan_enable + "' names no net in the design");
            return;
        }
        if (flat_.driver[se] != db::kPrimaryInput) {
            add("DFT012", map_.scan_enable,
                "scan enable '" + map_.scan_enable +
                    "' is driven by internal logic, not a primary input port",
                source_of(flat_, strings_, se));
        }
    }

    // DFT013: a chain names a scan-in or scan-out pin that resolves to no net,
    // or a scan-in net that nothing drives.
    void rule013() {
        if (map_.derived) {
            return;
        }
        for (std::size_t index = 0; index < map_.chains.size(); ++index) {
            const scan::ScanChain& chain = map_.chains[index];
            const std::string label = chain_label(index);
            const std::pair<const char*, const std::string*> pins[] = {
                {"scan-in", &chain.scan_in}, {"scan-out", &chain.scan_out}};
            for (const auto& [kind, pin] : pins) {
                if (pin->empty()) {
                    continue;
                }
                const NetId net = net_named(flat_, strings_, *pin);
                const bool undriven =
                    kind[5] == 'i' && net != db::kInvalidId && flat_.driver[net] == db::kInvalidId;
                if (net == db::kInvalidId || undriven) {
                    add("DFT013", *pin,
                        std::string(kind) + " pin '" + *pin + "' of " + label + " is floating",
                        net == db::kInvalidId ? std::string() : source_of(flat_, strings_, net));
                }
            }
        }
    }

    // DFT014: a scan cell clocked by a net that the SDC does not define as a
    // test clock. Evaluated only when the database carries clocks to check.
    void rule014() {
        if (!constraints_.present || constraints_.clocks.empty()) {
            return;
        }
        std::vector<NetId> reported;
        for (GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            if (flat_.type[gate] != GateType::ScanCell) {
                continue;
            }
            const NetId root = cell_clock_root(gate);
            if (root == db::kInvalidId) {
                continue;
            }
            bool declared = false;
            for (const ConstraintClock& clock : constraints_.clocks) {
                const std::string& source = clock.source.empty() ? clock.name : clock.source;
                const std::string root_name = net_name(flat_, strings_, root);
                if (clock.name == root_name || source == root_name ||
                    clock_source_net(constraints_, flat_, strings_, clock.name) == root) {
                    declared = true;
                    break;
                }
            }
            if (declared) {
                continue;
            }
            if (std::find(reported.begin(), reported.end(), root) != reported.end()) {
                continue;
            }
            reported.push_back(root);
            const std::string clock_name = net_name(flat_, strings_, root);
            const std::string cell_name = gate_label(flat_, strings_, gate);
            add("DFT014", clock_name,
                "scan cell '" + cell_name + "' is clocked by '" + clock_name +
                    "', which is not a declared test clock",
                source_of(flat_, strings_, root));
        }
    }

    // DFT015: a bidirectional pin (a top-level input that is also a top-level
    // output) used as a chain scan-in or scan-out.
    void rule015() {
        if (design_ == nullptr) {
            return;
        }
        const db::Module* top = db::find_module(*design_, design_->top);
        if (top == nullptr) {
            return;
        }
        const auto is_input = [&](const std::string& name) {
            return std::find(top->inputs.begin(), top->inputs.end(), name) != top->inputs.end();
        };
        const auto is_output = [&](const std::string& name) {
            return std::find(top->outputs.begin(), top->outputs.end(), name) != top->outputs.end();
        };
        std::vector<std::string> reported;
        for (std::size_t index = 0; index < map_.chains.size(); ++index) {
            const scan::ScanChain& chain = map_.chains[index];
            for (const std::string* pin : {&chain.scan_in, &chain.scan_out}) {
                if (pin->empty() || !is_input(*pin) || !is_output(*pin)) {
                    continue;
                }
                if (std::find(reported.begin(), reported.end(), *pin) != reported.end()) {
                    continue;
                }
                reported.push_back(*pin);
                add("DFT015", *pin,
                    "bidirectional pin '" + *pin + "' is used as a scan I/O of " +
                        chain_label(index));
            }
        }
    }

    // DFT016: one chain holds cells of clock domains the SDC keeps apart (or
    // clocks the union-find puts in different domains).
    void rule016() {
        if (map_.derived) {
            return;
        }
        for (std::size_t index = 0; index < map_.chains.size(); ++index) {
            std::vector<NetId> clocks;
            for (const GateId cell : map_.chains[index].cells) {
                if (cell >= flat_.gate_count() || !is_edge_state(flat_.type[cell])) {
                    continue;
                }
                const NetId root = cell_clock_root(cell);
                if (root != db::kInvalidId &&
                    std::find(clocks.begin(), clocks.end(), root) == clocks.end()) {
                    clocks.push_back(root);
                }
            }
            bool mixed = false;
            for (std::size_t a = 0; a < clocks.size() && !mixed; ++a) {
                for (std::size_t b = a + 1; b < clocks.size() && !mixed; ++b) {
                    mixed = clocks_incompatible(clocks[a], clocks[b]);
                }
            }
            if (!mixed) {
                continue;
            }
            std::vector<std::string> names;
            names.reserve(clocks.size());
            for (const NetId clock : clocks) {
                names.push_back(net_name(flat_, strings_, clock));
            }
            std::sort(names.begin(), names.end());
            std::string list;
            for (std::size_t i = 0; i < names.size(); ++i) {
                list += (i == 0 ? "" : ", ") + names[i];
            }
            const std::string label = chain_label(index);
            add("DFT016", label, label + " mixes incompatible clock groups: " + list);
        }
    }

    // DFT017: a latch listed in a scan chain.
    void rule017() {
        for (GateId gate = 0; gate < flat_.gate_count(); ++gate) {
            if (flat_.type[gate] != GateType::Dlat || cell_chain_[gate] < 0) {
                continue;
            }
            const std::string name = gate_label(flat_, strings_, gate);
            add("DFT017", name,
                "latch '" + name + "' is in " +
                    chain_label(static_cast<std::size_t>(cell_chain_[gate])),
                source_of(flat_, strings_, flat_.out_net[gate]));
        }
    }

    // DFT018: a black box marked X-bounded still reaches a scan cell data input
    // or a top-level output through combinational logic with no masking gate.
    void rule018() {
        const std::vector<std::vector<GateId>> consumers = consumers_by_net();
        std::set<NetId> top_outputs;
        if (design_ != nullptr) {
            const db::Module* top = db::find_module(*design_, design_->top);
            if (top != nullptr) {
                for (const std::string& name : top->outputs) {
                    const NetId net = net_named(flat_, strings_, name);
                    if (net != db::kInvalidId) {
                        top_outputs.insert(net);
                    }
                }
            }
        }
        std::vector<std::uint32_t> visited(flat_.gate_count(), 0);
        std::uint32_t stamp = 0;
        for (GateId source = 0; source < flat_.gate_count(); ++source) {
            if (flat_.type[source] != GateType::Blackbox ||
                (flat_.flags[source] & db::kFlagXSource) == 0) {
                continue;
            }
            const NetId start = flat_.out_net[source];
            if (start == db::kInvalidId) {
                continue;
            }
            ++stamp;
            std::vector<std::string> observed;
            std::vector<NetId> pending;
            pending.push_back(start);
            while (!pending.empty()) {
                const NetId net = pending.back();
                pending.pop_back();
                if (top_outputs.count(net) != 0) {
                    observed.push_back(net_name(flat_, strings_, net));
                }
                if (net >= consumers.size()) {
                    continue;
                }
                for (const GateId consumer : consumers[net]) {
                    if (visited[consumer] == stamp) {
                        continue;
                    }
                    visited[consumer] = stamp;
                    const GateType type = flat_.type[consumer];
                    if (type == GateType::ScanCell) {
                        if (data_input(flat_, consumer) == net) {
                            observed.push_back(gate_label(flat_, strings_, consumer));
                        }
                        continue;
                    }
                    if (is_state(type) || !is_comb(type) || masks_x(consumer)) {
                        continue;
                    }
                    if (flat_.out_net[consumer] != db::kInvalidId) {
                        pending.push_back(flat_.out_net[consumer]);
                    }
                }
            }
            if (observed.empty()) {
                continue;
            }
            std::sort(observed.begin(), observed.end());
            observed.erase(std::unique(observed.begin(), observed.end()), observed.end());
            const std::string name = gate_label(flat_, strings_, source);
            add("DFT018", name,
                "X-bounded black box '" + name + "' reaches observation '" + observed.front() +
                    "' unmasked (" + std::to_string(observed.size()) + " observation(s))",
                source_of(flat_, strings_, start));
        }
    }

    // DFT019: a false path between two clocks that the capture procedure pulses
    // in different groups or cycles hides a capture edge (ADR-013 section 5).
    void rule019() {
        if (!constraints_.present || constraints_.false_paths.empty()) {
            return;
        }
        const dft::CaptureProcedure procedure = dft::resolve_capture_procedure(constraints_);
        const std::vector<dft::FalsePathWarning> warnings =
            dft::find_false_path_warnings(procedure, constraints_);
        for (const dft::FalsePathWarning& warning : warnings) {
            const std::string subject = warning.from_clock + " -> " + warning.to_clock;
            add("DFT019", subject,
                "false path at line " + std::to_string(warning.line) + " between clocks '" +
                    warning.from_clock + "' and '" + warning.to_clock + "' hides a capture clock",
                "line " + std::to_string(warning.line));
        }
    }

    // DFT020: a chain shorter than the minimum observable length.
    void rule020() {
        if (map_.derived) {
            return;
        }
        for (std::size_t index = 0; index < map_.chains.size(); ++index) {
            const std::size_t length = map_.chains[index].cells.size();
            if (length == 0 || length >= options_.min_chain_length) {
                continue;
            }
            const std::string label = chain_label(index);
            add("DFT020", label,
                label + " has " + std::to_string(length) +
                    " cell(s), below the minimum observable length of " +
                    std::to_string(options_.min_chain_length));
        }
    }

    const FlatNetlist& flat_;
    const StringTable& strings_;
    const db::Constraints& constraints_;
    const db::Design* design_;
    const scan::ChainMap& map_;
    Options options_;
    std::vector<std::int32_t> cell_chain_;
    std::vector<std::uint32_t> cell_bit_;
    UnionFind domains_;
    std::vector<Finding> findings_;
};

std::string json_escape(const std::string_view text) {
    std::string out;
    out.push_back('"');
    for (const char raw : text) {
        const auto character = static_cast<unsigned char>(raw);
        if (character == '"') {
            out += "\\\"";
        } else if (character == '\\') {
            out += "\\\\";
        } else if (character == '\n') {
            out += "\\n";
        } else if (character == '\r') {
            out += "\\r";
        } else if (character == '\t') {
            out += "\\t";
        } else if (character < 0x20) {
            constexpr char kHex[] = "0123456789abcdef";
            out += "\\u00";
            out.push_back(kHex[(character >> 4) & 0x0Fu]);
            out.push_back(kHex[character & 0x0Fu]);
        } else {
            out.push_back(raw);
        }
    }
    out.push_back('"');
    return out;
}

}  // namespace

std::string_view severity_name(const Severity severity) {
    return severity == Severity::Warning ? "warning" : "error";
}

const std::vector<RuleInfo>& rule_table() {
    static const std::vector<RuleInfo> table = {
        {"DFT001", "Scan cell not assigned to a chain", Severity::Error, "Assign or waive"},
        {"DFT002", "Chain length skew exceeds limit", Severity::Error, "Rebalance"},
        {"DFT003", "Clock-domain crossing without lockup latch", Severity::Error, "Insert lockup"},
        {"DFT004", "Async set/reset not controlled in test mode", Severity::Error,
         "Add test bypass"},
        {"DFT005", "Gated clock not bypassed in test mode", Severity::Error, "Insert test mux"},
        {"DFT006", "Combinational loop", Severity::Error, "None"},
        {"DFT007", "Black box not bounded/bypassed", Severity::Error, "Insert X-boundary"},
        {"DFT008", "Undriven input", Severity::Error, "Tie or waive"},
        {"DFT009", "Multiple drivers on a net", Severity::Error, "None"},
        {"DFT010", "X source reaches scan cell D or observation path unmasked", Severity::Error,
         "Insert mask/bypass"},
        {"DFT011", "Scan enable reaches non-scan logic", Severity::Warning, "Review"},
        {"DFT012", "No test-mode control or conflicting test port", Severity::Error, "None"},
        {"DFT013", "Chain input/output floating", Severity::Error, "None"},
        {"DFT014", "Scan cell clock is not a defined test clock", Severity::Error, "None"},
        {"DFT015", "Bidirectional pin used as scan I/O", Severity::Error, "None"},
        {"DFT016", "Chain mixes incompatible clock groups", Severity::Error, "Reassign"},
        {"DFT017", "Latch present in scan path", Severity::Error, "Bypass"},
        {"DFT018", "RAM/analog output not X-bounded", Severity::Warning, "Mask"},
        {"DFT019", "False path hides a capture clock", Severity::Warning, "Review"},
        {"DFT020", "Chain length below minimum observable threshold", Severity::Warning, "Merge"},
    };
    return table;
}

const RuleInfo* find_rule(const std::string_view id) {
    for (const RuleInfo& info : rule_table()) {
        if (info.id == id) {
            return &info;
        }
    }
    return nullptr;
}

Report run_drc(const db::FlatNetlist& flat, const db::StringTable& strings,
               const db::Constraints& constraints, const scan::ChainMap* map,
               const db::Design* design, const std::vector<Waiver>& waivers,
               const Options& options) {
    scan::ChainMap derived;
    const scan::ChainMap* active = map;
    if (active == nullptr) {
        derived = scan::derive_chain_map(flat);
        active = &derived;
    }
    Engine engine(flat, strings, constraints, design, *active, options);
    engine.run();
    std::vector<Finding> all = engine.findings();
    std::sort(all.begin(), all.end(), [](const Finding& left, const Finding& right) {
        if (left.rule != right.rule) {
            return left.rule < right.rule;
        }
        if (left.subject != right.subject) {
            return left.subject < right.subject;
        }
        return left.message < right.message;
    });

    Report report;
    report.options = options;
    for (Finding& finding : all) {
        bool matched = false;
        for (const Waiver& waiver : waivers) {
            if (waiver.rule != finding.rule) {
                continue;
            }
            if (!waiver.subject.empty() && waiver.subject != "*" &&
                waiver.subject != finding.subject) {
                continue;
            }
            finding.waived = true;
            finding.waiver_owner = waiver.owner;
            finding.waiver_reason = waiver.reason;
            finding.waiver_expiry = waiver.expiry;
            matched = true;
            break;
        }
        if (matched) {
            report.waived.push_back(std::move(finding));
            continue;
        }
        if (finding.severity == Severity::Error) {
            ++report.errors;
        } else {
            ++report.warnings;
        }
        report.findings.push_back(std::move(finding));
    }
    report.clean = report.errors == 0;
    return report;
}

std::string report_json(const Report& report) {
    std::ostringstream out;
    out << "{\"schema\":\"gmax.drc/1\",\"clean\":" << (report.clean ? "true" : "false")
        << ",\"summary\":{\"errors\":" << report.errors << ",\"warnings\":" << report.warnings
        << ",\"waived\":" << report.waived.size() << ",\"findings\":" << report.findings.size()
        << "},\"options\":{\"max_chain_skew\":" << report.options.max_chain_skew
        << ",\"min_chain_length\":" << report.options.min_chain_length << "},\"findings\":[";
    for (std::size_t i = 0; i < report.findings.size(); ++i) {
        const Finding& finding = report.findings[i];
        out << (i == 0 ? "" : ",") << "{\"rule\":" << json_escape(finding.rule)
            << ",\"severity\":" << json_escape(severity_name(finding.severity))
            << ",\"subject\":" << json_escape(finding.subject)
            << ",\"message\":" << json_escape(finding.message)
            << ",\"auto_fix\":" << json_escape(finding.auto_fix)
            << ",\"source\":" << json_escape(finding.source) << '}';
    }
    out << "],\"waived\":[";
    for (std::size_t i = 0; i < report.waived.size(); ++i) {
        const Finding& finding = report.waived[i];
        out << (i == 0 ? "" : ",") << "{\"rule\":" << json_escape(finding.rule)
            << ",\"severity\":" << json_escape(severity_name(finding.severity))
            << ",\"subject\":" << json_escape(finding.subject)
            << ",\"message\":" << json_escape(finding.message)
            << ",\"auto_fix\":" << json_escape(finding.auto_fix)
            << ",\"source\":" << json_escape(finding.source)
            << ",\"owner\":" << json_escape(finding.waiver_owner)
            << ",\"reason\":" << json_escape(finding.waiver_reason)
            << ",\"expiry\":" << json_escape(finding.waiver_expiry) << '}';
    }
    out << "]}\n";
    return out.str();
}

std::string report_table(const Report& report) {
    const auto pad = [](std::string text, const std::size_t width) {
        while (text.size() < width) {
            text.push_back(' ');
        }
        return text;
    };
    std::ostringstream out;
    out << pad("rule", 8) << pad("severity", 10) << pad("subject", 24) << pad("auto-fix", 18)
        << "message\n";
    for (const Finding& finding : report.findings) {
        out << pad(finding.rule, 8) << pad(std::string(severity_name(finding.severity)), 10)
            << pad(finding.subject, 24) << pad(finding.auto_fix, 18) << finding.message;
        if (!finding.source.empty()) {
            out << " [" << finding.source << ']';
        }
        out << '\n';
    }
    for (const Finding& finding : report.waived) {
        out << pad(finding.rule, 8) << pad("waived", 10) << pad(finding.subject, 24)
            << pad(finding.auto_fix, 18) << finding.message << " [waived by "
            << finding.waiver_owner << " until " << finding.waiver_expiry << "]\n";
    }
    out << "errors: " << report.errors << ", warnings: " << report.warnings
        << ", waived: " << report.waived.size() << ", clean: " << (report.clean ? "yes" : "no")
        << '\n';
    return out.str();
}

}  // namespace gmax::drc
