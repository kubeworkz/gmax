#include "core/dft/capture_mask.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gmax::dft {
namespace {

using db::ConstraintClock;
using db::FlatNetlist;
using db::GateType;
using db::NetId;
using db::StringTable;

// Marks a net no masked domain reaches. Same value as pattern::kNoMaskCycle,
// which the pattern IR uses for an unmasked observation; the mask module does not
// depend on the IR.
constexpr std::uint32_t kUnmasked = 0xFFFFFFFFu;

bool state_holding(const GateType type) {
    return type == GateType::Dff || type == GateType::Dlat || type == GateType::ScanCell;
}

// A state element's second fanin is the clock or gate it samples, the order
// db::clock_gate_counts and the crossing pass already read.
NetId sampled_clock(const FlatNetlist& flat, const std::uint32_t gate) {
    const std::uint32_t begin = flat.fanin_begin[gate];
    return begin + 1 < flat.fanin_begin[gate + 1] ? flat.fanins[begin + 1] : db::kInvalidId;
}

NetId net_named(const FlatNetlist& flat, const StringTable& strings, const std::string& name) {
    if (name.empty()) {
        return db::kInvalidId;
    }
    for (NetId net = 0; net < flat.net_count(); ++net) {
        if (strings.at(flat.name_id[net]) == name) {
            return net;
        }
    }
    return db::kInvalidId;
}

// The net a declared clock drives is the domain key, as in db::clock_gate_counts.
NetId clock_net(const db::Constraints& constraints, const FlatNetlist& flat,
                const StringTable& strings, const std::string& name) {
    for (const ConstraintClock& clock : constraints.clocks) {
        if (clock.name == name) {
            return net_named(flat, strings, clock.source);
        }
    }
    return db::kInvalidId;
}

// One masked domain and the non-final cycle that declares it. The cycle travels
// with the domain because a pattern records the cycle a masked observation became
// X in (ADR-013 section 2).
struct MaskedDomain {
    std::string name;
    std::uint32_t cycle = 0;
};

}  // namespace

CaptureMask apply_capture_mask(const CaptureProcedure& procedure,
                               const db::Constraints& constraints, const db::FlatNetlist& flat,
                               const db::StringTable& strings,
                               const std::span<const db::NetId> observables) {
    CaptureMask mask;
    // Section 2 only asks about a domain a non-final cycle captures, so the final
    // cycle never masks anything and a stale entry there is ignored like the payload
    // ignores it.
    std::vector<MaskedDomain> domains;
    for (std::size_t c = 0; c + 1 < procedure.cycles.size(); ++c) {
        const CaptureCycle& cycle = procedure.cycles[c];
        for (const CaptureGroup& group : cycle.groups) {
            for (const std::string& clock : group.timing.clocks) {
                if (capture_intermediate_state(cycle, clock) == CaptureIntermediateState::Masked) {
                    domains.push_back({clock, static_cast<std::uint32_t>(c)});
                }
            }
        }
    }
    // Bytewise by name, then by cycle, so neither the payload nor the walk depends
    // on group order.
    const auto by_name = [](const MaskedDomain& left, const MaskedDomain& right) {
        return left.name != right.name ? left.name < right.name : left.cycle < right.cycle;
    };
    std::sort(domains.begin(), domains.end(), by_name);
    domains.erase(std::unique(domains.begin(), domains.end(),
                              [](const MaskedDomain& left, const MaskedDomain& right) {
                                  return left.name == right.name && left.cycle == right.cycle;
                              }),
                  domains.end());
    for (const MaskedDomain& domain : domains) {
        if (mask.domains.empty() || mask.domains.back() != domain.name) {
            mask.domains.push_back(domain.name);
        }
    }
    mask.observables.assign(observables.begin(), observables.end());
    if (mask.domains.empty()) {
        return mask;
    }

    // One consumer index for the whole walk: net -> the gates that read it.
    std::vector<std::vector<std::uint32_t>> consumers(flat.net_count());
    for (std::uint32_t gate = 0; gate < flat.gate_count(); ++gate) {
        for (std::uint32_t i = flat.fanin_begin[gate]; i < flat.fanin_begin[gate + 1]; ++i) {
            const NetId net = flat.fanins[i];
            if (net != db::kInvalidId && net < flat.net_count()) {
                consumers[net].push_back(gate);
            }
        }
    }

    // The masked value starts at every state element that samples the domain's
    // clock, latch included: a lockup latch carries the same value forward. Walk in
    // cycle order so the first mark of a net is its earliest masking cycle, and each
    // domain stops at state-holding gates because the model reads those as free
    // values.
    std::vector<MaskedDomain> walk = domains;
    std::sort(walk.begin(), walk.end(), [](const MaskedDomain& left, const MaskedDomain& right) {
        return left.cycle != right.cycle ? left.cycle < right.cycle : left.name < right.name;
    });
    std::vector<std::uint32_t> forced_cycle(flat.net_count(), kUnmasked);
    for (const MaskedDomain& domain : walk) {
        const NetId domain_net = clock_net(constraints, flat, strings, domain.name);
        if (domain_net == db::kInvalidId) {
            continue;
        }
        std::vector<NetId> pending;
        for (std::uint32_t gate = 0; gate < flat.gate_count(); ++gate) {
            if (!state_holding(flat.type[gate]) || sampled_clock(flat, gate) != domain_net) {
                continue;
            }
            const NetId held = flat.out_net[gate];
            if (forced_cycle[held] == kUnmasked) {
                forced_cycle[held] = domain.cycle;
                pending.push_back(held);
            }
        }
        while (!pending.empty()) {
            const NetId net = pending.back();
            pending.pop_back();
            for (const std::uint32_t gate : consumers[net]) {
                if (state_holding(flat.type[gate])) {
                    continue;
                }
                const NetId out = flat.out_net[gate];
                if (forced_cycle[out] == kUnmasked) {
                    forced_cycle[out] = domain.cycle;
                    pending.push_back(out);
                }
            }
        }
    }

    mask.observables.clear();
    for (const NetId net : observables) {
        if (net == db::kInvalidId || net >= flat.net_count() || forced_cycle[net] == kUnmasked) {
            mask.observables.push_back(net);
            continue;
        }
        mask.masked.push_back({net, forced_cycle[net]});
    }
    return mask;
}

}  // namespace gmax::dft
