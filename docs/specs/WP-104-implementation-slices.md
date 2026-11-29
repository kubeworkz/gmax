# WP-104 — Implementation slices

- Status: **Done — slices 1–4 merged on `main` (`2c2a2a5`, 2026-11-29); the
  definition of done in section 8 is met.**
- Owner: ATPG.
- Package: WP-104 *Full-scan ATPG semantics* (plan section 5, 8 ew, depends on
  WP-102 and WP-007).
- Design: `docs/specs/WP-104-scan-frame-model.md` (this plan implements it).
- Written against the code at `766182c`. Each slice below records where it
  landed and any deviation from its sketch; the design note's section 12 is the
  as-built record of the model.

> This broke WP-104 into four slices that each land green. It is not the design
> record — `docs/specs/WP-104-scan-frame-model.md` remains the source of truth
> for what each piece means — and every slice below now carries its status and
> any deviation from the sketch it was written from.

## 1. Ordering and ground rules

The order follows the design note's dependency chain: nothing can build a
frame until the chain map and PPI/PPO view exist, nothing can grade in a frame
until frames exist, and the fully-scanned set test needs the observation set a
frame produces.

Every slice follows the same rules:

- one slice, one PR, tests in the same commit; no slice leaves `main` with a
  failing `ctest`, `check-format.sh` or `check-doc-drift.py`;
- `-Werror` stays on, no new dependency, no `.dfdb` format change;
- determinism is tested per slice, not at the end: two runs, one and N
  threads, byte-identical output (ADR-011);
- each slice names the existing tests it must leave untouched. A slice that
  moves one of those numbers explains why in its commit body.

## 2. Slice 1 — Chain map and PPI/PPO view (2 ew)

