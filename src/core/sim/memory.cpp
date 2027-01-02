#include "core/sim/memory.h"

#include <algorithm>
#include <map>
#include <numeric>
#include <utility>
#include <vector>

namespace gmax::sim {
namespace {

bool is_stateful(const db::GateType type) {
    return type == db::GateType::Dff || type == db::GateType::Dlat ||
           type == db::GateType::ScanCell;
}

bool is_source_or_state(const db::GateType type) {
    return type == db::GateType::Pi || is_stateful(type);
}

// A state-holding gate or an opaque macro boundary cuts the combinational level
// order. MEMORY and BLACKBOX outputs are not functions of the same cycle's
// inputs, so their fanin levels do not have to precede the consumer's level.
bool is_sequential_boundary(const db::GateType type) {
    return is_stateful(type) || type == db::GateType::Memory || type == db::GateType::Blackbox;
}

std::string parent_of(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

const db::Module* module_named(const db::Design& design, const std::string& name) {
    for (const db::Module& module : design.modules) {
        if (module.name == name) {
            return &module;
        }
    }
    return nullptr;
}

bool fanin_net(const db::Gate& gate, const db::FlatNetlist& flat, const db::GateId gate_id,
               const std::string& pin, const std::size_t role_position, db::NetId& out) {
    const std::uint32_t begin = flat.fanin_begin[gate_id];
    for (std::size_t index = 0; index < gate.fanins.size(); ++index) {
        if (gate.fanins[index] == pin) {
            out = flat.fanins[begin + index];
            return true;
        }
    }
    // WP-515 collars replace the MEMORY gate pin fanins with internal collar
    // nets. The macro pin order is fixed (clock, enable, write-enable, address,
    // write-data), so fall back to the role position.
    if (role_position < gate.fanins.size()) {
        out = flat.fanins[begin + role_position];
        return true;
    }
    return false;
}

}  // namespace

const db::FlatNetlist& MemorySimulator::netlist() const { return *netlist_; }

bist::SramMemory* MemorySimulator::model(const std::string_view macro_name) {
    for (ModelEntry& entry : models_) {
        if (entry.name == macro_name) {
            return &entry.memory;
        }
    }
    return nullptr;
}

const bist::SramMemory* MemorySimulator::model(const std::string_view macro_name) const {
    for (const ModelEntry& entry : models_) {
        if (entry.name == macro_name) {
            return &entry.memory;
        }
    }
    return nullptr;
}

bist::SramMemory* MemorySimulator::model_for_instance(const std::string_view instance_path) {
    for (ModelEntry& entry : models_) {
        if (entry.instance == instance_path) {
            return &entry.memory;
        }
    }
    return nullptr;
}

const bist::SramMemory*
MemorySimulator::model_for_instance(const std::string_view instance_path) const {
    for (const ModelEntry& entry : models_) {
        if (entry.instance == instance_path) {
            return &entry.memory;
        }
    }
    return nullptr;
}

std::vector<std::string> MemorySimulator::instance_paths() const {
    std::vector<std::string> paths;
    paths.reserve(models_.size());
    for (const ModelEntry& entry : models_) {
        paths.push_back(entry.instance);
    }
    return paths;
}

db::Status MemorySimulator::create(const db::DesignDb& database, MemorySimulator& out) {
    out = MemorySimulator{};
    const db::FlatNetlist& flat = database.flat();
    const db::Design& design = database.design();
    const std::size_t gates = flat.gate_count();
    if (flat.fanin_begin.size() != gates + 1 || flat.out_net.size() != gates ||
        flat.driver.size() != flat.name_id.size() || flat.fanin_begin.empty() ||
        static_cast<std::size_t>(flat.fanin_begin.back()) > flat.fanins.size()) {
        return db::Status::failure(db::Error::BadPayload,
                                   "simulation arrays do not match the flat netlist");
    }

    for (const db::MemoryMacro& macro : database.memories()) {
        if (!db::valid_memory_macro(macro)) {
            return db::Status::failure(db::Error::BadPayload, "attached macro '" + macro.name +
                                                                  "' has no behavioural model");
        }
    }

    std::map<std::string, std::vector<const db::Instance*>> children;
    for (const db::Instance& instance : design.instances) {
        children[parent_of(instance.path)].push_back(&instance);
    }
    for (auto& entry : children) {
        std::sort(entry.second.begin(), entry.second.end(),
                  [](const db::Instance* left, const db::Instance* right) {
                      return left->path < right->path;
                  });
    }

    const db::Module* top = module_named(design, design.top);
    if (top == nullptr) {
        return db::Status::failure(db::Error::BadPayload,
                                   "top module '" + design.top + "' is not defined");
    }

    std::size_t cursor = 0;
    db::Status status;
    const auto walk = [&](const auto& self, const db::Module& module,
                          const std::string& prefix) -> bool {
        if (cursor + module.gates.size() > gates) {
            status = db::Status::failure(db::Error::BadPayload,
                                         "flat netlist is shorter than the design hierarchy");
            return false;
        }
        for (const db::Gate& gate : module.gates) {
            const db::GateId gate_id = static_cast<db::GateId>(cursor);
            if (flat.type[gate_id] != gate.type ||
                flat.fanin_begin[gate_id + 1] - flat.fanin_begin[gate_id] != gate.fanins.size()) {
                status = db::Status::failure(db::Error::BadPayload,
                                             "flat gate " + std::to_string(gate_id) +
                                                 " does not match the design hierarchy");
                return false;
            }
            ++cursor;

            if (gate.type != db::GateType::Memory) {
                continue;
            }
            const db::MemoryMacro* metadata = database.find_memory(module.name);
            if (metadata == nullptr) {
                continue;
            }
            const bist::SramMacro macro = bist::from_db_memory(*metadata);
            const std::string instance = prefix.empty() ? design.top : prefix;
            std::size_t model_index = out.models_.size();
            for (std::size_t index = 0; index < out.models_.size(); ++index) {
                if (out.models_[index].instance == instance) {
                    model_index = index;
                    break;
                }
            }
            if (model_index == out.models_.size()) {
                out.models_.push_back(ModelEntry{macro.name, instance, bist::SramMemory(macro)});
            }

            Binding binding;
            binding.gate = gate_id;
            binding.model = model_index;
            db::NetId clock = db::kInvalidId;
            const auto missing = [&](const std::string& pin) {
                status =
                    db::Status::failure(db::Error::BadPayload,
                                        "MEMORY gate " + std::to_string(gate_id) + " in module '" +
                                            module.name + "' has no fanin for pin '" + pin + "'");
            };
            if (!fanin_net(gate, flat, gate_id, macro.pins.clock, 0, clock)) {
                missing(macro.pins.clock);
                return false;
            }
            if (!fanin_net(gate, flat, gate_id, macro.pins.enable, 1, binding.enable)) {
                missing(macro.pins.enable);
                return false;
            }
            if (!fanin_net(gate, flat, gate_id, macro.pins.write_enable, 2, binding.write_enable)) {
                missing(macro.pins.write_enable);
                return false;
            }
            if (!fanin_net(gate, flat, gate_id, macro.pins.address, 3, binding.address)) {
                missing(macro.pins.address);
                return false;
            }
            if (!fanin_net(gate, flat, gate_id, macro.pins.write_data, 4, binding.write_data)) {
                missing(macro.pins.write_data);
                return false;
            }
            binding.clock = clock;
            out.bindings_.push_back(binding);
        }

        const auto it = children.find(prefix);
        if (it != children.end()) {
            for (const db::Instance* instance : it->second) {
                const db::Module* child = module_named(design, instance->module);
                if (child == nullptr) {
                    status = db::Status::failure(
                        db::Error::BadPayload, "instance '" + instance->path + "' names module '" +
                                                   instance->module + "', which is not defined");
                    return false;
                }
                if (!self(self, *child, instance->path)) {
                    return false;
                }
            }
        }
        return true;
    };
    if (!walk(walk, *top, std::string())) {
        return status;
    }
    if (cursor != gates) {
        return db::Status::failure(db::Error::BadPayload,
                                   "flat netlist is longer than the design hierarchy");
    }

    out.netlist_ = &flat;
    out.gate_binding_.assign(gates, -1);
    for (std::size_t index = 0; index < out.bindings_.size(); ++index) {
        out.gate_binding_[out.bindings_[index].gate] = static_cast<std::int32_t>(index);
    }
    return {};
}

db::Status MemorySimulator::evaluate(const std::span<Logic4> values) {
    if (netlist_ == nullptr) {
        return db::Status::failure(db::Error::BadPayload,
                                   "the memory simulator was not created from a database");
    }
    const db::FlatNetlist& netlist = *netlist_;
    const std::size_t gates = netlist.gate_count();
    if (netlist.fanin_begin.size() != gates + 1 || netlist.out_net.size() != gates ||
        netlist.level.size() != gates || netlist.driver.size() != values.size() ||
        netlist.fanin_begin.empty() ||
        static_cast<std::size_t>(netlist.fanin_begin.back()) > netlist.fanins.size()) {
        return db::Status::failure(db::Error::BadPayload,
                                   "simulation arrays do not match the flat netlist");
    }

    std::vector<db::GateId> order(gates);
    std::iota(order.begin(), order.end(), db::GateId{0});
    std::stable_sort(order.begin(), order.end(),
                     [&netlist](const db::GateId left, const db::GateId right) {
                         if (netlist.level[left] != netlist.level[right]) {
                             return netlist.level[left] < netlist.level[right];
                         }
                         return left < right;
                     });

    std::vector<Logic4> fanin_values;
    for (const db::GateId gate : order) {
        const db::GateType type = netlist.type[gate];
        if (is_source_or_state(type)) {
            continue;
        }
        const std::uint32_t begin = netlist.fanin_begin[gate];
        const std::uint32_t end = netlist.fanin_begin[gate + 1];
        if (begin > end || static_cast<std::size_t>(end) > netlist.fanins.size()) {
            return db::Status::failure(db::Error::BadPayload, "gate " + std::to_string(gate) +
                                                                  " has an invalid fanin slice");
        }
        fanin_values.clear();
        fanin_values.reserve(static_cast<std::size_t>(end - begin));
        for (std::uint32_t i = begin; i < end; ++i) {
            const db::NetId net = netlist.fanins[i];
            if (static_cast<std::size_t>(net) >= values.size()) {
                return db::Status::failure(db::Error::BadPayload, "gate " + std::to_string(gate) +
                                                                      " reads invalid net " +
                                                                      std::to_string(net));
            }
            const std::uint32_t driver = netlist.driver[net];
            if (driver != db::kPrimaryInput && driver != db::kInvalidId) {
                if (static_cast<std::size_t>(driver) >= gates) {
                    return db::Status::failure(db::Error::BadPayload,
                                               "net " + std::to_string(net) +
                                                   " names an invalid driver");
                }
                if (!is_sequential_boundary(netlist.type[driver]) &&
                    netlist.level[driver] >= netlist.level[gate]) {
                    return db::Status::failure(db::Error::CycleDetected,
                                               "gate " + std::to_string(gate) +
                                                   " depends on gate " + std::to_string(driver) +
                                                   " at the same or a later level");
                }
            }
            fanin_values.push_back(values[net]);
        }

        const db::NetId out = netlist.out_net[gate];
        if (out == db::kInvalidId) {
            continue;
        }
        if (static_cast<std::size_t>(out) >= values.size()) {
            return db::Status::failure(db::Error::BadPayload, "gate " + std::to_string(gate) +
                                                                  " writes invalid net " +
                                                                  std::to_string(out));
        }

        Logic4 result = Logic4::X;
        if (type == db::GateType::Memory && gate_binding_[gate] >= 0) {
            const Binding& binding = bindings_[static_cast<std::size_t>(gate_binding_[gate])];
            const Logic4 enable = logic4_normalized(values[binding.enable]);
            const Logic4 write_enable = logic4_normalized(values[binding.write_enable]);
            const Logic4 address = logic4_normalized(values[binding.address]);
            if (logic4_known(enable) && logic4_known(write_enable) && logic4_known(address)) {
                const std::uint32_t word = address == Logic4::One ? 1u : 0u;
                bist::SramMemory& model = models_[binding.model].memory;
                const bist::MemoryShape shape = model.shape();
                if (enable == Logic4::One && write_enable == Logic4::One) {
                    const Logic4 write_data = logic4_normalized(values[binding.write_data]);
                    if (!logic4_known(write_data)) {
                        values[out] = Logic4::X;
                        continue;
                    }
                    std::vector<std::uint8_t> bits(shape.data_bits, 0);
                    if (!bits.empty()) {
                        bits[0] = write_data == Logic4::One ? 1 : 0;
                    }
                    model.write(word, bits);
                }
                std::vector<std::uint8_t> bits;
                model.read(word, bits);
                result = !bits.empty() && bits[0] != 0 ? Logic4::One : Logic4::Zero;
            }
        } else {
            result = eval_gate(type, std::span<const Logic4>(fanin_values));
        }
        values[out] = result;
    }
    return {};
}

db::Status MemorySimulator::evaluate_clocked(const std::span<Logic4> values) {
    if (netlist_ == nullptr) {
        return db::Status::failure(db::Error::BadPayload,
                                   "the memory simulator was not created from a database");
    }
    const db::FlatNetlist& netlist = *netlist_;
    const std::size_t gates = netlist.gate_count();
    if (netlist.fanin_begin.size() != gates + 1 || netlist.out_net.size() != gates ||
        netlist.level.size() != gates || netlist.driver.size() != values.size() ||
        netlist.fanin_begin.empty() ||
        static_cast<std::size_t>(netlist.fanin_begin.back()) > netlist.fanins.size()) {
        return db::Status::failure(db::Error::BadPayload,
                                   "simulation arrays do not match the flat netlist");
    }
    std::vector<db::GateId> order(gates);
    std::iota(order.begin(), order.end(), db::GateId{0});
    std::stable_sort(order.begin(), order.end(),
                     [&netlist](const db::GateId left, const db::GateId right) {
                         if (netlist.level[left] != netlist.level[right]) {
                             return netlist.level[left] < netlist.level[right];
                         }
                         return left < right;
                     });
    std::vector<Logic4> fanin_values;
    for (const db::GateId gate : order) {
        const db::GateType type = netlist.type[gate];
        if (is_source_or_state(type)) {
            continue;
        }
        const std::uint32_t begin = netlist.fanin_begin[gate];
        const std::uint32_t end = netlist.fanin_begin[gate + 1];
        if (begin > end || static_cast<std::size_t>(end) > netlist.fanins.size()) {
            return db::Status::failure(db::Error::BadPayload, "gate " + std::to_string(gate) +
                                                                  " has an invalid fanin slice");
        }
        fanin_values.clear();
        fanin_values.reserve(static_cast<std::size_t>(end - begin));
        for (std::uint32_t i = begin; i < end; ++i) {
            const db::NetId net = netlist.fanins[i];
            if (static_cast<std::size_t>(net) >= values.size()) {
                return db::Status::failure(db::Error::BadPayload, "gate " + std::to_string(gate) +
                                                                      " reads invalid net " +
                                                                      std::to_string(net));
            }
            const std::uint32_t driver = netlist.driver[net];
            if (driver != db::kPrimaryInput && driver != db::kInvalidId &&
                static_cast<std::size_t>(driver) < gates &&
                !is_sequential_boundary(netlist.type[driver]) &&
                netlist.level[driver] >= netlist.level[gate]) {
                return db::Status::failure(db::Error::CycleDetected,
                                           "gate " + std::to_string(gate) + " depends on gate " +
                                               std::to_string(driver) +
                                               " at the same or a later level");
            }
            fanin_values.push_back(values[net]);
        }
        const db::NetId out = netlist.out_net[gate];
        if (out == db::kInvalidId) {
            continue;
        }
        if (static_cast<std::size_t>(out) >= values.size()) {
            return db::Status::failure(db::Error::BadPayload, "gate " + std::to_string(gate) +
                                                                  " writes invalid net " +
                                                                  std::to_string(out));
        }
        Logic4 result = Logic4::X;
        if (type == db::GateType::Memory && gate_binding_[gate] >= 0) {
            Binding& binding = bindings_[static_cast<std::size_t>(gate_binding_[gate])];
            const Logic4 clock = logic4_normalized(values[binding.clock]);
            const bool rising = binding.last_clock != Logic4::One && clock == Logic4::One;
            binding.last_clock = clock;
            if (rising) {
                const Logic4 enable = logic4_normalized(values[binding.enable]);
                const Logic4 write_enable = logic4_normalized(values[binding.write_enable]);
                const Logic4 address = logic4_normalized(values[binding.address]);
                bist::SramMemory& model = models_[binding.model].memory;
                const bist::MemoryShape shape = model.shape();
                if (logic4_known(enable) && logic4_known(write_enable) && logic4_known(address) &&
                    enable == Logic4::One) {
                    const std::uint32_t word = address == Logic4::One ? 1u : 0u;
                    bool write_ok = true;
                    if (write_enable == Logic4::One) {
                        const Logic4 write_data = logic4_normalized(values[binding.write_data]);
                        if (!logic4_known(write_data)) {
                            write_ok = false;
                        } else {
                            std::vector<std::uint8_t> bits(shape.data_bits, 0);
                            if (!bits.empty()) {
                                bits[0] = write_data == Logic4::One ? 1 : 0;
                            }
                            model.write(word, bits);
                        }
                    }
                    if (write_ok) {
                        std::vector<std::uint8_t> bits;
                        model.read(word, bits);
                        binding.read_data =
                            !bits.empty() && bits[0] != 0 ? Logic4::One : Logic4::Zero;
                    } else {
                        binding.read_data = Logic4::X;
                    }
                } else {
                    binding.read_data = Logic4::X;
                }
            }
            result = binding.read_data;
        } else {
            result = eval_gate(type, std::span<const Logic4>(fanin_values));
        }
        values[out] = result;
    }
    return {};
}

}  // namespace gmax::sim
