#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "core/db/constraints.h"
#include "core/db/design.h"
#include "core/db/flat.h"
#include "core/db/memory.h"
#include "core/db/status.h"
#include "core/db/string_table.h"

namespace gmax::db::dfdb {

// Schema versions of the container (ADR-004, architecture 19.6). A tool release
// declares the versions it reads and writes; this one writes 1.7 when a design
// carries WP-511 SRAM metadata, 1.6 when it carries only constraints, and 1.3
// when it carries neither, so existing databases stay byte-identical.
//
// The additive minor sections are async (DFF/DLAT clear and preset, 1.1), enable
// (DFF hold, 1.2), clock edge (DFF capture edge, 1.3), constraints (the canonical
// SDC model, 1.4), false-path clock provenance (which endpoints the SDC wrote as
// [get_clocks], 1.5), the false path's line (1.6) and attached SRAM macro
// metadata (1.7), so older files still load: absent provenance means every
// endpoint was written as an object, a 1.5 path has no line, and an older file
// has no memory section. Each addition gets its own minor even when it lands in
// the same release, because a minor that has been written by a release cannot
// grow a field afterwards: a reader built for the longer record would misread the
// shorter one.
inline constexpr std::uint16_t kSchemaMajor = 1;
// Latest layout without memory metadata (the constraints/caller-provided minor).
inline constexpr std::uint16_t kSchemaMinor = 6;
// Latest layout read by this build and written when memories are attached.
inline constexpr std::uint16_t kSchemaMinorWithMemories = 7;
// 1.8 (WP-501): the additive boundary-cell section, written only when the
// design carries inserted boundary cells.
inline constexpr std::uint16_t kSchemaMinorWithBoundaryCells = 8;
// 1.9 (WP-515): optional per-module port-width metadata section, written only
// when a module declares a port wider than one bit.
inline constexpr std::uint16_t kSchemaMinorWithPortWidths = 9;
// What a database without a constraints or memories section is written as
// (ADR-012: "may continue to use the 1.3 container layout").
inline constexpr std::uint16_t kSchemaMinorWithoutConstraints = 3;

// Container layout (architecture 6.6): header (magic, major/minor version,
// endianness marker, section count), a section table of offset/size/CRC32, then
// the sections, written in ascending section id. Every integer is little-endian
// and written byte by byte, so neither host endianness nor struct packing can
// leak into the file.
//
// `constraints` is null for a database with no attached constraints; the file is
// then written as 1.3 and holds no constraints section. `minor` is the constraint
// layout to write and defaults to this build's; a test passes an older one to produce
// a file the reader must still accept.
std::vector<std::uint8_t> serialize(const Design& design, const FlatNetlist& flat,
                                    const StringTable& strings,
                                    const Constraints* constraints = nullptr,
                                    std::uint16_t minor = kSchemaMinor);

// WP-511 overload: includes the memory section when `memories` is non-null and
// non-empty and writes minor 1.7 by default. A null or empty `memories` keeps
// the original constraints-only layout.
std::vector<std::uint8_t> serialize(const Design& design, const FlatNetlist& flat,
                                    const StringTable& strings, const Constraints* constraints,
                                    const std::vector<MemoryMacro>* memories,
                                    std::uint16_t minor = kSchemaMinorWithMemories);

// WP-501 overload: includes the boundary-cell section when `boundary` is
// non-null and non-empty and writes minor 1.8 by default. A null or empty
// boundary keeps the earlier layout and minor.
std::vector<std::uint8_t> serialize(const Design& design, const FlatNetlist& flat,
                                    const StringTable& strings, const Constraints* constraints,
                                    const std::vector<MemoryMacro>* memories,
                                    const BoundaryNetlist* boundary,
                                    std::uint16_t minor = kSchemaMinorWithBoundaryCells);

// Schema policy (ADR-004): the major version must match exactly; a file written
// by a newer minor is refused rather than read as if it were this one; an older
// minor is accepted, because minor changes are additive. When `constraints` is
// supplied it is always filled; `present` is false when the file has no
// constraints section.
Status parse(std::span<const std::uint8_t> bytes, Design& design, FlatNetlist& flat,
             StringTable& strings, Constraints* constraints = nullptr,
             std::vector<MemoryMacro>* memories = nullptr, BoundaryNetlist* boundary = nullptr);

}  // namespace gmax::db::dfdb
