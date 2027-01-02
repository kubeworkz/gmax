# WP-101/WP-102 — scan insertion and chain stitching

- Status: **implementation note, no gate effect.** It describes the
  library-independent insertion slice and its evidence on a representative
  64-flop fixture.
- Gate effect: **none.** WP-101 is not authorized, and G0-D04 and G0-D05
  remain open (G0 sign-off package sections 7 and 8).
- Scope: WP-101 scan replacement and WP-102 chain stitching for the `gmax`
  tool. TBD-01 and TBD-03 frozen grx930 artifacts are not in the repository;
  this note records what the tool accepts and what a real run still needs.

## 1. Why the Verilog path had no scan cells

The Yosys importer emits `Dff` and `Dlat` gates only. `--scan-map` and
`derive_chain_map` accept only `GateType::ScanCell`, so an uninserted netlist
had no scan cells to map. This slice adds the producer: `insert_scan` replaces
each rising-edge `Dff` with a `ScanCell` gate, preserves its output net, clock,
enable and asynchronous controls, and adds the scan mux or dedicated scan cell.

## 2. Command

```text
gmax insert_scan <design> <liberty> <scan_cells> <scan_spec> <report>
    --design <out.dfdb> --scan-map <map.json>
    --netlist <out.v> --def <out.def>
    [--top <module>] [--sdc <constraints.sdc>]
```

- `<design>` is a flattened `.dfdb` or a gate-level Verilog netlist. A Verilog
  input needs `--top` and runs the pinned Yosys recipe with the Liberty set
  loaded through `read_liberty -lib`; the decomposed library resolves the
  cells.
- `<liberty>` is one Liberty file or a comma-separated Liberty set.
- `<scan_cells>` is the scan-cell mapping table in JSON with one row per
  sequential cell type, carrying the twelve G0 section 6.2 columns:
  `library_cell`, `sequential_type`, `data_pin`, `clock_pin`, `enable_pin`,
  `async_pins`, `scan_data_pin`, `scan_enable_pin`, `scan_out_pin`,
  `active_levels`, `scan_equivalent_cell` and `source`.
- `<scan_spec>` is a JSON declaration of the TBD-03 insertion fields:
  `chip`, `block`, `scan_style` (`mux_d`, `dedicated` or `hybrid`),
  `scan_enable`, `test_clocks`, `chain_count`, `max_chain_skew`, `lockup`,
  `scan_in_prefix`, `scan_out_prefix` and `acknowledge_fallback`. This is the
  same provisional JSON substitution the capture profile uses until TBD-03
  freezes its YAML file.
- Every output path is explicit. `insert_scan` never overwrites the input
  design.

## 3. Replacement and stitching

- **Style.** `mux_d` inserts one `Mux2` before every scan cell with fanins
  `{scan-in, functional D, scan enable}`; `Mux2` select 1 chooses scan-in and
  select 0 chooses D, so `SE=0` keeps the original functional data. `dedicated`
  uses the library `test_cell` scan-equivalent cell with its mapped scan pins
  and inserts no mux. `hybrid` uses the dedicated cell when the mapping row
  names a complete scan equivalent and falls back to mux-D otherwise.
- **Preservation.** Data, clock, enable, async clear/preset and clock edge are
  copied from the replaced flip-flop. `ScanCell` now carries those controls in
  the database and `.dfdb` validation, like `Dff`.
- **Latches.** Latches are refused in v1 with a diagnostic instead of being
  silently left unscanned.
- **Mapping checks.** A flip-flop whose library cell has no mapping row, a row
  whose source is `fallback` without `acknowledge_fallback`, a clock outside
  `test_clocks`, and a dedicated row without a usable `test_cell` scan cell are
  each refused.
- **Chains.** Cells are partitioned by clock net; a chain never mixes clocks,
  so no lockup latch is inserted in this slice. The target count is allocated
  across partitions to the largest cells-per-chain ratio, then cells are sorted
  by output net name and packed into the least-loaded allocated chain with the
  lowest chain id as tie-break. The report records the cost function and every
  tie-break. Chain lengths whose `(max - min) / max` exceeds `max_chain_skew`
  are refused.
