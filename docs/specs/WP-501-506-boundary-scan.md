# WP-501–WP-506 — boundary scan and BSDL

- Status: **partial first implementation, awaiting review.** WP-501–WP-506 are
  not all implemented. The model, insertion, BSDL, vector, DRC and verification
  work runs on synthetic fixtures. WP-501 netlist insertion is implemented on
  fixtures: `insert_bsr_netlist` inserts `BoundaryCell` gates, stores
  `BoundaryCellRecord` metadata in the additive `.dfdb` minor 1.8 section, and
  `insert_bscan_netlist` writes the inserted database. TAP netlist insertion and
  the G5.1 functional-mode bypass equivalence proof are **not done**; the
  remaining limits are recorded in section 11. TBD-13 (package/bond map) and
  TBD-16 (board/interconnect model) are still absent.
- Owner: DFT.
- Packages: WP-501 *Boundary-scan cells and BSR insertion*, WP-502 *TAP and
  instruction register*, WP-503 *BSDL writer and validator*, WP-504
  *Boundary-scan vectors*, WP-505 *Boundary-scan DRC* and WP-506 *Boundary-scan
  verification* (plan section 8.2, 56 ew).

## 1. Scope

`src/core/bscan/` adds the IEEE 1149.1 boundary-scan model and BSDL generation:

- `cells.{h,cpp}` — boundary-scan cell types, package/pad map intake, BSR map
  construction and ordering, control-cell resolution and BSR identity.
- `insert.{h,cpp}` — WP-501 netlist insertion: `insert_bsr_netlist` inserts one
  `BoundaryCell` gate per non-TAP package pin, keeps the functional bypass path,
  connects control cells and the shift chain, and refuses BSC001–BSC004 errors.
- `tap.{h,cpp}` — the 16-state TAP controller, instruction register, IDCODE,
  BYPASS and boundary register simulation.
- `bsdl.{h,cpp}` — BSDL writer, linter and round-trip parser.
- `vectors.{h,cpp}` — EXTEST and SAMPLE/PRELOAD vectors over the canonical
  pattern IR, a WGL subset, board-model intake and board simulation with
  injected opens and shorts.
- `drc.{h,cpp}` — the BSC001–BSC004 boundary-scan rule set and waiver loader.
- `verify.{h,cpp}` — the WP-506 verification report.

The command surface is `insert_bsr`, `insert_bscan_netlist`, `write_bsdl`,
`write_bscan_vectors`, `run_bscan_drc` and `verify_bscan`
(`src/shell/bscan_commands.cpp`).

The `insert_bsr` register map remains a read-only description, like the WP-104
scan map. `insert_bscan_netlist` runs the WP-501 netlist insertion pass and
writes a new `.dfdb` database with `BoundaryCell` gates and boundary-cell
metadata in the additive `.dfdb` minor 1.8 section; a database without boundary
cells keeps its earlier minor.

## 2. Package status

| Package | Status | Implemented | Not done |
|---|---|---|---|
| WP-501 | Implemented on fixtures | Cell model, package/pad map intake, BSR map and ordering, control resolution, `insert_bsr`, `BoundaryCell` gate type and record, additive `.dfdb` minor 1.8 section, `insert_bsr_netlist`, `insert_bscan_netlist`, unit and CLI tests | Functional-mode bypass equivalence proof (G5.1); real package/bond map (TBD-13) |
| WP-502 | Partial | TAP FSM, IR and opcodes, IDCODE/BYPASS/boundary registers, optional INTEST/CLAMP/HIGHZ, test-mode pin model | Netlist test-mode pin insertion |
| WP-503 | Model complete | BSDL writer, linter, round-trip parser, `write_bsdl` | Independent 1149.1 validator leg |
| WP-504 | Model complete | EXTEST and SAMPLE/PRELOAD vectors on the pattern IR, STIL, WGL subset, board-model intake and simulation, `write_bscan_vectors` | Full WP-215 WGL writer; real board model (TBD-16) |
| WP-505 | Implemented on fixtures | BSC001–BSC004 DRC, WP-103 waiver shape and expiry rules, `run_bscan_drc` | Real package/bond map (TBD-13) |
| WP-506 | Partial | TAP, BSDL, vector, board-fault and DRC checks in `verify_bscan` | BSD Compiler comparison; independent validator; silicon or vendor agreement |