**Status.** Merged as `91c993b` (PR #29). Tests: the `scan_map` unit test; no
process test, as this plan says. The naming risk this slice carries was decided
as it proposed — the model lives in `gmax::scan`, next to `dft`'s procedure
types.

**Deviation.** `derive_chain_map` takes only the flat netlist, not the name
table: the fallback map names no chain, no pin and no scan-enable, so a name
table would be an unused parameter.

**What lands.** A pure addition under `src/core/dft/`: `scan_map.h/.cpp` with
`scan::ChainMap` (chains, bit order, scan-in/out, enable, `derived`),
`scan::derive_chain_map(flat, strings)` for the fallback map over
`GateType::ScanCell` in gate order, and `scan::ScanView` exposing per cell
`{cell, q_net, d_net, clock_net, chain, bit}` built from a map. No handler
change, no behaviour change.

**Why first.** It is the only slice with no dependency, and it is where the two
facts every later slice relies on get pinned: which net is the D input (first
fanin, the slot `constraints.cpp:293` already reads as the clock's neighbour),
and that an unmapped `Dff`/`Dlat` is not in the view.

**Tests**

- `tests/unit/scan_map_test.cpp`: cells appear in netlist gate order; Q is
  `out_net[gate]`; D is the first fanin and the clock the second; an unmapped
  `Dff` is absent from the view but present in the netlist; a design with no
  `ScanCell` yields an empty map with `derived: true`; the same design always
  yields the same map.
- Nothing in `tests/process/`; the fallback map is not yet reachable from the
  CLI.

**Handler change.** None. `commands.cpp` does not include the new header yet.

**Risk.** Naming: `scan` as a namespace next to `dft::CaptureProcedure`. Decide
it here and keep it; the design note already uses `scan::ChainMap`.

## 3. Slice 2 — Frames and the observation set (2 ew)

**Status.** Merged as `8dc61c1` (PR #30), with the mask fix following in
`6249d33`. Tests: the `scan_frame` unit test; no process test, as this plan
says, and no existing test moved.

**Deviations.** `build_frames` takes the PPI/PPO view rather than the chain map,
because a frame needs each cell's Q, D and clock nets, and it reads the mask
from the procedure's declared intermediate state instead of a separate mask
argument, so two copies of the mask cannot disagree. Clock names reach a frame
resolved, as `FrameClock`, because a timing set is name-based while a cell knows
only its clock net. `frame_observables` also keeps a masked PPO in the capture
list with its `mask_cycle` rather than dropping it, so the mask reaches collapse
and grading instead of being decided in the list.

**What lands.** `scan_frame.h/.cpp`: `FramePhase {Load, Capture, Unload,
Compare}`, `ScanFrame` (phase, cycle, group, pulses, PPI seeding as
`Loaded(value) | Captured | X`, observations with expected values and mask
cycle), `build_frames(procedure, map, mask)` and `frame_observables(frames)`
returning the capture-frame list (primary outputs plus mapped D nets, mask
applied) and the unload list (PPOs in chain order).

**Why second.** It turns the design note's four phases into a value a unit test
can assert without a database or a CLI run. The sequential-reuse and padding
rules get fixed before any grading result depends on them.

**Tests**

- `tests/unit/scan_frame_test.cpp`: a `simultaneous` single-cycle procedure
  yields load → capture → unload → compare; a `grouped` procedure with two
  edges orders the pulses by edge; a `sequential` procedure reuses cycle *c*'s
  captured PPIs as cycle *c+1*'s and inserts no second load; a chain shorter
  than the longest pads with X; observation order follows netlist order, not
  chain order; a masked domain's PPIs are X in the next frame while its D
  observation in the capturing frame survives; the unload list equals the PPOs
  in bit order.
- Determinism: `build_frames` twice on the same input compares equal.

**Handler change.** None yet.

**Risk.** The mask-lands-on-PPI decision from the design note's section 10
becomes concrete here. If the decision flips to the observation, only this
slice changes, which is why it lands before the handler.

## 4. Slice 3 — Grade in the capture frame (2 ew)

**Status.** Merged as `287a676` (PR #31), with the gate re-pin that followed it
in `3cc5ee2`. Tests: `cli.capture-frame-observation`, `cli.capture-frame-seed`
and `cli.capture-frame-mask`, each with a deterministic repeat; the fixture
gained the four modes they need.

**Expected numbers that moved.** `cli.capture-mask` detects 3 of 4 instead of 2
of 4 in its unmasked run and masks 2 instead of 1 in its masked run, because the
fixture's scan-cell Q nets are now seeded PPIs and its primary output is
reachable through them; the dead flop stays untestable and no detected count
fell, which is the monotonicity this slice asks for. `cli.pattern-replay` is
unchanged, as are `cli.iscas85` and `cli.threads`. The gate pack was re-pinned in
the same PR for the added report shape, and its note records that no flow
identity — netlist, fault-list or coverage count — moved.

**Deviation.** The capture list carries the mask rather than subtracting it, and
the graded run excludes masked entries from the list it collapses and grades and
does not seed their PPIs, so a masked fault means what ADR-013 section 2 says it
means. The reachability pass keeps its place on top of the frame list; moving
that last step is WP-209's mask accounting.

**What lands.** The one slice that changes `run_atpg`'s result. In
`run_atpg_handler`:

- the `primary_outputs(...)` call at line 557 becomes the frame model's
  capture-frame observation list (primary outputs plus mapped D nets, minus
  the mask), and the mask keeps its place but is applied to PPIs rather than
  to same-frame observations;
- `collapse_stuck_at_faults` and `grade_fault` take the frame's PPIs as
  seeding, so a fault behind a scan cell's Q is reachable and a fault
  observable only at a D input is detected;
- `pattern_context` records the new observation list; nothing in `pattern.h`
  changes in this slice, so `patterns.json` gains D-net observations but no new
  field;
- the manifest gains the chain-map identity beside `constraints_hash` (payload
  hash plus `derived`), because the observation set now depends on it.

**Why third.** Until grading uses the frame, WP-104 has no observable effect,
and the earlier slices' tests can be written without a report.

**Tests**

- `tests/process/capture_frame_observation.cmake` (new fixture, or a new case
  in `capture_refusal_fixture`): a fault detectable only at a scan cell's D
  input is `detected` with the frame model; the coverage and pattern reports
  name that net as an observation.
- `tests/process/capture_frame_seed.cmake`: the same design with the PPI left X
  grades the fault `untestable`, and with the load frame `detected` — the test
  fails if seeding is skipped.
- `tests/process/capture_frame_mask.cmake`: the masked-domain case from slice
  2 through the CLI: the same-frame D observation survives and the next
  frame's PPIs are X.
- Existing tests expected to move: `cli.run-atpg`, `cli.capture-mask`,
  `cli.pattern-replay`, `cli.iscas85` and `cli.threads` may change coverage
  counts or pattern bytes because D inputs became observable. Each change is
  reviewed as "did collapse improve as predicted", not waved through as a
  re-baseline; `cli.threads` must still compare 1 vs 4 threads byte for byte.
- Determinism: `cli.threads` plus a repeated-run comparison in
  `capture_frame_observation.cmake`.

**Handler change summary.** One list becomes two (capture-frame and unload),
the mask applies one frame earlier, collapse and grading read the new list,
and the manifest records the map. The refusal block, exit codes, report
directory handling and fault-count output lines are untouched.

**Risk.** This slice can move a coverage number, and therefore a gate hash.
Before merging, check whether `docs/gates/G0-gate-pack.md` pins any coverage or
pattern hash that would move; if it does, the slice carries the re-pin and the
gate pack records why. Collapse on the ISCAS'85 fixtures should be monotone
(detected can only rise, untestable can only fall); a fall in detected is a
bug, not a baseline change.

## 5. Slice 4 — Condition 2 as a set test (2 ew)

**Status.** Merged as `b00111e` (PR #32), with the gate re-pin that followed it
in `2f62561`. Tests: `cli.capture-refusal-unstitched`, the predicate cases in
`capture_refusal_test`, and `cli.capture-refusal-intermediate` unchanged.

**Deviations.** Two, both forced by what the model carries. The overload takes
the procedure's clock names resolved to nets — the `FrameClock` list
`build_frames` already takes — because a `ScanCellView` holds a clock net while a
procedure holds a clock name, and a name that resolves to nothing counts as
nothing mapped rather than everything. And a document names a cell by the net it
drives, because the flattened netlist keeps no per-gate name: `n_a0` is the Q net
of the cell it identifies, which is also the PPO the frame model observes.

**What lands.** The refusal predicate switches from counts to membership.
`capture_refusal` gains a map-aware
`find_capture_refusals(procedure, constraints, clock_gates, scan_view)`
overload; the counts-based call stays for the derived-map case so the number
cannot change under it. The fact line's numerator becomes the count of the
domain's captured cells whose D is in the capture-frame observation set.

To make the change testable through the CLI, this slice adds one intake
surface: `--scan-map <file>`, a small JSON document listing chains and their
cells in bit order, read against the design exactly as `--profile` is read
against the constraints (unknown cell refused, duplicate refused, exit 2). It
is provisional in the same sense the profile is provisional before TBD-06:
WP-102 will own the real map, and the flag is recorded in the manifest as an
input hash with `derived: false`.

**Why last.** It is the only piece whose observable behaviour is a refusal, and
the boundary case that motivates it (a scan cell left out of every chain)
cannot be expressed until a map can say so.

**Tests**

- `tests/process/capture_refusal_intermediate.cmake` must pass unchanged:
  under the derived map its numbers are today's numbers.
- `tests/process/capture_refusal_unstitched.cmake` (new): 8 of 8 cells marked
  scan, 2 absent from the `--scan-map`, refuses with `6 of 8` — the mutation
  test the design note asks for, which fails under the count predicate and
  passes under the set predicate.
- `tests/unit/capture_refusal_test.cpp`: predicate-level cases for masked,
  all-mapped, partially mapped, `Dlat`-only and final-cycle-only domains.
- Determinism: the refusal block is byte-identical across two runs and across
  thread counts, as the existing refusal tests already assert.

**Handler change.** `run_atpg_handler` builds the map (from `--scan-map` or
derived), passes the view to both the frame model and the refusal check,
validates the map before the refusal block, and records the map hash in the
manifest. Order, exit code, header and stream are unchanged.

**Decision.** The provisional `--scan-map` input is in slice 4. The alternative —
land the predicate with unit tests only and let it wait for WP-102's real map —
is rejected: the design note's central claim is that condition 2 is a membership
test, and the single case that separates it from today's counts, a scan-labelled
cell that is in no chain, cannot be expressed through the CLI without a map
input. Unit coverage alone would leave the observable change (the numerator
dropping from 8 to 6) untested at process level, and WP-102 is not on this
package's critical path, so waiting would leave the predicate unexercised
against a real design for an unbounded time.

Two properties keep the surface provisional rather than a format. The reader is
a thin adapter — validate the document, build `scan::ChainMap`, hand it to
`scan::ScanView` — so when WP-102 lands its own map the adapter is replaced, not
extended; and every run records whether its map came from a file (`derived:
false`) or from the fallback (`derived: true`), so no output is ambiguous about
which one produced it. `--profile` is the precedent: also a provisional intake
surface, also validated against the design with exit 2 on an unknown or
duplicate entry, and it has not hardened into an interface anyone depends on.

**Residual risk.** A user could script against the JSON before WP-102 lands. The
mitigation is that the document stays small and descriptive (chains, their cells
in bit order, nothing about assignment), nothing is written back to a `.dfdb`,
and the format is documented only in this plan, so replacing it in WP-102 breaks
scripts visibly at parse time rather than silently changing a result.

## 6. Sequence at a glance

| Slice | Files | Handler change | New tests | Behaviour visible | Status |
|---|---|---|---|---|---|
| 1 | `src/core/dft/scan_map.{h,cpp}` | none | `scan_map_test` | none | merged `91c993b` |
| 2 | `src/core/dft/scan_frame.{h,cpp}` | none | `scan_frame_test` | none | merged `8dc61c1` |
| 3 | `src/core/dft/*`, `src/shell/commands.cpp` | observation list, PPI seeding, mask point, manifest map hash | `capture_frame_observation`, `capture_frame_seed`, `capture_frame_mask` | coverage and patterns | merged `287a676` |
| 4 | `capture_refusal.{h,cpp}`, `commands.cpp`, `--scan-map` reader | map input, set predicate, fact line | `capture_refusal_unstitched`, refusal unit cases | refusal boundary | merged `b00111e` |

Cumulative effort is the plan's 8 ew; 2 ew per slice is the indicative split,
not a commitment.

## 7. What is deliberately outside these slices

- **Pattern IR frames and the STIL boundary.** `pattern.h` stays a single
  compare frame in all four slices. Storing the load/unload sequence, extending
  the canonical hash over frames, and the writer are WP-106's slice, and its
  first PR should consume slice 2's `ScanFrame` rather than invent a second
  representation.
- **Chain assignment.** No slice decides how cells are distributed across
  chains; the `--scan-map` file and the derived map both describe a map,
  neither makes one.
- **The `--scan-map` file format.** It is a test surface, not an interface.
  WP-102's map supersedes it, and no component other than the slice 4 reader
  may depend on it.
- **Compaction.** WP-105 merges on the load frame this plan produces; it is not
  part of WP-104 even though slice 2 makes it expressible.
- **Compression, X-source inventory, transition.** WP-202/WP-203, WP-209 and
  WP-301 respectively, as the design note's section 7 says.

## 8. Definition of done for WP-104

Met at `2c2a2a5`, 2026-11-29.

- [x] Slice 4 merged — `b00111e`, merged by PR #32 as `2c2a2a5`.
- [x] A D-only fault detects through the CLI — `cli.capture-frame-observation`.
- [x] A seeded PPI changes a result — `cli.capture-frame-seed`.
- [x] A masked domain is X in the next frame and observable in the capturing one —
      `cli.capture-frame-mask`, plus the `scan_frame` masked-domain cases.
- [x] The unstitched-cell case refuses while the counts case does not —
      `cli.capture-refusal-unstitched` refuses with 6 of 8, and
      `cli.capture-refusal-intermediate` passes unchanged under the derived map.
- [x] 1-vs-N-thread output is byte-identical — `cli.threads`.
- [x] The manifest carries the map hash and `derived` — asserted by
      `cli.capture-frame-observation` and `cli.capture-refusal-unstitched`.
- [x] `check-format.sh`, `check-doc-drift.py` and the full `ctest` matrix are
      green — `ctest --preset debug` 56 of 56 locally, and the `main` push run
      `46313809266` passed all ten jobs.
- [x] `docs/specs/WP-104-scan-frame-model.md` is a record of what was built —
      status Record and its section 12, the same pass PR #27 made for the ADR-013
      section 4 note.

## References

- `docs/specs/WP-104-scan-frame-model.md` (the design these slices implement)
- `dft-atpg-implementation-plan.md`, WP-104, WP-105, WP-106, sections 5 and 9.2
- `dft-atpg-platform-architecture-grx930-g100.md`, sections 9.5, 9.7, 9.8,
  9.9 and 12.1
- `docs/adr/ADR-010-pattern-ir.md`, `docs/adr/ADR-011-deterministic-threading.md`
  and `docs/adr/ADR-013-multi-clock-capture.md`
