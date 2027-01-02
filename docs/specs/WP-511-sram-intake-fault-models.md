# WP-511 — SRAM intake and memory fault models

- Status: first slice implemented, awaiting review.
- Owner: DFT.
- Package: WP-511 *SRAM intake and memory fault models* (plan section 8.3, 10 ew).

## 1. Scope

`src/core/bist/sram.h` and `sram.cpp` add the SRAM intake and memory fault
models for one macro:

- `parse_macro` and `read_macro_file`: per-macro JSON metadata intake;
- `SramMacro`, `MacroPins`: the per-macro model metadata (name, geometry, pin
  names);
- `SramMemory`: behavioural memory model implementing the WP-513 `MemoryBackend`
  interface with injectable faults;
- fault kinds and helpers for stuck-at, transition, coupling and word-line
  faults;
- design-database attachment (`attach_memory`) that replaces a macro module's
  `BLACKBOX` gates with `MEMORY` gates and stores per-macro metadata;
- `memory_model` that rebuilds the behavioural `SramMemory` for an attached macro
  from its stored database metadata;
- `sim::MemorySimulator`, which evaluates scalar gate-level simulation with the
  bound attached `SramMemory` in place of X for `MEMORY` gates;
- `read_macro`, which reports one macro document or attaches it to a `.dfdb`.

TBD-14 supplies the production SRAM models; this slice uses the intake document
as the model metadata. `write_collar --macro <file>` reads the same document for
the wrapper shape and reports the macro name.

## 2. Macro intake

A macro document is one JSON object:

```json
{
  "name": "sram_a",
  "address_bits": 2,
  "data_bits": 4,
  "pins": {
    "clock": "clk_i",
    "enable": "en_i",
    "write_enable": "we_i",
    "address": "addr_i",
    "write_data": "wdata_i",
    "read_data": "rdata_i"
  }
}
```

- `name` is required and must be an identifier (letters, digits, `_`, starting
  with a letter or `_`).
- `address_bits` is required and is 1..24; `data_bits` is required and is
  1..256. Both must be JSON integers.
- `pins` is optional. Omitted pins keep the defaults `clk`, `en`, `we`, `addr`,
  `wdata` and `rdata`. Given pins must be identifiers; unknown pin keys are
  refused.
- Any error leaves an empty macro and `ok` false. `read_macro_file` prefixes
  parse errors with the file path.

## 3. Fault models

`SramMemory` wraps the shared `ArrayMemory` storage and injects faults added
with `add_fault`. Faults are evaluated in insertion order for the same priority
level.

| Kind | Fields | Behaviour |
|---|---|---|
| `StuckAt` | `address`, `bit`, `stuck_value` | the cell stores and reads `stuck_value`, whatever is written |
| `Transition` | `address`, `bit`, `stuck_value` | a write that changes the cell into `stuck_value` keeps the old value |
| `Coupling` | aggressor `address`/`bit`, victim `address`/`bit`, `coupling` | a transition of the aggressor applies `Inversion`, `StuckAt0` or `StuckAt1` to the victim |
| `WordLine` | `address`, `word_line` | `StuckOpen`: writes to the word are ignored and reads return zero; `StuckHigh`: every write to another word is also written to this word |

Write priority: a word-line stuck-open address ignores the write; per cell, a
stuck-at fault forces the value, otherwise a transition fault applies; coupling
effects follow the written word in fault order; then each stuck-high word
receives the same write unless it is the written address or stuck open. Reads
return the stored values with stuck-at values forced and stuck-open words zeroed.

`fault_kind_name`, `coupling_effect_name` and `word_line_mode_name` return the
report names used by tests and reports.

## 4. Design database attachment

WP-511 makes SRAM macro instances leave `BLACKBOX` in the design database:

- An attached macro is identified by its intake `name`, which must match a
  design module. The module must have the six intake pins with the right
  directions (`clock`, `enable`, `write_enable`, `address` and `write_data` as
  inputs; `read_data` as an output), at least one `BLACKBOX` gate driving
  `read_data`, and at least one instance in the design.
- `attach_memory` changes the module's `BLACKBOX` gates to `GateType::Memory`
  and reflattens the database. Other modules and instances stay `BLACKBOX`. A
  refused attach leaves the database unchanged. The returned counts give the
  matching instances and the converted flat memory gates.
- The macro metadata is stored in `DesignDb::memories()` and persisted in a
  `.dfdb` optional `memories` section. A database with attached metadata is
  written as `.dfdb` 1.7; a database without it keeps the existing 1.3 (no
  constraints) or 1.6 (constraints) layout and bytes.
