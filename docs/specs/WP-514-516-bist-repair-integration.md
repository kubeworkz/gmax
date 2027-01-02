# WP-514–WP-516 — BIST repair, integration, verification and ATE vectors

- Status: first implementation, awaiting review.
- Owner: DFT (WP-514, WP-515), VER/ATE (WP-516).
- Packages: WP-514 *Repair analysis*, WP-515 *BIST integration and mode DRC*,
  WP-516 *BIST verification and ATE vectors* (plan section 8.3).

## 1. Scope

This slice extends the WP-511–WP-513 single-macro model into a full-design
memory BIST flow:

- `src/core/bist/repair.*` — WP-514 row/column repair analysis (BIRA), generic
  fuse map and fuse signature;
- `src/core/bist/integration.*` — WP-515 full-design instance walk, one muxed
  BIST controller, per-instance collars with functional bypass, retained
  pass/fail and signatures, mode DRC, and a shared-controller execution model;
- `src/core/bist/verification.*` — WP-516 defect-injected runs per macro fault
  class, memory-only coverage accounting, warning closure and BIST-mode ATE
  vectors;
- `src/core/bist/controller.*` — synchronous read controller and runtime shape
  masks for the shared controller;
- `src/core/bist/march.*` and `collar.*` — shape limits now span the full
  1..24 address bits and 1..256 data bits used by the SRAM intake;
- `src/core/sim/memory.*` — one model per SRAM instance and clock-sampled
  evaluations (`evaluate_clocked`).

TBD-15 (production redundancy and eFuse specification) is still absent. WP-514
therefore emits a generic deterministic fuse map and signature, not a
programmable vendor eFuse image.

## 2. WP-514 repair analysis

`analyze_repair(shape, defects, config)` validates the macro geometry and the
configured spare rows and columns, deduplicates the injected cell defects, and
searches for a repair with the fewest spare lines. Ties are broken by the sorted
row list and then the sorted column list, so the result is deterministic.

- A repair selects at most `redundant_rows` rows and `redundant_columns`
  columns. Every defect must lie in a selected row or column.
- When no repair covers every defect, `repairable` is false, `has_fuse` is false
  and `uncovered` lists the sorted defects. The analyzer does not invent a
  partial repair.
- A repairable plan encodes each spare slot as an index field: row slots use
  the row address width, column slots use the width needed for the column count.
  An unused slot is all ones. Bits are packed LSB first into fuse words.
  `fuse_signature` is CRC-32/ISO-HDLC over the fuse bits in order, initial value
  `0xffffffff`, final XOR `0xffffffff`.
- `parse_defects` and `read_defects_file` read a JSON array of objects with
  `row`/`column` or `address`/`bit` fields. Negative or non-integer values are
  refused.

Command line:

`gmax analyze_repair <macro.json> <defects.json> <report.json> [--rows N] [--columns N] [--fuse-word-bits N]`

`--rows` and `--columns` are 0..16 (default 1); `--fuse-word-bits` is 1..63
(default 32). A repairable analysis writes the report and exits 0. An
unrepairable analysis writes the report with `repairable:false` and exits 2.
Bad options exit 1; an unreadable macro or defect document exits 2 and writes
no report.

`repair_report_json` writes the macro, shape, spares, defect count, selected
rows and columns, fuse words, fuse signature and uncovered defects. The report
notes that the map is generic until TBD-15 is frozen.

## 3. WP-515 integration and mode DRC

`plan_design_bist(database, sequence)` walks the hierarchy in deterministic
instance-path order and collects every instance of an attached SRAM macro. It
records the maximum address and data widths, the select width needed for all
instances, and refuses duplicate paths, unattached `MEMORY` modules, invalid
shapes and sequence/shape mismatches. A design with no attached SRAM instance
is refused.

`run_bist_mode_drc(database, plan, options)` reports:

| Code | Severity | Condition |
|---|---|---|
| BIST001 | error | plan or attached-instance problem |
| BIST003 | error | SRAM instances use more than one clock net |
| BIST004 | error | top module already uses a reserved BIST mode pin |
| BIST006 | error | macro shape is invalid |
| BIST007 | error | macro pin connection is missing or the instance is absent |
| BIST009 | error | pipeline depth or module identifier is invalid |
| BIST011 | warning | MATS+ is selected; coupling coverage is not targeted |

`generate_design_bist(database, options)` refuses any DRC error, then emits one
subsystem module plus one `configurable_shape` controller module.

