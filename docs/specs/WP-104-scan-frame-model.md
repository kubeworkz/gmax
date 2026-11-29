# WP-104 — Full-scan frame model: PPI/PPO, the four frames, and the
fully-scanned test

- Status: **Record — built and merged on `main` in slices 1–4.** Section 12
  states what exists; this note remains the design record for what each piece
  means.
- Owner: ATPG, with DFT for the chain map it consumes.
- Package: WP-104 *Full-scan ATPG semantics* (plan section 5, 8 ew, depends on
  WP-102 and WP-007).
- Consumers: WP-105 (compaction v1) and WP-106 (pattern IR and STIL), both of
  which depend on WP-104 in plan section 5.
- Written against the code at `766182c` and re-checked after implementation at
  `2c2a2a5`: `src/core/db/ids.h`
  (`GateType::ScanCell`), `src/core/db/flat.h`, `src/core/db/constraints.h`
  (`ClockGateCount`), `src/core/dft/capture_refusal.cpp` (condition 2,
  lines 201–226), `src/core/dft/capture_mask.h`, `src/core/atpg/podem.cpp` and
  `sat.cpp` (state elements block propagation), `src/core/pattern/pattern.h`
  (the IR slice), and `src/shell/commands.cpp` (`primary_outputs` at 293 and
  557, the single combinational grade).

> This note fixed what WP-104's four deliverables mean and where they plug into
> `run_atpg`; slices 1–4 then built it, and the ordered plan with each slice's
> status is `docs/specs/WP-104-implementation-slices.md`. It decides no chain
> assignment, no compression and no X-source inventory. Where it names behaviour
> as it was, it is quoting `766182c`; section 12 states what the code now does
> and where a decision was recorded differently.

## 1. Scope

WP-104 is *Full-scan ATPG semantics*: PPI/PPO mapping, scan-frame model,
load/capture/unload/compare, and the capture-frame observation set for
detection. Scan insertion (WP-101) and chain stitching (WP-102) produce the
chain map this model consumes; pattern IR and the STIL boundary (WP-106)
consume the frames it produces. Architecture 9.7 defines the four phases and
9.5 names a scan-cell data input as an observable; this note is the
implementation decision those two sections leave open.

## 2. What existed before WP-104, and what was missing

Today a pattern is one combinational frame. `run_atpg` takes
`observables = primary_outputs(...)`, collapses the fault list against that
set, and grades each fault with PODEM and the SAT miter where a state-holding
element is a wall: `podem.cpp:25` and `sat.cpp:434` treat `Dff`, `Dlat` and
`ScanCell` as propagation blockers. A `ScanCell` is therefore an ordinary
sequential cell whose input is never observed and whose output is never
driven. Coverage counts use architecture 9.9's denominators unchanged.

Three consequences follow, and they are the gap WP-104 closes:

1. A fault observable only at a scan cell's D input is graded untestable
   today. Architecture 9.5's detection clause names "a scan-cell data input in
   the capture frame" as an observable; neither engine has one.
2. There is no load phase, so the state a capture frame reads is either X or a
   fault-site seeding assumption the record does not carry. `pattern.h` says
   so, and replay has a dedicated `NeedsStateSeeding` status for it.
3. Condition 2 decides "fully scanned" from counts: `ClockGateCount.captured`
   against `scan_cells` (`constraints.cpp:349`). A `ScanCell` counts as
   scanned whether or not a chain could load it, because no chain exists yet.

WP-104 makes the scan cell what the architecture says it is: a pseudo-primary
input on its Q side, a pseudo-primary output on its D side, with architecture
9.7's four phases as explicit frames.

## 3. The model

### 3.1 Cells, chains, loadability

The model is a **chain map** over the existing database, plus frames that use
it. Nothing is written back to the `.dfdb`: `netlist_hash` and
`constraints_hash` stay as attached, and a design graded with and without a
chain map keeps one netlist identity.