- `bist::memory_model(database, name)` returns the behavioural `SramMemory`
  built from the stored metadata, or `nullopt` when the macro is not attached.
- `sim::MemorySimulator` (`src/core/sim/memory.h/.cpp`) is the scalar
  gate-level evaluator for attached SRAM models. It binds each attached macro's
  `SramMemory` to the `MEMORY` gates that drive its read-data pin. Its scalar
  `evaluate()` uses the collar's zero-stage functional contract: enable low
  skips the write and still reads, enable and write-enable high write the
  address then read it back, and an unknown control, address or write data
  returns X without writing. Each port is one scalar net, so bit 0 carries the
  address, write data and read data. The clock net is not sampled because
  `evaluate()` has no edge semantics. Writes and injected faults persist across
  `evaluate()` calls. A `MEMORY` gate without a bound model and every `BLACKBOX`
  gate still return X.
- Plain `sim::evaluate()` keeps treating `MEMORY` as an opaque boundary: its
  output is X and it is not a combinational gate. Scan DRC boundary handling
  includes it, while the black-box-specific rules DFT007 and DFT018 stay keyed
  to `BLACKBOX` because the macro now has a behavioural model. Fault simulation
  and memory-cut ATPG replay use `sim::evaluate_preserving_memory()` to keep
  seeded read-data pseudo-inputs instead of overwriting them with X.
- ATPG uses the memory cut model (`src/core/atpg/memory_cut.*`). Each `MEMORY`
  gate's read-data output is a controllable pseudo-primary input; its non-clock
  input pins are pseudo-primary outputs; and the macro's clock pin is excluded
  from the stuck-at and transition fault sites. The SRAM array is excluded from
  logic fault sites and reported as `MEMORY_ARRAY` with the macro bit-cell count.
  Independent pattern fault simulation seeds the same read-data pseudo-inputs
  and observes the same pins.

`gmax read_macro <macro.json> [--design <in.dfdb> --output <out.dfdb>]` prints
the macro name, shape and pins. With both options it attaches the metadata and
writes a new database, never overwriting the input. Missing or malformed macro
files, a load/save failure or a refused attach exit 2; an unpaired or same-path
`--design`/`--output` exits 1.

## 5. Verification

`sram` unit test (`tests/unit/sram_test.cpp`):

- intake: full document with custom pins, omitted pins keeping defaults, one
  pin override, broken JSON, non-object document, missing and invalid name,
  missing and out-of-range geometry, non-integer geometry, non-object pins,
  bad/empty/unknown pins, and a missing macro file;
- clean model write/read and out-of-range refusal;
- stuck-at-0 and stuck-at-1 on write and read, with other words unaffected;
- blocked 0 -> 1 and 1 -> 0 transitions;
- inversion coupling in both directions and forced stuck coupling effects;
- word-line stuck-open and stuck-high behaviour;
- clean `SramMemory` passes MATS+ and March C-; MATS+ detects stuck-at,
  transition, word-line stuck-open and word-line stuck-high; March C- detects
  inversion coupling;
- database attachment: refused missing module, missing pin, duplicate pin and
  missing instance leave the database unchanged; attach converts only the
  matching module and instances to `MEMORY` and leaves another macro `BLACKBOX`;
  duplicate attach is refused; reflatten keeps gate and net ids;
- attached model: `memory_model` returns a clean model for the attached macro and
  `nullopt` for another; writes/reads work; clean MATS+ passes and an injected
  stuck-at fault is detected;
- persistence: metadata and `MEMORY` gates round-trip through `.dfdb` 1.7
  byte-identically, the loaded database still supplies the model, and a database
  without memory metadata still writes 1.3;
- memory simulation: `MemorySimulator::create` binds one attached model and one
  `MEMORY` gate, exposes only the attached macro model, writes and reads through
  the gate's scalar nets with writes persisting, keeps another word and a
  disabled write from changing memory, returns X for unknown enable, address or
  write data without writing, propagates an injected stuck-at fault, leaves an
  unattached `BLACKBOX` at X, and leaves plain `sim::evaluate()` returning X.

`macro.cli` process test (`tests/process/read_macro.cmake`): builds a design with
one `sram_a` instance and one untouched black-box module, checks report-only
output, attaches with `--design`/`--output`, verifies the input database hash is
unchanged, refuses a duplicate attach, unpaired options, same input/output path,
missing/malformed macro files, a missing design and a macro module that is not in
the design.