## 3. Gate text — G5.1 and G5.2 status

**G5.1 is not met.** The implemented part is the BSR map, WP-501 netlist
insertion on fixtures (`BoundaryCell` gates, the additive `.dfdb` minor 1.8
section and `insert_bscan_netlist`), TAP model presence and the WP-505
boundary-scan DRC report on fixtures. TAP netlist insertion is **not done**, so
the inserted design has no TAP controller or instruction register in its
netlist. The G5.1 functional-mode bypass equivalence proof is **not done** and
is not claimed; the unit test checks functional bypass simulation on the
fixture only. TBD-13 is absent.

**G5.2 is not met.** The generated BSDL passes the local linter and round-trip
parse, and the generated EXTEST/SAMPLE vectors detect every injected open and
short in the fixture board model. The independent validator, the BSD Compiler
comparison and a real board/interconnect model (TBD-16) are **not done**.

No waiver or signature changes with this note. Plan revision v0.15 records the
same status in the G5.1 and G5.2 gate text and lists only implemented checks;
plan revision v0.16 pointed G5.1 at the WP-501 netlist insertion plan and G5.1
limits in section 11; plan revision v0.17 records the WP-501 netlist insertion
implementation and the remaining G5.1 limits. No scope, package, gate
criterion, effort or capacity figure changed.

## 4. WP-501 — cells, BSR map and netlist insertion

Cell types are `BC_1`–`BC_7`. `cell_has_update`, `cell_can_drive`,
`cell_can_control` and `cell_type_allowed` define the update-latch and
direction rules used by the map builder:

| Pin direction | Default cell | Allowed cells |
|---|---|---|
| input | `BC_4` (`BC_1` when the pin is a control port) | `BC_1`–`BC_5` |
| output | `BC_1` | `BC_1`, `BC_2` |
| bidir | `BC_7` | `BC_6`, `BC_7` |

A package map is one JSON document:

```json
{
  "package": "qfp16",
  "tap": {"tck": "TCK", "tms": "TMS", "tdi": "TDI", "tdo": "TDO", "trst_n": "TRST_N"},
  "pins": [
    {"pin": "1", "port": "a", "direction": "input"},
    {"pin": "2", "port": "y", "direction": "output", "control": "oe"},
    {"pin": "3", "port": "io", "direction": "bidir", "cell": "BC_7", "control": "oe"}
  ]
}
```

- `package` is an identifier and `pins` is non-empty; `pin` and `port` are
  unique strings; `direction` is `input`, `output` or `bidir`; `cell` is an
  optional `BC_1`–`BC_7`; `control` names another input port whose cell can
  control an output enable (`BC_1`, `BC_2` or `BC_5`).
- The top module must have the TAP inputs `tck`, `tms`, `tdi` and output `tdo`;
  `trst_n` is optional and must be an input. TAP ports cannot own boundary
  cells. Every functional top port must have exactly one package pin and no pin
  may name an unknown port.
- A bidir pin requires a control cell. Outputs without a control cell are
  two-state (`OUTPUT2`); outputs with a control cell are three-state
  (`OUTPUT3`).
- `insert_bsr` sorts cells by package pin — numeric pins ascending numerically,
  then non-numeric pins lexically — and numbers cells from 0. Cell 0 is nearest
  TDO in the shift register.
- `bsr_hash` is the CRC-32 of the canonical BSR payload and is written in the
  BSR JSON and report.

`gmax insert_bsr <design> <package> <report> [--bsr map.json]` prints the
package, cell count and BSR hash, writes the report JSON and, with `--bsr`, the
BSR map JSON. A package/report error exits 2.

### 4.1 Netlist insertion

`insert_bsr_netlist(input, package, options)` materializes the flattened design
and refuses any BSC001–BSC004 error before it changes the netlist. It inserts one
`db::GateType::BoundaryCell` gate per non-TAP package pin between the pad net and
the core port:

- an input cell reads the pad net and drives `<port>_core`; core logic moves to
  the core net;