- A **scan cell** is a gate of `GateType::ScanCell`. It is state-holding
  (`db.cpp:247`) and edge-triggered (`constraints.cpp:271`), so it is a capture
  target, but it is *loadable* only if the chain map places it.
- The **chain map** is WP-102's input: for each chain its cells in bit order,
  its scan-in and scan-out pins, and the scan-enable net. WP-104 consumes it
  read-only and never reorders it.
- **Fallback map.** Until WP-102 lands, the model synthesises a deterministic
  map: one chain of every `ScanCell` in netlist gate order, bit order equal to
  gate order, scan-enable unresolved. It is not a physical chain and must
  never be written out as one; it exists so a pre-stitch run behaves as today
  and the frame path is testable now. The run records it as `derived: true`,
  the provenance flag capture procedures already use.
- A cell **not** in the map is a sequential element with no load path. Its Q
  is X at the start of every frame and its D is not an observation.

### 3.2 PPI/PPO mapping

The mapping is a view, not a rewrite of the netlist:

| Database object | Frame role | Rule |
|---|---|---|
| Q net of a mapped scan cell | **PPI** | driven by the load frame, or by the previous cycle's capture |
| D net of a mapped scan cell | **PPO** | observable in the capture frame; compared after unload |
| Q net of an unmapped `Dff`/`Dlat` | state | X, blocks propagation, counts `untestable` |
| primary input | PPI-equivalent | driven by the vector, unchanged |
| primary output | observation | compared in the capture frame, unchanged |

Both nets already exist in `flat.h`: the Q net is `out_net[gate]`, and the D
net is the first fanin — the slot `constraints.cpp:293` already reads as the
sampled clock's neighbour. The map adds no net and no id, which is why a fault
list built before WP-104 stays valid.

Two rules keep the model honest:

- **PPI seeding is explicit.** A frame either loads a value into a PPI or
  inherits the value the previous frame captured. There is no third case and
  no implicit fresh state; a PPI that is neither loaded nor captured is X, and
  the run says so rather than inventing a 0.
- **PPO observation is conditional on the chain.** A D input is an observation
  only when its cell is mapped and its chain position is unloaded and
  compared. That is the same predicate that makes a domain fully scanned in
  section 6, so the two cannot disagree.

### 3.3 The four frames

A pattern is a sequence of frames around one capture event, not one
combinational frame:

1. **Load.** Shift the PPI values in with `SE=1`, one shift per bit position,
   longest chain first, shorter chains padded. The load frame's drive is the
   vector's primary-input values plus the chain data; clocks are not pulsed.
2. **Capture.** `SE=0`, pulse the cycle's clocks exactly as the capture
   procedure says: one group per edge, groups in edge order, no two groups
   sharing an edge unless the procedure declares simultaneous capture. The
   combinational logic from PPIs and primary inputs to PPOs and primary
   outputs is evaluated once per pulse.
3. **Unload.** `SE=1` again, shifting the captured PPO values out while the
   next frame shifts in. A tester does this in one shift sequence; the model
   keeps unload and the next load separate so a single-capture pattern still
   has an explicit unload.
4. **Compare.** Primary outputs are strobed in the capture frame; PPOs are
   compared at their unload bit positions, once the shift reaches the
   observation pin.

Multi-cycle procedures reuse the same machinery: for a `sequential` procedure,
cycle *c*'s captured PPIs become cycle *c+1*'s PPIs without a reload, which is
exactly the intermediate state ADR-013 section 2 is about. A `simultaneous` or
`grouped` procedure has one capture per cycle and needs a load before the
first.

## 4. The capture-frame observation set

Today `observables` is one `std::vector<NetId>` of primary outputs, computed
once and passed to collapse, PODEM, the SAT miter, the mask and the pattern
record. WP-104 replaces that list with two:

- **Capture-frame observations:** primary outputs, plus the D net of every
  mapped scan cell, minus what the mask removes. Detection, collapse and
  coverage all use this one list, so no engine can disagree with another about
  what is observable.
- **Unload observations:** the same PPOs ordered by chain position, used by
  compare and by the pattern record's expected values.

