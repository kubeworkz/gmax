# WP-105 — Compaction v1: pattern record, greedy merge, and dynamic absorb

- Status: **Record — built on `feat/dft-atpg-combined` in slices 1–3
  (`7590e7c`, `d0f9584`, `b49f406`).** Section 9 states what exists; this note
  remains the design record for what each piece means.
- Owner: ATPG.
- Package: WP-105 *Compaction v1* (plan section 5, 9 ew, depends on WP-104).
- Design: this note, promoted from the review sketch; the authority above it is
  architecture section 9.8, the WP-104 design note's section 11.1, and the
  plan's WP-105 row at revision v0.14.
- Written against the code at `2c2a2a5`, the commit that merged WP-104 slice 4,
  and re-checked after implementation at `b49f406`.

> This note began as the three-slice sketch and is now the design record. The
> review behind the sketch cut the provisional state list, the X-fill slice and
> the counts slice; section 5 says what each cut was and where the work goes
> instead, and section 5.1 records the plan revision that moved the row. Section
> 9 is the as-built record of the delivery.

## 1. Ordering and ground rules

The order follows what compaction needs before it can be measured: nothing can
be merged until the run records a pattern for every detected fault and says
which faults a pattern covers, and no merge can be trusted until a pattern can
be re-graded, so the record comes first, the merge second, and the re-search
that packs what merge cannot third.

Every slice follows the same rules:

- one slice, one PR, tests in the same commit; no slice leaves `main` with a
  failing `ctest`, `check-format.sh` or `check-doc-drift.py`;
- `-Werror` stays on, no new dependency, no `.dfdb` format change;
- **coverage does not move.** Compaction rewrites the pattern set, never a
  fault's status. Every slice asserts that the detection set is exactly the set
  the pre-compaction run graded, and `cli.iscas85` keeps pinning 479/5 and
  574/574. A coverage move in this package is a bug, not a re-baseline;
- **pattern identities do move**, and that is the point. A slice that moves one
  carries the `docs/gates/G0-gate-pack.md` re-pin and says which artifact moved
  and why;
- determinism is tested per slice, not at the end: two runs, one and N threads,
  byte-identical `patterns.json` and manifests (ADR-011). Compaction is a
  post-pass after the worker pool joins, so it cannot see completion order;
- each slice names the existing tests it must leave untouched, and records any
  deviation from this sketch in its commit body.

Four decisions this sketch takes, so the slices do not re-open them:

1. **The IR gains `covers`, and nothing else.** A merged pattern has to say
   which faults it proves, or the ledger cannot check that every detected fault
   is covered once. `covers` is additive, it is the pattern-level annotation
   WP-106's deliverable list already names, and WP-106 keeps it.
2. **No provisional state list.** The seeds a merge compares are read from the
   graded `scan::ScanFrame`, which WP-104 already builds, and they stay in
   memory. `pattern.h`'s own comment says a pattern is "a claim about the frame
   the run graded, not yet a vector a state-seeded replay can reproduce", and
   WP-104's design note says WP-106's first PR should consume `ScanFrame`
   "rather than invent a second representation". Persisting a load-frame field
   now would be that second representation, would move the pattern hash twice
   (once here, once when WP-106 replaces it), and would buy a replayability that
   G1.7 does not measure.
3. **Compaction is a post-pass.** It runs once the grading workers have joined,
   over the completed pattern set, in collapsed-fault order, with the frame's
   seeds beside each pattern. Dynamic compaction is therefore an absorb pass
   that re-searches under a pattern's fixed values, not an objective added
   inside a worker; that keeps ADR-011's determinism argument intact instead of
   re-deriving it for a parallel merge.
4. **Greedy, capped, and no switch.** Architecture 9.8 says pattern count
   matters more than a perfect cover and asks for a merge runtime cap. v1 is
   first-pair greedy in fault-id order with a wall-clock cap; set-cover ILP
   stays with WP-207. Compaction is always on: the pre-compaction set is a
   commit, not an option.

### 1.1 Why frame-backed patterns do not land first

The alternative is to let WP-106's frame section precede this package, so
compaction operates on a reproducible pattern record from the start. It is
rejected for three reasons, and the rejection is recorded because it is the one
ordering choice a reader will want to re-argue:

- **Cost before value.** WP-106's frame section is roughly half of an 11 ew FE
  package: frames with chain and bit order, the canonical hash over them,
  structural equality, and the round trip. None of that changes a pattern count.
  WP-105's P1 value is the count, and its re-grade runs in-process.
- **It needs a plan revision, not an implementation choice.** The plan gives
  WP-105 and WP-106 sibling dependencies on WP-104; making WP-105 depend on
  WP-106's first slice moves a signed plan's package order and its hash. That is
  a change-control act, and this sketch has no reason to ask for it.
- **The seam is small and worth keeping visible.** When WP-106 lands, the merge
  pass stops reading seeds from the run and reads them from the IR — one input
  swap in one function, not a rewrite. The sketch names that seam in slice 2 so
  it does not get lost, and WP-106's first PR inherits a consumer that already
  wants frames.

## 2. Slice 1 — A pattern for every run, and what it covers (1.5 ew) — **DONE**

- Status: **done** in commit `7590e7c` on `feat/dft-atpg-combined`; that commit
  landed the report-shape change and the gate pack re-pin described below.

**What lands.** Two additions to the record, no compaction yet.

- `run_atpg` records patterns for every detected fault, not only when the mask
  removed an observation: the pattern context is built whether or not
  `mask_applied` is set, `masked_domains` is empty for an unmasked run, every
  observation carries `masked: null`, and `${RUN_OUT}` prints `patterns: N` and
  `frames: N` always. `frames` is `patterns` times the run's frame count, a
  property of the procedure rather than of a pattern, so it is computed and not
  stored per pattern.
- `pattern::Pattern` gains `covers`: the collapsed-fault ids the pattern proves,
  ascending. Today that is one id; after slices 2 and 3 it is several. `fault`
  and `fault_name` stay as the representative (the lowest covered id), so
  replay and the existing fixtures keep reading the field they know.
- `patterns.json` becomes `gmax-patterns-2`, `manifest.json`
  `gmax-run-manifest-5`, and the manifest's `patterns` object gains `frames`
  beside `count` and `hash`.

**Why first.** Today a run with no mask writes no `patterns.json` at all, so the
only runs compaction could act on are the masked fixtures rather than the flow,
and a merged pattern has no way to say what it proves. This slice also fixes the
identity slices 2 and 3 compare against, and it is where the one report-shape
change and its gate re-pin live, so the algorithm slices do not carry them.

**Tests**

- `tests/unit/pattern_test.cpp`: `covers` round-trips in ascending order and a
  single-fault pattern keeps its id in both `id` and `covers`; an unmasked
  pattern writes `masked: null` and no `masked_domains`.
- `tests/process/pattern_unmasked.cmake` (new): a plain unmasked combinational
  run writes `patterns.json` and prints `patterns:` and `frames:`, with `frames`
  equal to the procedure's frame count times the pattern count.
- `tests/process/threads.cmake`: with patterns written for every run, the
  1-vs-4 comparison covers `patterns.json` as well as `coverage.json`, which is
  the pattern-hash leg G0.3 deferred under W1. The gate pack note records that
  the leg is now exercised without claiming the waiver is withdrawn (G1.6 is
  where it is required).
- `cli.capture-mask` and `cli.pattern-replay` keep `patterns: 1` and
  `patterns: 0`; `cli.iscas85` keeps 479/5 and 574/574 and gains the new
  manifest schema.

**Handler change.** Build the context and the pattern set unconditionally, and
write them; the mask keeps its `masked_cycles`. Nothing grades differently.

**Existing tests that move.** The schema bump touches every report-reading
test; `cli.iscas85` also gains a `patterns.json` per design, so the gate pack's
artifact set grows by one report per design and every pinned manifest hash
moves.

**Risk.** `patterns.json` on ISCAS'85 is large (one entry per detected fault):
479 entries on c432, and it is now written by default into a report directory.
Record the byte count in the commit body; if it is a problem, the answer is
WP-106's IR, not suppressing the record here.

## 3. Slice 2 — Greedy merge with re-grade (2.5 ew) — **DONE**

