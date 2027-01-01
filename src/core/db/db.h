#pragma once

#include <cstdint>
#include <string>

#include "core/db/constraints.h"
#include "core/db/design.h"
#include "core/db/flat.h"
#include "core/db/memory.h"
#include "core/db/status.h"
#include "core/db/string_table.h"

namespace gmax::db {

// The design database: one hierarchical source of truth and the flattened view
// derived from it (architecture 6.1). flatten() also puts the design into
// canonical form — modules, instances and gates sorted by name — so that two
// designs that differ only in insertion order serialize to the same bytes.
class DesignDb {
  public:
    Status flatten();

    Status save(const std::string& path) const;
    static Status load(const std::string& path, DesignDb& out);

    const Design& design() const { return design_; }
    Design& design() { return design_; }
    const FlatNetlist& flat() const { return flat_; }
    const StringTable& strings() const { return strings_; }

    // ADR-012: constraints are part of the database, not a side file. A loaded
    // database always has a decision here; `present()` is false when the file
    // carried no constraints section, which is the `absent` status.
    const Constraints& constraints() const { return constraints_; }
    Constraints& constraints() { return constraints_; }
    bool has_constraints() const { return constraints_.present; }

    // WP-511: per-macro SRAM metadata attached to this database, sorted by name
    // by flatten(). A database without attached macros stays .dfdb 1.3/1.6 so
    // existing files remain byte-identical.
    const std::vector<MemoryMacro>& memories() const { return memories_; }
    std::vector<MemoryMacro>& memories() { return memories_; }
    bool has_memories() const { return !memories_.empty(); }
    const MemoryMacro* find_memory(std::string_view name) const;

    // WP-501: inserted boundary-scan cells and BSR metadata. A database without
    // boundary cells keeps its previous `.dfdb` minor.
    const BoundaryNetlist& boundary() const { return boundary_; }
    BoundaryNetlist& boundary() { return boundary_; }
    bool has_boundary_cells() const { return !boundary_.cells.empty(); }

  private:
    Design design_;
    FlatNetlist flat_;
    StringTable strings_;
    Constraints constraints_;
    std::vector<MemoryMacro> memories_;
    BoundaryNetlist boundary_;
};

}  // namespace gmax::db