The set is a function of the procedure and the map, not of the pattern: two
runs with the same design, map and procedure observe the same points, so their
coverage numbers are comparable (architecture 17.1). Padding bits are not
observations; they compare as X and never count.

Three consequences worth stating before any code:

- **Collapse improves.** `collapse_stuck_at_faults` currently takes the
  primary-output list; with PPOs in it, faults detectable only at a D input
  stop being reported equivalent or unobservable. Architecture 9.9's
  denominators do not change, so a coverage number can move up without the
  formula moving.
- **The mask moves to the earliest legal point.** Architecture 9.7 masks X at
  the chain bit, the observation pin or the capture cycle, earliest first.
  With frames the earliest point is the PPI: a masked domain's captured state
  becomes X when it is captured, so cycle *c+1*'s PPIs for that domain are X
  and everything downstream in that frame is unknown. `capture_mask.h` today
  approximates this by forcing reachable same-frame observations to X, which
  is correct only while no frame boundary exists. Section 6 and section 9 mark
  this as the one behaviour change that needs its own test and an ADR-013
  section 2 wording check.
- **A PPO can be unknown for reasons other than the mask** — an unmapped cell,
  an unload position that is not reached, an X on the D cone. Each is recorded
  as X with its cause, never as a substituted value (architecture 12.4,
  ADR-010 rule 3).

## 5. Where the model plugs into `run_atpg`

The handler's order does not change; the model replaces the two places that
assume one combinational frame:

- after the capture procedure is applied and the mask resolved, the model
  builds the frame list for the procedure and the map, and derives the
  observation set from it;
- the fault list is collapsed against the capture-frame observations, and each
  fault is graded in the capture frame with that frame's PPIs seeded from the
  load frame, or from the previous cycle's capture;
- a detected fault records every frame it needs, not just the drive plane, so
  a pattern is the sequence that reproduces it.

The refusal block keeps its place and its exit code. WP-104 adds no refusal
condition; it changes what one existing condition measures.

## 6. Condition 2, re-derived: "fully scanned" as a set test

Today (`capture_refusal.cpp:201–226`) a domain is usable in a non-final cycle
when

```
masked, or count(scan_cells) == count(captured) for that clock
```

and the refusal's fact line reports `scan_cells of captured flops`. That is a
proxy: it answers "does the netlist contain scan cells?", not "can the captured
state be read out?", which is what the intermediate state actually poses. Cycle
*c+1* reads the state cycle *c* captured, so that state must be on a chain or
be X.

With the frame model the predicate becomes set membership over the same object
grading uses:

> A domain captured by a non-final cycle is **fully scanned** when every
> edge-triggered cell that samples that clock is a mapped scan cell whose D
> input is in the capture-frame observation set. It is **masked** when the
> cycle declares it masked. Otherwise it is **partially scanned** and the run
> refuses with `intermediate-state`.

Three properties make this the right definition rather than a restatement:

- **It cannot drift from observability.** The set that makes a cell's D
  observable in section 4 is the set that makes its domain fully scanned.
  One predicate, used twice, so a run can no longer claim a domain is scanned
  while grading as if its D inputs did not exist — today's inconsistency.
- **It separates "scan cell" from "loadable scan cell".** A netlist-level
  `ScanCell` that stitching leaves out of every chain is not fully scanned,
  because nothing can load it and nothing can unload it. The count test calls
  it scanned.
- **It keeps the message honest.** The numerator becomes the count of the
  domain's captured cells whose D is in the observation set, the denominator
  the captured count. Under the fallback map both equal today's numbers, so no
  existing refusal test changes its expected text; under a real chain map they
  can only be lower, never invented.

Boundary cases the definition must name:

