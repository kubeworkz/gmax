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
// A bound MEMORY gate follows the collar's zero-stage functional contract: the
// address, write data and read data are one scalar net each, so bit 0 carries
// the value. Enable low does not write and still reads the addressed word. An
// unknown enable, write enable, address or write data returns X and does not
// write. The clock net is not sampled because evaluate() has no edge semantics.
// MEMORY gates without an attached model and BLACKBOX gates still return X.
//
// `database` must outlive the simulator. The simulator owns its models, so
// writes and injected faults persist across evaluate() calls.
class MemorySimulator {
  public:
    static db::Status create(const db::DesignDb& database, MemorySimulator& out);

    const db::FlatNetlist& netlist() const;
    std::size_t model_count() const { return models_.size(); }
    std::size_t memory_gate_count() const { return bindings_.size(); }

    bist::SramMemory* model(std::string_view macro_name);
    const bist::SramMemory* model(std::string_view macro_name) const;

    db::Status evaluate(std::span<Logic4> values);

  private:
    struct Binding {
        db::GateId gate = db::kInvalidId;
        std::size_t model = 0;
        db::NetId enable = db::kInvalidId;
        db::NetId write_enable = db::kInvalidId;
        db::NetId address = db::kInvalidId;
        db::NetId write_data = db::kInvalidId;
    };

    struct ModelEntry {
        std::string name;
        bist::SramMemory memory;
    };

    const db::FlatNetlist* netlist_ = nullptr;
    std::vector<ModelEntry> models_;
    std::vector<Binding> bindings_;
    std::vector<std::int32_t> gate_binding_;
};

}  // namespace gmax::sim