- Status: **done** in commit `d0f9584` on `feat/dft-atpg-combined`; that commit
  landed the merge pass, its unit and process tests, and the gate pack re-pin
  described below.

**What lands.** `src/core/pattern/compact.h/.cpp`, plus the call in `run_atpg`:

- `MergeCandidate` — a pattern plus the graded capture frame's PPIs and the
  values the search assigned them. It is built in the handler from the frame
  slice 2 already computes and is not written anywhere: this is the seam that
  moves into the IR when WP-106 lands frames.
- `compatible(a, b)` — same cycle and group, and equal values wherever both
  candidates specify a position; X is compatible with anything.
- `merge(a, b)` — representative is the lower fault id, `covers` is the union of
  both, and the merged pattern's observations are **recomputed**, never
  union-ed: a merged drive changes every internal value, so expected values come
  from a fresh simulation of the merged frame.
- `evaluate_pattern(netlist, strings, frame, candidate, faults)` — scalar
  simulation of one frame from the drive and the candidate's PPI values, through
  the run's graded observation list and mask, returning the subset of `faults`
  the frame detects. It is the re-grade primitive, and it is why a merge can be
  trusted rather than assumed.
- the greedy pass in fault-id order: try the lowest compatible partner, re-grade
  the merge, refuse it if any covered fault stops being detected, stop at the
  wall-clock cap; print `merged: X refused: Y` as diagnostics (stdout only, no
  manifest field, so the schema stays where slice 1 put it).

**Why second.** It is the layer that reduces the count, and the evaluator it
adds is what slice 3 reuses. Landing it first also keeps slice 3's failure mode
isolated to the re-search instead of showing up as a merge bug.

**X stays X; there is no fill step.** Under an X-neutral compatibility
predicate, filling a don't-care cannot unlock a merge: two patterns are
incompatible only when they specify *different* values, and fill never changes a
specified value. Filling can only remove freedom, so it can only make a merged
pattern's detection worse. Architecture 9.8's fill is for toggles and for a
compressor's linear constraints, which are WP-207 and WP-202/WP-203. This is a
deviation from the design note's section 11.1 wording ("X-fill assigns
don't-cares in the load frame to maximise mergeability"); it is recorded here,
and section 5.1 fixes when the plan's row follows.

**Tests**

- `tests/unit/compact_test.cpp`: the compatibility matrix (equal, conflicting,
  X with 0, X with 1, different cycle, different group); a merge whose re-grade
  loses a covered fault is refused and both originals survive; a merged pattern
  detects every fault in `covers` and no fault outside it; the same input yields
  the same merge decisions twice.
- `tests/process/compact_static.cmake` (new): a fixture with two pairs of
  patterns that differ only at positions one side leaves X. The run's
  `detected/untestable/aborted` and per-fault statuses equal the fixture's known
  values, `coverage.json` is unchanged, and `patterns:` falls from four to two.
- `cli.capture-mask` and `cli.pattern-replay` keep `patterns: 1` and
  `patterns: 0`: single-detection fixtures cannot merge, which is the negative
  control that stops the pass from inventing merges.

**Handler change.** `run_atpg` builds the candidates from the frame it already
has, calls the merge pass after the workers join, and writes the merged set.
Coverage, masks, exit codes and the refusal block are untouched.

**Risk.** A merge is only as sound as `evaluate_pattern`, which must apply the
same mask and observation list as grading. The slice re-grades through the
frame's own lists rather than re-deriving them, and the unit test's "every
covered fault and none outside" pins it so a too-permissive evaluator cannot
hide.

## 4. Slice 3 — Dynamic compaction (2 ew) — **DONE**

- Status: **done** in the working tree on `feat/dft-atpg-combined`; not yet
  committed. The change landed the absorb pass, its unit and process tests, and
  the gate pack re-pin described below.

**What lands.** `absorb(candidate, faults)` in `compact.cpp`, run after the
merge pass:

- for each pattern in fault-id order, for each detected fault not yet covered by
  any pattern, in fault-id order and up to a per-pattern objective cap and a
  wall-clock cap, call `run_podem` with the candidate's specified values passed
  as hard constraints — `run_podem` already takes `constraints`, the path
  ADR-012's case analysis uses, so no engine entry point is added;