| Case | Today | With the frame model |
|---|---|---|
| domain with 3 of 8 cells marked scan, all mapped | refuse (`3 of 8`) | refuse, same line |
| domain with 8 of 8 marked scan, 2 left out of every chain by WP-102 | run grades | refuse (`6 of 8`) — the point of the change |
| domain whose captured cells are all `Dlat` | no refusal (not edge-triggered) | no refusal: a latch is not captured by a pulse |
| lockup latch on the domain's clock | not counted in `captured` | still not counted; a latch is not a capture target |
| domain captured only by the final cycle | no refusal | no refusal: nothing reads that state |
| no chain map at all | `scan_cells` as the netlist reports | fallback map, identical numbers, so the change is inert before WP-102 |

The refusal's stream, header, code, ordering and exit code stay exactly as
ADR-013 section 4 and the shipped tests pin them. Only the predicate and the
source of the fact line change, and section 9 requires a test that fails under
the old count test and passes under the new one.

## 7. What this note deliberately does not decide

- **Chain assignment and balance** (WP-102): which cells go to which chain,
  how many chains, lockup insertion, scan-enable wiring. WP-104 consumes the
  map; it does not make one.
- **Compression** (WP-202, WP-203): the decompressor's GF(2) constraints and
  the compactor's aliasing change what a PPO means. WP-104 defines the
  uncompressed observation set those builds extend.
- **X-source inventory and masking policy** (WP-209): where X comes from and
  what it costs in coverage. WP-104 only says where a mask lands.
- **Transition and multi-frame ATPG** (WP-301): the launch/capture pair is a
  different frame sequence with the same vocabulary.
- **Stored database changes:** none. The map is an input, the frames are a run
  artifact, and the `.dfdb` is untouched.

## 8. Deliverable shape (still no code)

Four types and one loop, sized to the existing files:

- `scan::ChainMap` — chains, bit order, scan-in/out, enable, derived
  provenance, and the canonical payload for the input hash.
- `scan::Frame` — phase, cycle, group, pulses, PPI seeding (loaded, captured
  or X), observation list with expected values and masks.
- `atpg::FrameObservables` — capture-frame and unload lists derived from the
  map, the procedure and the mask.
- `capture_refusal` gains a map-aware overload of the condition-2 check; the
  counts-based call stays for the derived-map case so the number cannot change
  under it.
- `run_atpg_handler` builds frames after the mask and before collapse, and the
  pattern record grows from one frame to the sequence.

## 9. Test obligations

One test per claim, in the style of `run_atpg.cmake` and the refusal tests:

1. **Mapping:** a fault detectable only at a scan cell's D input is detected
   with the frame model and untestable without it; the report's observation
   list names that net.
2. **Load:** a PPI seeded by the load frame changes the graded result relative
   to the same design with the PPI left X — a test that fails if seeding is
   silently skipped.
3. **Capture:** a `grouped` procedure pulses only the groups it names, a
   `simultaneous` one pulses both; a run using the wrong edge disagrees with
   the recorded detection.
4. **Unload/compare:** expected values appear at chain bit positions, padding
   bits compare as X, and chain order comes from the map, not gate order.
5. **Mask:** a masked domain's captured state is X in the next frame's PPIs,
   and the same-frame D observation survives — the test that distinguishes the
   new point from today's approximation.
6. **Condition 2 boundary:** the "8 marked, 2 unstitched" case refuses under
   the frame model and runs under the old count test — the mutation test for
   the change itself.
7. **Determinism:** two runs, 1 and N threads, produce byte-identical frames,
   pattern hashes and coverage (ADR-011).
8. **Identity:** `netlist_hash` and `constraints_hash` are unchanged by adding
   a chain map; the map's payload hash changes only when the map does.

## 10. Open questions

Section 12 records how each of these was answered during implementation.

- **Where the mask lands** — PPI of the capturing cycle versus the observation.
  This note takes the PPI because architecture 9.7 says "earliest legal
  point", but ADR-013 section 2's wording should be checked before the
  behaviour changes, and the existing `capture_mask` test may need a companion
  rather than a rewrite.
- **Reload versus reuse between cycles:** a `sequential` procedure can reuse
  cycle *c*'s captured state or reload a fresh frame. Reuse is the constrained
  mode ADR-013 describes; reload costs a load frame per cycle and makes the
  intermediate-state rule moot. This note assumes reuse and makes reload a
  declared property of the procedure.