- an output or bidir cell reads `<port>_core` and drives the pad port;
- the original functional path stays in place as a bypass; the scalar and ATPG
  models treat `BoundaryCell` as a transparent buffer on its first fanin;
- a three-state or bidir cell connects its control cell output as the last
  fanin;
- the BSR order is preserved: cell 0 is nearest TDO, the highest index receives
  `tdi`, and each lower cell's shift-in names the shift net of the next cell;
- every cell carries the named `bscan_capture`, `bscan_shift` and `bscan_update`
  test-mode nets.

The inserted database stores a `db::BoundaryCellRecord` per cell (index, gate,
package pin, port, direction, cell type, control port/index and control flag)
in `BoundaryNetlist`, exposed as `FlatNetlist::boundary_cells`. The additive
`.dfdb` minor 1.8 `boundary-cells` section is written only when cells are
present; files without boundary cells stay at 1.3/1.6/1.7, older minors load
with no boundary cells, and a newer minor is refused. The input design is never
modified or overwritten.

`gmax insert_bscan_netlist <design> <package> <output-design> <report>
[--bsr map.json] [--ir-length N] [--idcode HEX] [--instructions LIST]` writes
the inserted `.dfdb`, the insertion report and the optional BSR map. It exits 1
on bad options or an input-overwrite attempt and 2 on a load, package, DRC or
insertion refusal.

**Not done:** TAP controller and instruction-register netlist insertion. The
TAP exists only in the simulator model (section 5).

## 5. WP-502 — TAP and instruction register (model)

`TapConfig` carries an instruction register length of 4–31, a non-zero IDCODE
and the optional `intest`, `clamp` and `highz` flags. Fixed opcodes are:

| Instruction | Opcode (4-bit default) | Required |
|---|---|---|
| EXTEST | `0000` | yes |
| SAMPLE/PRELOAD | `0001` | yes |
| IDCODE | `0010` | yes when `has_idcode` |
| BYPASS | all ones (`1111`) | yes |
| INTEST | `0011` | optional |
| CLAMP | `0100` | optional |
| HIGHZ | `0101` | optional |

`tap_next` implements the 16-state controller. `TapModel` implements capture,
shift and update for the instruction register, the boundary register, the
32-bit IDCODE register and the 1-bit BYPASS register. Unknown opcodes select
BYPASS. On reset the selected data register is IDCODE when present, otherwise
BYPASS. Capture-IR loads the value with two LSBs `01` (`0001` at length 4).

The test-mode pins are the fixed top-level ports `tck`, `tms`, `tdi`, `tdo`
and optional `trst_n`. Netlist test-mode pin insertion is **not done**.

## 6. WP-503 — BSDL writer and validator

`write_bsdl` emits one entity and architecture with:

- the `PHYSICAL_PIN_MAP` generic and `PIN_MAP_STRING` constant with TAP and
  boundary-cell pins;
- `TAP_SCAN_IN`, `TAP_SCAN_OUT`, `TAP_SCAN_MODE`, `TAP_SCAN_CLOCK` and, when
  present, `TAP_SCAN_RESET`;
- `INSTRUCTION_LENGTH`, `INSTRUCTION_OPCODE`, `INSTRUCTION_CAPTURE`,
  `IDCODE_REGISTER`, `BOUNDARY_LENGTH` and `BOUNDARY_REGISTER`.

Boundary-register rows use the cell type and pin port; input cells use
`INPUT`, outputs use `OUTPUT2` or `OUTPUT3`, bidir cells use `BIDIR_IN`;
three-state and bidir rows carry the control cell index, disable value `0` and
result `Z`.

The writer releases text only after `validate_bsdl` (linter) and `parse_bsdl`
(round-trip) accept it and `bsdl_matches` confirms the parsed device matches the
model. The linter checks required instructions, IR length, opcode width,
uniqueness and values, capture pattern, IDCODE width, boundary length, cell
numbers, cell/function compatibility, safe values, control references, port
declarations and pin-map completeness. `bsdl_matches` checks entity,
architecture, IR length, IDCODE, opcodes, cells and pin map. No independent
1149.1 validator is run.

`gmax write_bsdl <design> <package> <bsdl> [--entity NAME] [--ir-length N]
[--idcode HEX] [--instructions LIST]` exits 1 on bad options, 2 on a design or
validation error and writes no BSDL on failure.