- if detected, fold the result's newly specified values into the candidate when
  they agree with what is already fixed, re-grade, and add the fault to
  `covers`; a conflicting value means the objective is not absorbable and the
  fault keeps its own pattern;
- only already-detected faults are packed, so the pass can never change a
  status. Print `absorbed: Z` beside the merge diagnostics.

**Why third.** It is the only layer that re-enters the search and the only one
that changes what a pattern is — one frame proving several faults. Landing it
after the merge is verified means a failure here is isolated to the absorb step,
and the count contribution of each layer is measurable on its own.

**Tests**

- `tests/unit/compact_test.cpp`: an objective is absorbed under the candidate's
  fixed values and both faults remain detected; a fault whose search needs a
  position the candidate has fixed is not absorbed; both caps stop the pass; a
  second run makes the same absorb decisions.
- `tests/process/compact_dynamic.cmake` (new): a fixture with two faults that
  share one capture frame but whose individual patterns fix conflicting values,
  so merge leaves two patterns and absorb reaches one. Detections unchanged;
  `cli.threads` still byte-identical 1 vs 4 threads.
- Runtime and pattern count are measured on c432 before and after each pass and
  recorded in the commit body. There is no runtime gate in this package; WP-212
  owns the 10% gate.

**Risk.** Runtime grows with patterns times the objective cap, and a
constrained `run_podem` call is the most expensive thing this package adds. If
the measured c432 gain is zero, that is recorded as the layer's result rather
than the slice being declared done by construction.

## 5. What the review cut, and where it went

- **The provisional `state` list — cut.** It is a second representation of
  the load frame, the one thing WP-104's note says WP-106 must not inherit. It
  moves the pattern hash twice (once here, once when frames replace it) and
  buys no G1.7 evidence, because the count does not depend on it. The seeds
  stay in the `ScanFrame` the run already builds, which is the "explicit,
  seeded plane" the design note's section 11.1 says dynamic compaction needs;
  WP-106's frame section is where they become part of the IR.
- **The X-fill slice — cut.** Under an X-neutral compatibility predicate, fill
  cannot unlock a merge: patterns conflict only where both specify different
  values. Its real work is toggle minimisation and satisfying a decompressor's
  linear constraints, which are WP-207 and WP-202/WP-203. v1 keeps X as X,
  which is also what keeps the record a partial assignment. Section 5.1 decides
  what happens to the plan row that still names fill.
- **The counts and statistics slice — cut.** It held two derived numbers and a
  doc pass, not a behaviour, and it existed mainly to name `frames`. `frames`
  now rides in slice 1's report change; merge and absorb statistics print to
  stdout; the measurement and as-built write-up are the close-out.
- **The 2 ew "patterns for every run" slice — re-costed to 1.5 ew and merged
  with `covers`.** Most of the old estimate was the state list; what remains is
  a report-shape change that has to travel with the schema bump and the gate
  re-pin anyway.

The package is about 6 ew of code against the plan's 9, plus a close-out. The
remainder is not padding to be spent: it is the fill that moved to P2 and the
reporting that turned out to be two fields.

### 5.1 The plan's WP-105 row

The plan's WP-105 row named "X-fill for mergeability" when this sketch was
written. The decision was made here so the deviation does not dangle: **the row
stood until the package closed, and the close-out carried one plan revision
that moved the clause to where fill actually belongs.**

- **No revision now.** The plan is a signed baseline, and its revision record
  logs what moved, not what a sketch expects to move — every row in section
  15.1 was written against work that had landed. A row written before a line of
  code would also move the plan hash the G0 pack pins and force a pack note for
  a package that has not started.
- **The revision at close-out is committed, not conditional.** The row is wrong
  as written: under this design fill cannot raise the pattern count, so the
  deliverable as worded cannot be met by the behaviour it names, and leaving it
  is exactly the dangling deviation this section exists to prevent. At close-out,
  plan revision v0.14 recorded WP-105's deliverables as "dynamic compaction
  objectives, greedy static merge, re-grade after every merge or absorb", named
  WP-207 and WP-202/WP-203 as where fill for count and compressibility lives,
  and says that no scope, package, gate, effort or capacity figure changed — the
  clause moved, the programme's scope did not. The sketch named v0.12, but v0.12
  and v0.13 were taken by the readiness pointer and the TBD-08 restatement
  before the package closed, so the revision landed as the next one.
