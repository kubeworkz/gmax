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
  faults.

The macro is modelled behaviourally instead of as a `BLACKBOX`; netlist
rewriting and the design-database change to replace memory black boxes are not
part of this slice. TBD-14 supplies the production SRAM models, and WP-512 uses
the geometry and pin metadata. `write_collar --macro <file>` reads this document
for the wrapper shape and reports the macro name.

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

## 4. Verification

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
  inversion coupling.