`insert_bist_netlist(database, options)` also updates the design database. It
keeps every SRAM instance path and attached macro metadata, and inserts:

- collar gates inside each attached macro module around its `MEMORY` gate: a
  `Mux2` on enable, write-enable, address and write-data select between the
  functional pin and the shared controller, and a read-isolation `Mux2` on the
  read-data output. The macro module gains `bist_en`, the shared
  `bist_ctrl_*` inputs and a `bist_mem_rdata` output;
- one shared controller instance and module (`sram_bist_controller` by default)
  with `bist_ctrl_en`, `bist_ctrl_we`, `bist_ctrl_addr`, `bist_ctrl_wdata`,
  `bist_ctrl_rdata` and the `cfg_addr_mask`/`cfg_data_mask` connections. The
  inserted controller module is a primitive-gate netlist (DFF state registers,
  counter, comparator, signature XOR and enable/address/write-data decode)
  with no `BLACKBOX` cells. Its bus ports (`mem_rdata`, `mem_addr`,
  `mem_wdata`, `signature` and the config masks) carry logical widths in the
  module port-width metadata;
- top-level mode inputs (`rst_n` if absent, `bist_en`, `bist_start`,
  `bist_sel_<bit>`), top-level `bist_busy`/`bist_done`/`bist_fail`/
  `bist_signature` outputs, per-instance select decode, and one retained
  done/fail/signature register set per instance with summary
  `bist_done_retained`, `bist_fail_retained`, `bist_pass_retained` and
  `bist_signatures_retained` outputs;
- nested SRAM hierarchies are supported by routing `bist_inst_en_<index>` down
  and `bist_mem_rdata_<index>` up through the ancestor module ports.

The inserted netlist flattens cleanly. `MEMORY` and `BLACKBOX` outputs count as
opaque boundaries in flattening, so the controller feedback path to the memory
inputs is not a combinational loop. Functional-mode memory simulation and
planning/verification still work on the inserted database. A design that
already carries BIST mode pins or a controller instance is refused.

**Port-width metadata and controller gate netlist.** The design database now
stores per-module port-width metadata in `.dfdb` minor 1.9 (`Module::port_widths`,
encoded in the optional `port-widths` section). The inserted controller and the
macro collar BIST ports record the maximum shape widths from the plan (for
example `mem_addr` 2 bits and `mem_wdata` 4 bits). The controller module contains
primitive `Tie0`/`Tie1`, `Not`, `And2`, `Or2`, `Xor2`, `Mux2`, `Buf` and `Dff`
gates with no `BLACKBOX` placeholders. The integration report records
`netlist.controller_implementation = "primitive_gates"`,
`netlist.controller_gate_netlist = true`, `netlist.port_width_metadata = true`
and the maximum address/data widths. The scalar flattened primitive net list
still uses one net per bus at the existing `MEMORY` boundary, so the controller
gates decode the scalar memory-model channel while the port-width metadata keeps
the logical bus widths for bus-aware consumers.

- The subsystem has one controller instance and a select mux over all SRAM
  instances.
- Each instance has an independent collar: `func_*` bypasses to `mem_*` when
  that instance is not in BIST mode, and the functional read data is isolated to
  zero while BIST owns the macro.
- The shared controller receives `cfg_addr_mask` and `cfg_data_mask` for the
  selected instance, so macros with smaller geometry run for their own depth and
  width with the same controller.
- The subsystem keeps per-instance `bist_done_retained`,
  `bist_fail_retained`, `bist_pass_retained` and
  `bist_signatures_retained` registers. A start clears only the selected
  instance's retained result; a completion latches fail and signature for the
  selected instance.
- The generated RTL is deterministic and compiles with Icarus Verilog.

`run_design_bist(plan, sequence, faults)` runs the shared controller schedule
over every instance in path order. Faults are keyed by instance path; an empty
path applies to all instances. Each instance gets a fresh `SramMemory` and an
independent signature and result.

Command line:

`gmax insert_bist <design.dfdb> <rtl> <report.json> [--output-design out.dfdb] [--sequence NAME|FILE] [--module-name NAME] [--controller-module NAME] [--pipeline-stages N]`

The default sequence is `march_c_minus`. The command prints the instance count,
maximum shape, select width, DRC result, inserted controller/collar/gate counts
and output paths. It updates `<design.dfdb>` in place unless `--output-design`
names a different output database. The JSON report adds a `netlist` object with
`inserted`, `controller_instances`, `collar_instances`, `inserted_gates`,
`controller_implementation`, `controller_gate_netlist`, `port_width_metadata`,
`max_address_bits` and `max_data_bits`.
Refused integration writes no database, RTL or report.