- **The 9 ew stands.** It is the package's estimate and estimates are not edited
  to match an outcome; delivering under it is recorded as evidence in the
  close-out and in the phase's capacity line, not as a rewrite of the plan's
  figure.
- **Safety valve.** If a slice's fixture contradicts the predicate argument — a
  case where filling an X really does unlock a merge — the slice reports it
  before close-out and the revision is reconsidered then. What is ruled out is
  leaving the claim untested: the argument above is what would have been wrong,
  and the close-out would say so.

## 6. Sequence at a glance

| Slice | Files | Behaviour visible | New tests | ew |
|---|---|---|---|---|
| 1 | `pattern.h`, `report.{h,cpp}`, `commands.cpp` | patterns for every run, `covers`, `frames` | `pattern_unmasked`, `pattern_test` cases, threads pattern leg | 1.5 |
| 2 | `pattern/compact.{h,cpp}`, `commands.cpp` | pattern count falls by merging | `compact_static`, `compact_test` | 2.5 |
| 3 | `pattern/compact.cpp` | one frame proves faults merge could not pack | `compact_dynamic` | 2 |

## 7. What is deliberately outside these slices

- **Pattern IR frames and STIL.** `pattern.h` gains `covers`, not a frame
  sequence. ADR-010 rule 2's frames, the canonical hash over them, state
  seeding and the STIL writer are WP-106, and its first PR should consume
  `ScanFrame` rather than keep a second representation. The seam slice 2 leaves
  — candidates reading seeds from the run — is what that PR replaces.
- **Replay consuming the seeds.** The record still carries no seed, so replay
  keeps reporting `needs state seeding`; WP-107's rewrite is where that ends.
- **Set-cover ILP, toggle and compressibility fill.** WP-207 owns the better
  cover and the fill for count; WP-202/WP-203 own the decompressor constraints.
- **Mask and X-source accounting.** WP-209 bounds X at the source; this package
  only preserves the mask it is given.
- **Transition compaction.** Pair-compatible merge, fill under pair constraints
  and re-grade for two timeframes are WP-305.
- **Multi-cycle merge policy.** Patterns merge only when their cycle and group
  match. Merging across a `sequential` procedure's cycles needs ADR-013's
  intermediate-state rule to settle first (WP-201).
- **A compaction switch, a compaction report file and any `.dfdb` change.**

## 8. Definition of done for WP-105

A pattern exists for every detected fault of every run, says which faults it
covers, and `frames` is reported beside it; on c432 the pattern count falls
below one-per-detected-fault after the merge pass, and the absorb pass's
contribution is measured and recorded either way; every merged or absorbed
pattern has been re-graded with its whole covered set still detected; the
detection set and `coverage.json` are identical to the tree before slice 2, for
every fixture and for the ISCAS'85 designs; 1-vs-N threads is byte-identical
including `patterns.json`; `check-format.sh`, `check-doc-drift.py` and the full
`ctest` matrix are green at every slice; each slice that moved an artifact
carries its gate pack re-pin; plan revision v0.14 is written as section 5.1
commits it to be, with the WP-105 deliverable line corrected and a pack note
recording the new plan pin while the signed baseline pins stay as they are; and
this sketch is promoted to a design note with an as-built section or superseded
by one — the same pass WP-104's notes got.

## 9. As built

Slices 1–3 landed on `feat/dft-atpg-combined`: slice 1 in `7590e7c`, slice 2 in
`d0f9584`, slice 3 in `b49f406`, with the slice 2 done note in `93b9238`. The
rest of this section is the record of what exists, so a later reader can tell
this design from the delivery.