- **Unmapped `Dff` in an otherwise scanned domain:** refusing is correct for
  the intermediate state, but mixing scan and non-scan flops on one clock is
  common during bring-up. Whether that refuses or warns plus counts untestable
  is a policy question WP-209 will also touch.
- **Chain map provenance in the report:** whether a derived map must be
  flagged in `coverage.json` as well as the manifest, since a consumer
  comparing two runs must not compare a derived observation set with a
  stitched one.

## 11. What this unblocks

### 11.1 WP-105 — compaction v1 (9 ew, depends on WP-104)

Compaction is defined over what can be merged and re-graded, and today only a
combinational drive plane exists, so static merge has nothing to merge and
dynamic compaction has no second objective to add within one frame. With the
frame model:

- **Static merge** compares PPI seeds and primary-input values position by
  position; the mergeable region is the load frame, not the whole pattern.
- **Dynamic compaction** adds objectives inside one capture frame while the
  PPIs are still free — expressible only once PPIs are an explicit, seeded
  plane.
- **X-fill** assigns don't-cares in the load frame to maximise mergeability,
  and padding bits are already X, so they merge for free.
- **Re-grade after merge** becomes a capture-frame re-simulation with the
  merged PPIs, one call instead of a special case.
- **Pattern count semantics** settle: a pattern is a frame sequence, so
  patterns and frames are different numbers, and the G1.7 count comparison
  needs both.

### 11.2 WP-106 — pattern IR and STIL (11 ew, depends on WP-104)

ADR-010 rule 2 requires the IR to hold scan frames (chain, bit order,
load/unload) and timing sets; the slice in `pattern.h` omits both and says so.
The frame model supplies exactly the missing content:

- the IR gains the scan-frame section with chain, bit order and phase per
  frame, so a pattern stops being "a claim about the frame the run graded" and
  becomes a reproducible vector;
- ADR-010's structural equality and canonical hash extend over frames and
  chain maps, which is what makes the round-trip test and the G1.5/G1.6
  pattern-leg hash meaningful;
- the STIL writer's `ScanStructures` and load/unload/capture procedures have a
  source of truth instead of being inferred from a drive plane;
- replay (WP-107) can consume frames and stop returning `NeedsStateSeeding`
  for patterns whose PPIs the load frame now carries.

Downstream, the same model is the precondition for WP-107's replay match,
WP-202/WP-203's compression (which changes the observation set, not the frame
sequence), WP-209's mask accounting, and WP-301's two-frame transition model.

## 12. As built

Slices 1–4 landed on `main` (`2c2a2a5`, 2026-11-29); the order, per-slice tests
and handler changes are in `docs/specs/WP-104-implementation-slices.md`. This
section is the record of what exists, so a later reader can tell this design
from the delivery.

**Types.** `src/core/dft/scan_map.{h,cpp}` hold `scan::ChainMap`
(`ScanChain`, `scan_enable`, `derived`), `derive_chain_map` — section 3.1's
fallback map, one chain over every `ScanCell` in gate order — `scan::ScanView`
(`ScanCellView` with Q, D and clock net, chain and bit) and `build_scan_view`,
which refuses a map the netlist cannot satisfy rather than trimming it.
`src/core/dft/scan_frame.{h,cpp}` hold `FramePhase`, `ScanFrame`,
`FramePpi`/`PpiSeed`, `FrameObservation`, `FrameClock`, `build_frames` (section
3.3's four phases) and `frame_observables` (section 4's capture and unload
lists). `chain_map_hash` is the map's run-input identity, the canonical payload
excluding `derived`, which the manifest records beside the hash.

**Handler.** `run_atpg` reads `--scan-map` or derives the fallback map, builds
the view and resolves the procedure's clock names to nets before the refusal
block, then builds the frames after the mask and before collapse. The run's
observation set is `frame_observables(...).capture`, and each capture frame's
PPIs are seeded from the load frame or the previous cycle's capture. The order
section 5 asks for is the order the handler has, and the refusal block keeps
its place, code, stream and header.