## 7. WP-504 — boundary-scan vectors (fixture board model)

`BoardModel` names board nets (`driver` pin and `receivers` pin list) and
optional injected faults:

```json
{
  "board": "fixture",
  "nets": [
    {"name": "n_y_rx", "driver": "2", "receivers": ["5"]},
    {"name": "n_io_a", "driver": "4", "receivers": ["1"]}
  ],
  "faults": [
    {"name": "open_rx", "kind": "open", "pin": "5"},
    {"name": "short_y_io", "kind": "short", "pins": ["2", "4"]}
  ]
}
```

- The driver pin must be an output or bidir pin; each receiver must be an
  input or bidir pin; a pin belongs to at most one net.
- An open fault names a receiver pin; that pin sees the pull-down value 0.
- A short fault names two pins on different nets; equal driven values keep the
  value, opposite values produce contention `X` on both nets.

`generate_bscan_vectors` builds the canonical pattern IR with one signal per
boundary cell (package pin order), a `bscan` timing set and WGL-compatible pin
vectors:

- EXTEST walking-1 and walking-0 patterns over the board nets;
- one SAMPLE/PRELOAD pattern preloading all drivers to 0 and sampling receivers;
- every injected fault must be detected by at least one EXTEST vector, other-
  wise generation fails;
- each pattern records the board faults it detects in `detects` and `coverage`.

`simulate_board` evaluates the board with no fault or one injected fault and
returns the captured value for every BSR cell. `write_bscan_wgl` writes the
deterministic WGL subset for the same IR (the full WGL writer is WP-215).

`gmax write_bscan_vectors <design> <package> <board> <stil> [--wgl out.wgl]
[--ir ir.json] [--module-name NAME]` writes STIL and the optional WGL and IR
JSON outputs, prints the pattern counts and the detected fault count.

## 8. WP-505 — boundary-scan DRC

Rules (all Error by default):

| Rule | Check |
|---|---|
| BSC001 | TAP pin conflicts: missing TAP top ports, `trst_n` direction, TAP port owning a cell, duplicate TAP package pins, package pin shared by TAP and a cell |
| BSC002 | BSR reachability: BSR builder refusals such as unknown ports, direction mismatch, missing port pin, invalid cell or control |
| BSC003 | chain integrity: duplicate pins/ports, empty package or BSR, non-contiguous cell indices, out-of-range control index |
| BSC004 | instruction coverage: TAP configuration error, missing required instruction, opcode collision; missing IDCODE is a warning |

Waivers use the WP-103 JSON shape (`rule`, optional `subject`, `owner`,
`reason`, `expiry`) and the same expiry rules: every field is required, expiry
must be a valid date not before today, and a malformed or expired file is
refused before any report is written. BSC rule ids are accepted; DFT rule ids
are refused by this loader.

`gmax run_bscan_drc <design> <package> <report> [--waivers file]
[--ir-length N] [--idcode HEX] [--instructions LIST]` writes the report JSON and
prints the table. An unwaived error or refused waiver file exits 3; a clean or
fully waived run exits 0.

## 9. WP-506 — boundary-scan verification checks

`verify_bscan` records **only these implemented checks**, one entry each:

- `tap-idcode`: reset and shift out the 32-bit IDCODE;
- `tap-instructions`: scan the IR for every configured instruction and check
  the decoded instruction;
- `bsdl`: write, lint and round-trip parse the BSDL;
- `bscan-vectors`: generate EXTEST and SAMPLE/PRELOAD vectors;
- `stil-roundtrip`: write STIL and read it back to the same IR;
- `wgl`: write the WGL subset from the same IR;
- `board-faults`: every injected board open and short is detected;
- `bscan-drc`: the boundary-scan DRC report is clean or fully waived.

Not checked by `verify_bscan`: TAP netlist insertion, functional-mode bypass
equivalence (G5.1), inserted-netlist EXTEST/SAMPLE replay, an independent
1149.1 BSDL validator, a BSD Compiler comparison, or a real board model (G5.2).
No real silicon was tested. The `bscan-insertion` check is not added yet.