**Types.** `src/core/pattern/pattern.h` gains `covers` (ascending collapsed-fault
ids, representative = lowest covered id) and the schemas are `gmax-patterns-2`
and `gmax-run-manifest-5` with the manifest `patterns.frames` field.
`src/core/pattern/compact.{h,cpp}` hold `MergeCandidate`, `GradedFault`,
`GradedFrame`, `compatible` (same cycle and group, no known 0/1 conflict),
`merge` (lower fault id as representative, sorted-union `covers`, merged drive
and PPI, observations recomputed from a fresh good-machine simulation),
`evaluate_pattern` (scalar simulation through the graded observation list),
`compact_patterns` (greedy merge with re-grade, `merged`/`refused` counters,
5000 ms wall-clock cap) and the slice 3 `absorb` / `absorb_patterns` (constrained
`run_podem` search, folded values, whole-cover re-grade, `absorbed` counter,
32-objective per-pattern cap and 5000 ms wall-clock cap, redundant-pattern drop).
No engine entry point, schema field or `.dfdb` format was added.

**Handler.** `run_atpg` records a pattern for every detected fault whether or
not a mask is applied, prints `patterns:` and `frames:` on every run, runs merge
then absorb once after the workers join, and prints `merged: X refused: Y` and
`absorbed: Z`. STIL export stays gated on `mask_applied`. Merge and absorb are
single-threaded post-passes over fault-id order, so the result cannot see worker
completion order (ADR-011).

**Tests.** `tests/unit/compact_test.cpp` pins the compatibility matrix, the
re-grade refusal with both originals surviving, a merged pattern detecting
exactly its covered set, absorb under fixed values, a refused objective, both
caps, pruning and repeat determinism. `cli.compact-static` pins four patterns
to two after merge; `cli.compact-dynamic` pins two conflicting patterns to one
after absorb. `cli.pattern-unmasked`, `cli.capture-mask`, `cli.pattern-replay`,
`cli.iscas85`, `cli.threads` and the rest of the matrix stay green.

**Measured result.** Coverage did not move: c432 stays 479/5 and c499 574/574,
with both coverage files byte-identical. On c432 the pattern count falls from 479
to 128 after merge and to 85 after absorb (127 faults absorbed); on c499 from
574 to 145 and to 120. The local c432 run took 22.3 s before absorb and 25.4 s
after, and two runs wrote identical `patterns.json`; 1-vs-4 threads stayed
byte-identical. Full `ctest` passed 74/74, `check-format.sh` was clean, and the
G0 gate pack carries the slice 2 and slice 3 re-pins.

**Decisions taken during delivery, including deviations from this sketch.**

- **X stays X; no fill.** Under the X-neutral compatibility predicate fill cannot
  unlock a merge, so the X-fill slice stayed cut; plan revision v0.14 moved the
  clause to WP-207 and WP-202/WP-203.
- **Merge refusal.** A sound X-neutral merge is monotone, so refusal does not
  occur on real patterns; the refusal path is pinned by a hand-built stale-cover
  candidate in `compact_test`. This deviation is recorded in the `d0f9584`
  commit body.
- **Absorb objective and pruning.** Slice 1 gives every detected fault a pattern,
  so absorb treats a fault as an objective when no earlier surviving pattern
  covers it and the current pattern does not cover it, then drops patterns whose
  covers are fully covered by earlier surviving patterns. This is recorded in
  the `b49f406` commit body.
- **STIL and replay.** Pattern IR frames and replay seeding remain WP-106 and
  WP-107; replay still reports `needs state seeding` for patterns that carry no
  seed.
- **Gate pack.** No coverage identity moved; the pattern and manifest hashes
  moved with the schema, merge and absorb changes, and the signed baseline pins
  and decision table stay as they were.

## References

- `dft-atpg-platform-architecture-grx930-g100.md`, sections 9.7, 9.8, 9.9, 12.4
- `dft-atpg-implementation-plan.md`, WP-105, WP-106, WP-107, WP-207, G1.6, G1.7,
  sections 5, 10
- `docs/specs/WP-104-scan-frame-model.md`, sections 3.2, 4, 7, 10, 11.1, 11.2
- `docs/specs/WP-104-implementation-slices.md`, sections 1 and 7
- `docs/adr/ADR-010-pattern-ir.md`, `ADR-011-deterministic-threading.md`,
  `ADR-012-sdc-constraint-integration.md`, `ADR-013-multi-clock-capture.md`
- `src/core/pattern/pattern.h`, `src/core/pattern/replay.h`,
  `src/core/dft/scan_frame.h`, `src/core/atpg/podem.h`, `src/shell/commands.cpp`