- **Scan pins.** Each chain adds a scan-in input and scan-out output with
  names from the spec prefixes, plus the scan-enable input. The first cell
  nearest scan-out drives a buffer to the scan-out port; the next cell's Q
  feeds the preceding cell's scan mux scan-in. The map keeps the bit order
  `cells[0]` nearest scan-out and the report numbers bits 1-based from scan-in.

## 4. Outputs

- `<out.dfdb>` holds the scan-inserted database with the selected SDC
  attached when `--sdc` is given.
- `<map.json>` is the `read_chain_map` shape, with each cell named by the net
  it drives and `derived: false` implicit.
- `<report.json>` is `gmax.scan-report/1`: flops, scan cells, style counts,
  chain plan, achieved skew, lockups, cost function, tie-breaks, equivalence
  statement and one entry per cell.
- `<out.v>` is a structural Verilog netlist: combinational assignments, the
  inserted scan muxes, flip-flop `always` blocks for mux-D cells with their
  driven outputs or nets declared `reg`, and library cell instances with scan
  pins for dedicated cells.
- `<out.def>` is a DEF 5.8 scan-chain view with one component per scan cell
  and one net per chain segment. Placement is a deterministic synthetic grid:
  TBD-12 physical data is not an input yet, and the header says so.

## 5. Evidence

`tests/unit/scan_insert_test.cpp` (ctest `scan_insert`) exercises mux-D and
dedicated/hybrid insertion, the map and report, and the refusal paths.
`tests/process/scan.cli` runs `insert_scan` on a 64-flop fixture, checks eight
chains of eight cells, rereads the map, and runs `run_drc` over DFT001–DFT020
with zero errors and zero warnings. When `GMAX_YOSYS` names the pinned Yosys it
also runs the gate-level Verilog fixture through Yosys with the Liberty set.
`run_drc` reports `clean: yes`, `errors: 0`, `warnings: 0`, `findings: 0`.

`tests/process/scan_equiv.cmake` (ctest `scan.equiv`, run when `GMAX_YOSYS`
names the pinned Yosys) is the library-independent `SE=0` equivalence proof.
It runs the same 64-flop fixture through mux-D, hybrid, dedicated and
hybrid-fallback `insert_scan`, ties the scan enable to `0`, removes the
scan-only ports from the proof interface, and uses Yosys `equiv_make`,
`equiv_simple -seq 2` and `equiv_status -assert` to compare it with
`tests/process/scan_equiv_gold.v`, a generic behavioral 64-register
description of the fixture. Dedicated scan cells use the fixture library
`test_cell` semantics from `tests/process/scan_equiv_cell_models.v`: the
fixture `SDFF_X1` has `Q` as `test_scan_out`, `SI` as `test_scan_in`, `SE` as
`test_scan_enable` and `D` as the `ff` next state, so `SE=1` captures `SI` and
`SE=0` captures `D` on the rising clock edge. Each style reports 64 `$equiv`
cells, 64 proven and 0 unproven (`Equivalence successfully proven!`). A
negative control flips one functional D path in a copy of each inserted
netlist and requires the same proof to fail with an unproven cell. The
dedicated-cell model is the fixture library abstraction; it is not a formal
proof against a real TBD-01/TBD-02 library cell.

## 6. Limits and gate status

- A real grx930 netlist, Liberty set, scan-cell mapping and frozen TBD-03 scan
  specification are not present in this repository, and this note does not
  invent them.
- WP-101 is not authorized and G0-D04/G0-D05 remain open; this implementation
  is the tool capability the readiness note calls the scan-cell producer, not
  a gate closure.
- `SE=0` equivalence for mux-D, hybrid and dedicated insertion is proven
  formally on the fixture by Yosys `equiv_make`/`equiv_simple` (`scan.equiv`).
  The fixture proof uses a generic behavioral gold model and fixture `test_cell`
  cell models, and does not replace a formal equivalence run against the real
  TBD-01/TBD-02 library cells.
- No local swap pass, DEF-aware ordering, lockup insertion at compatible
  multi-clock crossings, or power-domain partition is in this slice.