`gmax verify_bscan <design> <package> <board> <report> [--waivers file]
[--bsdl out.bsdl] [--entity NAME] [--ir-length N] [--idcode HEX]
[--instructions LIST]` writes the verification report JSON, prints each check
and exits 0 on pass and 3 on failure.

## 10. Tests and limits

- `bscan` unit test (`tests/unit/bscan_test.cpp`): package-map intake errors,
  BSR ordering, defaults and control resolution, TAP state transitions and
  opcodes, IDCODE/IR/boundary scans and update latch, BSDL generation,
  validation, tampering and round-trip match, vector generation, board
  simulation with open and short faults, STIL round trip, DRC rules, waivers
  and expiry, and the verification report.
- `bscan_insert` unit test (`tests/unit/bscan_insert_test.cpp`): cell count and
  order, every pin direction and control combination, functional-path bypass
  preservation, shift-chain continuity, refusal cases (missing TAP, unknown
  port, missing control, occupied cell, occupied test-mode net), `.dfdb` minor
  1.8 round trip, older-minor load and newer-minor refusal.
- `bscan.cli` process test (`tests/process/bscan_cli.cmake`): all six commands,
  generated report/BSDL/STIL/WGL/IR and inserted-design contents, clean and
  failing DRC with waivers, expired waiver refusal, verification pass, and
  usage/input errors.

Limits, recorded so no gate is read as met:

- TBD-13 and TBD-16 are absent; the package map and board model are intake
  fixtures, not grx930 or G100 deliverables.
- WP-501 netlist insertion is done on fixtures, but TAP netlist insertion and
  the G5.1 functional-mode bypass equivalence proof are not done. The remaining
  limits that keep G5.1 open are in section 11.
- No vendor BSD Compiler comparison or independent 1149.1 validator is run;
  G5.2's remaining legs are open.
- The WGL writer is a boundary-scan subset, not the general WP-215 writer.


## 11. WP-501 netlist insertion — implementation status and G5.1 limits

Status: **WP-501 cell insertion implemented and checked on fixtures; G5.1 still
not met.** `insert_bsr_netlist`, the `BoundaryCell` gate type and record, the
additive `.dfdb` minor 1.8 section and `insert_bscan_netlist` are implemented
and tested. TAP netlist insertion (step 4) and the `bscan-insertion`
verification check (step 6) are **not done**, and the functional-mode bypass
equivalence proof, TBD-13 and TBD-16 remain open. The limits in section 11.2
keep G5.1 open.

### 11.1 Implementation plan and status

1. **Database model — done.** `db::GateType::BoundaryCell`, `BoundaryCellRecord`,
   `BoundaryNetlist`, flatten, simulation, ATPG switches and the `FlatNetlist::boundary_cells` view are implemented. The boundary cell is a functional bypass element on its first fanin with capture/shift/update test-mode fanins.
2. **Database schema — done.** The additive `.dfdb` minor 1.8 `boundary-cells` section is written only when boundary cells are present. Files without boundary cells stay at 1.3/1.6/1.7; tests cover older-minor loads and newer-minor refusal.
3. **Insertion pass — done.** `src/core/bscan/insert.{h,cpp}` implements `insert_bsr_netlist`: materialize, build the BSR map with `insert_bsr`, refuse any BSC001–BSC004 error, insert one boundary cell per non-TAP package pin between the pad net and the core port, keep the functional bypass path, connect three-state controls, order the shift chain with cell 0 nearest TDO and TDI into the highest index, and add the named capture/shift/update test-mode nets. The input design is never overwritten.
4. **TAP netlist insertion — not done.** The TAP controller and instruction register still exist only in the simulator model; the inserted netlist has no TAP gates and `tdo` is not driven by the boundary chain.
5. **Command — done.** `insert_bscan_netlist` writes the inserted `.dfdb`, the insertion report and the optional BSR map. It exits 1 on bad options or an input-overwrite attempt and 2 on a load, package, DRC or insertion refusal. `insert_bsr` stays the read-only map command.
6. **Verification — partial.** Unit and CLI tests cover cell count and order, every pin direction and control combination, functional-path preservation, shift-chain continuity, refusals and `.dfdb` round trip. The `bscan-insertion` check in `verify_bscan` is **not done**: there is no integrated functional-mode bypass equivalence proof and no EXTEST/SAMPLE replay against the inserted netlist.

