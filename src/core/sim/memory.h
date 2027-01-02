#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/bist/sram.h"
#include "core/db/db.h"
#include "core/sim/logic.h"

namespace gmax::sim {

// Scalar gate-level evaluation with the WP-511 attached SRAM models. `create`
// binds every MEMORY gate that drives an attached macro's read-data pin to a
// behavioural SramMemory built from the database metadata. The caller seeds
// values as for evaluate() and calls evaluate() once per combinational access.
//
// A bound MEMORY gate follows the scalar functional contract: the address,
// write data and read data are one scalar net each, so bit 0 carries the value.
// Enable low does not write and still reads the addressed word. An unknown
// enable, write enable, address or write data returns X and does not write.
// `evaluate()` is combinational and does not sample the clock. `evaluate_clocked()`
// samples the clock net each call: a rising edge writes and captures the
// addressed read data, and the captured data is driven until the next edge.
// MEMORY gates without an attached model and BLACKBOX gates still return X.
//
// Each SRAM instance has its own model, including two instances of the same
// macro module. `model(name)` returns the first model for that macro name;
// `model_for_instance(path)` selects one specific instance.
//
// `database` must outlive the simulator. The simulator owns its models, so
// writes and injected faults persist across evaluate calls.
class MemorySimulator {
  public:
    static db::Status create(const db::DesignDb& database, MemorySimulator& out);

    const db::FlatNetlist& netlist() const;
    std::size_t model_count() const { return models_.size(); }
    std::size_t memory_gate_count() const { return bindings_.size(); }

    bist::SramMemory* model(std::string_view macro_name);
    const bist::SramMemory* model(std::string_view macro_name) const;
    bist::SramMemory* model_for_instance(std::string_view instance_path);
    const bist::SramMemory* model_for_instance(std::string_view instance_path) const;
    std::vector<std::string> instance_paths() const;

    // Combinational evaluation (WP-511 contract, clock ignored).
    db::Status evaluate(std::span<Logic4> values);
    // Clock-sampled evaluation: rising edge writes and captures read data.
    db::Status evaluate_clocked(std::span<Logic4> values);

  private:
    struct Binding {
        db::GateId gate = db::kInvalidId;
        std::size_t model = 0;
        db::NetId clock = db::kInvalidId;
        db::NetId enable = db::kInvalidId;
        db::NetId write_enable = db::kInvalidId;
        db::NetId address = db::kInvalidId;
        db::NetId write_data = db::kInvalidId;
        Logic4 last_clock = Logic4::Zero;
        Logic4 read_data = Logic4::X;
    };

    struct ModelEntry {
        std::string name;
        std::string instance;
        bist::SramMemory memory;
    };

    const db::FlatNetlist* netlist_ = nullptr;
    std::vector<ModelEntry> models_;
    std::vector<Binding> bindings_;
    std::vector<std::int32_t> gate_binding_;
};

}  // namespace gmax::sim