**Section 9's obligations, and where each is met.**

- Mapping — `cli.capture-frame-observation`: a fault whose only path is a mapped
  scan cell's D input is detected, and the manifest names the derived map.
- Load — `cli.capture-frame-seed`: the same logic sampled by a scan cell is
  detected and by a plain flop is untestable.
- Capture — the `scan_frame` unit cases: a `grouped` procedure orders its groups
  by edge, a `simultaneous` one pulses its groups.
- Unload and compare — the `scan_frame` unit cases: unload follows chain and bit
  order, a short chain pads with X, and padding is never an observation.
- Mask — `cli.capture-frame-mask` and the `scan_frame` masked-domain cases: the
  masked state is X from the masking cycle and the capturing frame's D
  observation survives with that cycle recorded.
- Condition 2 boundary — `cli.capture-refusal-unstitched` refuses with 6 of 8 on
  a map holding six of eight scan-labelled cells, while
  `cli.capture-refusal-intermediate` passes unchanged under the derived map.
- Determinism — `cli.threads`, plus the repeated-run comparison each new process
  test performs.
- Identity — `cli.capture-refusal-unstitched` pins that a run with a map leaves
  the database untouched, so adding a map moves only the map payload.

**Decisions this note left open, as taken.**

- *Where the mask lands.* The mask is carried, not subtracted: a masked PPO stays
  in the capture list with its `mask_cycle`, a graded run excludes masked entries
  from the list it collapses and grades and does not seed their PPIs, and no
  consumer has to guess whether a net was excluded or never observed. The
  re-grade with the mask lifted is ADR-013 section 2's reading; ADR-013's wording
  check stays with WP-209, which owns mask accounting.
- *Reload versus reuse.* Reuse. A `sequential` procedure has one load frame and
  cycle *c+1* is seeded `Captured`; no second load is inserted.
- *An unmapped `Dff` in a scanned domain.* Unchanged policy: the domain is
  partially scanned and the run refuses. Section 6's set test counts the cell as
  not mapped, so the fact line drops on exactly the cells stitching left out.
- *Map provenance in the report.* The manifest carries `derived`, `coverage.json`
  does not. A consumer comparing two runs reads the manifest.

**Where the delivery differs from this note's sketch.**

- `derive_chain_map` takes the flat netlist only. The fallback map names no
  chain, pin or scan-enable, so a name table would be an unused parameter;
  labels and pin names arrive with WP-102's stitched map.
- `build_frames` takes the PPI/PPO view rather than the chain map, because a
  frame needs each cell's Q, D and clock nets, and reads the mask from the
  procedure's declared intermediate state rather than a separate argument, so
  two copies cannot disagree.
- Clock names reach a frame resolved, as `FrameClock`, because a timing set is
  name-based while a cell knows only its clock net.
- `--scan-map` names a cell by the net it drives — its Q net — because the
  flattened netlist keeps no per-gate name.
- The map-aware condition 2 overload takes those clocks already resolved to
  nets, and a clock that resolves to nothing counts as nothing mapped rather
  than everything.

## References

- `dft-atpg-implementation-plan.md`, WP-104, WP-105, WP-106, G1.5, G1.7,
  sections 5 and 9.2
- `dft-atpg-platform-architecture-grx930-g100.md`, sections 9.5, 9.7, 9.8,
  9.9, 12.1–12.5, 17.1
- `docs/adr/ADR-010-pattern-ir.md` (IR boundary, structural equality)
- `docs/adr/ADR-011-deterministic-threading.md` (ordering and hashes)
- `docs/adr/ADR-013-multi-clock-capture.md` (procedure, intermediate state,
  refusals)
- `docs/specs/TBD-03-scan-spec-draft.md` (the scan style and chain inputs this
  model consumes)
- `docs/specs/WP-104-implementation-slices.md` (the ordered slices that build
  this model, with their tests and handler changes)