Original plan steps, kept for traceability:

1. **Database model.** Add `db::GateType::BoundaryCell` and a
   `BoundaryCellRecord` (cell type, package pin, port, direction, control cell
   index) in `src/core/db/ids.h`, `design.h` and `db.h`. Update flatten, ATPG
   and simulation switches that enumerate `GateType`, and make the boundary
   cell a functional bypass element with capture/shift/update state.
2. **Database schema.** Add an additive `.dfdb` minor (1.8) section for boundary
   cell records and BSR metadata, written only when boundary cells are present.
   Files without boundary cells stay at 1.3/1.6/1.7; new tests cover loading
   older minors and rejecting a newer minor. Add the matching `boundary_cells`
   view to `FlatNetlist`.
3. **Insertion pass.** Add `src/core/bscan/insert.{h,cpp}` with
   `insert_bsr_netlist(const db::DesignDb&, const PackageMap&,
   const BsrInsertOptions&)`: materialize the flattened design as
   `insert_scan` does, build the BSR map with `insert_bsr`, refuse any BSC001–
   BSC004 error, then insert one boundary cell per non-TAP package pin between
   the pad net and the core port. Keep the original functional path for
   bypass/SAMPLE, connect three-state controls to their control cells, order
   the shift chain cell 0 nearest TDO with TDI into the highest index, and add
   the named capture/shift/update test-mode nets. The pass never overwrites its
   input design.
4. **TAP netlist insertion.** Extend the same pass (WP-502) to instantiate the
   16-state TAP controller and instruction register on the existing `tck`,
   `tms`, `tdi`, `tdo` and optional `trst_n` ports and connect it to the
   boundary register. Until this step lands, the TAP exists only in the
   simulator model.
5. **Command.** Add `gmax insert_bscan_netlist <design> <package>
   <output-design> <report> [--bsr map.json] [--ir-length N] [--idcode HEX]
   [--instructions LIST]`. It writes the inserted `.dfdb`, the BSR map and the
   report; it exits 1 on bad options and 2 on a load, package, DRC or insertion
   refusal. `insert_bsr` stays the read-only map command.
6. **Verification.** Add unit and CLI tests for cell count and order, every
   pin direction and control combination, functional-path preservation,
   shift-chain continuity, refusal cases (missing TAP, unknown port, missing
   control, occupied cell), and `.dfdb` round trip. Add a `bscan-insertion`
   check to `verify_bscan` only after insertion works: it must prove
   functional-mode bypass equivalence between the input design and the
   inserted design with test mode off, and replay EXTEST/SAMPLE vectors against
   the inserted netlist.

### 11.2 Limits that keep G5.1 open

- **TAP is not in the netlist.** WP-502 implements the TAP only as a simulator
  model. G5.1's "TAP present" is not checked on an inserted netlist, and `tdo`
  is not driven by the boundary chain.
- **Functional-mode bypass equivalence is not proven by a gate.** The `bscan_insert` unit test compares scalar simulation of the input and inserted fixtures on every input pattern with test mode off, and the insertion pass preserves the bypass path, but no integrated equivalence check exists and the `bscan-insertion` verification check is not added.
- **TBD-13 is absent.** There is no grx930 or G100 package/bond map; the
  package map is a synthetic fixture, so pad-to-pin coverage and cell type
  assignment for real pads are unchecked.
- **TBD-16 is absent.** The board model is a fixture; no real interconnect
  model exists.
- **No independent or vendor check.** No independent 1149.1 BSDL validator,
  no BSD Compiler comparison and no silicon result exists; those legs also keep
  G5.2 open.
- **No inserted-netlist DRC or replay.** The WP-505 DRC report runs on the BSR
  map and fixture design, not on the output of `insert_bsr_netlist`, and no
  replay-versus-simulation comparison exists on an inserted netlist.

The spec and plan status moves only after TAP insertion, the functional-mode
bypass equivalence proof and DRC on a real package map are implemented and
checked. Until then G5.1 stays **not met** and the spec stays partial.