## 4. Synchronous controller and clocked scalar simulation

The generated WP-513 controller now uses a synchronous memory read path. A
write completes in one clock. A read presents `mem_en`, `mem_we` and `mem_addr`
in the request cycle, and consumes `mem_rdata` in the following capture cycle.
The signature and pass/fail stream are unchanged from `run_march`, so existing
pinned signatures stay the same.

`ControllerOptions::configurable_shape` adds `cfg_addr_mask` and
`cfg_data_mask`. The standalone `run_bist` controller leaves this off; the
shared WP-515 controller turns it on. Address wrap and expected read data use
the masks, and CRC-32 folds only the masked data bits.

`MemorySimulator::create` now creates one model per SRAM instance path, so two
instances of one macro module keep independent arrays. Existing `model(name)`
returns the first model for that macro; `model_for_instance(path)` selects one
instance. `evaluate()` remains the combinational WP-511 contract.
`evaluate_clocked()` samples each binding's clock net: a rising edge performs
the enabled write and captures the addressed read data, and the captured data
is driven until the next rising edge. A low clock or no edge performs no write.

`run_bist` and `write_collar` now accept 1..24 address bits and 1..256 data bits,
matching the SRAM intake. The earlier 1..16 and 1..64 CLI limits are removed.

## 5. WP-516 verification and ATE vectors

`verify_bist_design(plan, options)` runs the selected sequence clean and then
with injected memory faults on every instance. For each macro it injects:

- stuck-at-0 and stuck-at-1;
- blocked 0 -> 1 and 1 -> 0 transitions;
- an inversion coupling fault on a distinct victim cell;
- a word-line stuck-open fault, and a word-line stuck-high fault when the macro
  has more than one word.

A fault is detected when the faulty run raises `fail` or moves the signature
away from the clean run. Coverage is reported per fault class and per instance.
The default target is 0.95 per macro class and can be changed with `--target`.
`memory_coverage` is its own pool with its own cell, injected and detected
counts. `logic_coverage` is `null`; memory faults never enter the logic
coverage denominator. Warnings list any class below target, and
`warning_closure` is true when no warning remains.

`build_bist_ate_patterns` emits a canonical `PatternIr` for the shared
controller. Signals cover clock, reset, BIST enable, start, select bits, done,
fail and the 32 signature bits. Each instance gets one pattern: reset, select,
start, enough clock edges for its operation and synchronous read count, then a
final compare of `bist_done = 1`, `bist_fail = 0` and the clean signature bits.
The vectors pass `valid_ir` and round-trip through the STIL writer and reader.
The CLI writes STIL, WGL and tester files from the same IR.

Command line:

`gmax verify_bist <design.dfdb> <report-dir> [--sequence NAME|FILE] [--target 0..1]`

The directory receives `bist_verification.json`, `bist_vectors.stil`,
`bist_vectors.wgl` and `bist_vectors.tester`. The command exits 0 when the run
is valid and coverage meets the target; otherwise it exits 2.

## 6. Verification

- `bist_extensions` unit test (`tests/unit/bist_extensions_test.cpp`): repair
  search, determinism, fuse packing/signature, unrepairable and refused cases;
  41-instance integration planning, one controller and subsystems, retained
  outputs, runtime masks, DRC conflict/clock errors and MATS+ warning; shared
  run with one faulted instance; defect-injected verification with 100% class
  coverage, separate memory coverage, invalid target and vector determinism;
  two-instance clocked `MemorySimulator` write/read/independence checks;
  netlist insertion checks the inserted controller instance, 41 collared SRAM
  instances, collar `Mux2` gates, retained flops, preserved instance paths,
  second-insertion refusal, verification on the inserted database, and clocked
  functional-bypass write/read simulation through the inserted netlist.
- `bist.extensions` process test (`tests/process/bist_extensions.cmake`): builds
  a 41-instance design (40 sram_a 2 x 4 plus one sram_b 1 x 2) and runs the
  removed CLI bounds, repairable/unrepairable repair analysis, `insert_bist`
  with the updated database and netlist report fields, `verify_bist` on the
  inserted database with memory coverage and all three ATE vector formats, and
  refused input/second-insertion checks.
- `bist.rtl` process test: the synchronous controller testbench compiles and
  simulates the generated MATS+ and March C- controllers against the engine
  signatures and a stuck-at-1 memory.
