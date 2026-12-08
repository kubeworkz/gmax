# Scan-aware equivalence — change proposal for the insertion proof

- Status: **proposal, no code, no gate effect.** It asks for a decision about
  which tool produces an evidence cell that already exists; nothing in it
  authorizes work.
- Owner: DFT lead.
- Written against `main` at `ea8ae92`; every code statement below was read at
  that commit.
- Companion: `docs/specs/scan-cell-intake-change-proposal.md`, which covers a
  different gap in the same insertion path, and
  `docs/specs/grx930-dft-atpg-readiness.md` sections 3 and 4.

## 1. The decision requested

Two decisions, taken separately:

| # | Question | Recommendation | Approver | Recorded in |
|---|---|---|---|---|
| 1 | Is a two-line addition to the pinned Yosys recipe sufficient evidence for G1.3 for the rest of the program? | Yes for the P1 block; no from P2, where stitching and compression stop the name-matched path from applying | DFT lead as G1.3's evidence authority | G1.3's evidence cell, plan section 10 |
| 2 | May a scan-aware compare-point engine be built as its own package? | Yes: WP-216 in P2 at 30 ew, P2 going 166/187 to 196/187 (105%) | ARCH, plan revision | Plan section 3 table, section 15.1 row |

A refusal of item 2 leaves G1.3 on the recipe path and leaves the failures that
WP-102 and WP-202 introduce to simulation. Sections 2 and 3 are what that costs.
A refusal of item 1 is a narrower thing than it sounds: it says the cheap path
must be built now rather than deferred to the first stitched netlist.

## 2. The gap, as measured

Four facts, each readable at `ea8ae92`:

- **There is no equivalence code and no equivalence command.** The shell
  registers five commands: `read_verilog` (`commands.cpp:1462`), `read_sdc`
  (`:1474`), `write_faults` (`:1489`), `run_atpg` (`:1500`) and `sat_smoke`
  (`:1519`). None takes two netlists.
- **The recipe is a script builder, so the cheap path is one line away.**
  `yosys_recipe_script` (`yosys_recipe.cpp:463`) emits `read_verilog`,
  `hierarchy -check -top`, `flatten`, optional `proc`/`opt_dff`, `opt_clean`,
  optional `techmap`, `write_json`. `equiv_make` + `equiv_simple` is a line in
  that string. This proposal is not arguing that a tool is missing; it is
  arguing what that line can prove.
- **The gate already promises the check and names the tool.** G1.3 reads
  "`SE=0` netlist equivalent to original" with the evidence cell "ABC `cec` /
  Yosys report" (`dft-atpg-implementation-plan.md:529`), and architecture 14.4
  repeats the pair and adds "run on every insertion". Neither is wired, so the
  evidence does not exist yet under either name.
- **Architecture 8.4 already asks for two different checks.** Its insertion
  outputs list an equivalence report for functional mode and a structural check
  for test mode. The structural half has an owner: the scan map, WP-103's rule
  set and WP-104's frame model. The logical half has a name, a citation and no
  owner.

The decision is therefore not whether to check equivalence. It is which
mechanism produces the check, and whether the answer survives the first netlist
that scan insertion makes structurally dissimilar to its golden input.

## 3. Why the two open tools cover only the combinational case

Both tools reduce equivalence to a miter over two networks whose registers
already correspond. That is a good design, and it is exactly the assumption scan
insertion breaks.

**What `equiv_make` requires.** It pairs `gold` and `gate` wires by name and
creates an `$equiv` cell for each pair; `equiv_simple` discharges each pair by
local SAT, and `equiv_induct` generalises the result over the state. The
induction step is sound only because the pairing already fixed which register is
which. When a wire has no counterpart, `equiv_make` cannot invent one, and the
run fails before any solver sees the design.

**What `cec` requires.** It builds a combinational miter over two networks and
matches their latches by name (or needs them absent). It answers "same
boundary, same cone"; it does not answer "same behaviour, different boundary".

So both of these are the definition of the combinational case: same register
set, matched by name, same black-box set. Four things scan insertion does move
the register set:

1. **Cell substitution.** WP-101 replaces a flop with its scan-equivalent
   library cell. The netlist differs in cell type, not only in wiring, so the
   two sides no longer share a technology until both are mapped to a common
   primitive set.
2. **Added state.** WP-102 inserts lockup latches at clock-domain crossings, and
   DFT003's auto-fix is the rule that does it. A lockup latch has no golden
   counterpart. This is the case that fails `equiv_induct` for a reason that is
   not a bug: the design is correct and the correspondence is not one-to-one.
3. **Chain rewiring.** Stitching daisy-chains Q to SI across cells. With `SE=0`
   those nets are dead, but `opt_clean` in the pinned recipe (`:480`) may or may
   not remove them, so whether the miter sees extra logic depends on an
   optimisation, not on a decision anyone recorded.
4. **Compression.** WP-202 adds a decompressor and compactor. That is a whole
   cone with no golden counterpart, and no name-matching scheme attributes it to
   anything.

Two losses survive even when the proof succeeds. There is **no counterexample**:
`equiv_status` lists unproven `$equiv` cells by name, and on a stitched netlist
that name is a chain position, not the register the DFT engineer knows. And
there is **no hierarchy**: `flatten` is in the pinned recipe, so a failing point
is a long flattened name and the attribution work starts after the tool has
already said "not equivalent".

**Where the cheap path is the right answer.** Mux-D insertion on unchanged
instance names with `SE` tied to 0 is precisely the foldable case, and for a
50 k-gate bring-up block the recipe path is probably sufficient for G1.3. This
proposal does not dispute that; it says the path stops at the first design that
has a lockup latch or a compressor in it.

## 4. The options that are not taken

**Emulating Formality wholesale.** Refused. Sequential equivalence with
datapath abstraction, retiming support, clock-gating inference and ECO guidance
is a multi-year, multi-team effort, and it is the part vendors do better than a
first version would. This proposal asks for the parts a Formality run does not
give us either: the scan-aware normalisation and the correspondence to the
database's own names.

**Buying a seat.** This is the serious alternative and it should be priced
before item 2 is approved. If a Formality or Conformal seat is already licensed
for the DFT team, this whole proposal collapses to roughly 2 ew of integration —
the same shape as Phase 5's buy branch, where licensing SMS and BSD Compiler
turns 132 ew of phase into 14 ew of integration (plan 8.4). Building the engine
is only the right answer if no seat is available at the gate, which is what
section 8 condition 4 makes explicit.

**Simulation instead of proof.** Refused. Random or directed vectors show
detection, never equivalence: they say nothing about the states nobody
simulated. Architecture 14.4 asks for a proof, and G1.3's wording is a universal
claim.

## 5. The proposed change — compare points, not a clone

One command over two design databases:

```
prove_equivalent --golden golden.dfdb --revised inserted.dfdb
                 [--mapping scan-map.yaml] --report eq.json
```

1. **Input is two `.dfdb` designs and an optional mapping file.** Not two
   Verilog files: the database already holds hierarchical names, original
   Liberty cell ids and the scan map, which is the correspondence information a
   Verilog-level flow would have to reconstruct. `read_verilog` already writes
   the file this command reads.
2. **One normalisation pass, recorded.** Tie `SE=0`, cut the scan-in and
   scan-out paths, make lockup latches transparent, mark the compression
   network as don't-care, and write every cut into a manifest with its hash and
   a one-line reason. This is the scan-aware part. A vendor tool leaves it to
   the user through `set_constant` and `set_dont_verify` on every run; here it
   is one pass with one hash, and a run whose cuts changed is visible as a
   changed hash rather than a changed script.
3. **Correspondence in three tiers, and no silent cuts.** Exact hierarchical
   name first; then a signature match on gate type and fanin signature, which is
   how an inserted lockup is attributed to the crossing that needed it; then
   explicit entries in the mapping file. An unmatched compare point is an error,
   never a pass.
4. **Compare points at module boundaries and at every scan cell's Q and D,
   discharged with the existing two-copy miter.** The encoding is WP-008's:
   Tseitin clauses, a shared primary-input copy, a detection clause over
   observables. The good CNF is built once per design and reused across points,
   which is the same solver-reuse question WP-109 benchmarks.
5. **A counterexample, not only a verdict.** The distinguishing input vector and
   state, X-filled, exported into the pattern IR and replayed through the fault
   simulator, so a failure arrives as a pattern an engineer can run rather than a
   cell name to interpret.
6. **A verdict vocabulary that matches section 9.1's.** `equivalent`,
   `equivalent_after_reset`, `unproven` with the budget that expired. Never
   `equivalent` for "not found". A green check that means less than the reader
   thinks is the same class of error as calling a fault untestable because ATPG
   gave up.

## 6. What it does not do

- **No sequential equivalence for retimed or resynthesised designs.** A bounded
  k-frame check and a reset-conditional result at most; section 7 prices the
  induction extension separately and it is not part of the 30 ew.
- **No proof about black boxes.** An unmatched `BLACKBOX` on either side becomes
  a free variable of matched arity, and the report says so. A pass that hides
  its own don't-cares is not a proof.
- **No replacement for the structural check.** Chain order, bit positions and
  lockup placement stay with the scan map and WP-103; architecture 8.4 asks for
  both checks and this is one of them.
- **No cross-library techmap equivalence.** Cells are compared after
  decomposition to the primitive set of architecture 6.2, not as library cells
  with timing.
- **No waiver for WP-101.** Insertion still runs its own check; this engine is
  the check that has a counterexample and a hierarchy, not a reason to skip one.

## 7. Effort and placement

| Component | Work | ew |
|---|---|---|
| Correspondence and mapping | Three-tier match over the hierarchical view, mapping-file schema, unmatched-point diagnostics | 6 |
| Normalisation and manifest | `SE=0`, scan-path cut, lockup transparency, compressor don't-care, per-cut reason and hash | 5 |
| Miter and solver reuse | Good CNF per design, per-point incremental assumptions over CaDiCaL, budget and timeout handling | 6 |
| Counterexample path | Model extraction, X-fill, IR export, replay through the fault simulator, detection match | 5 |
| Hierarchical reporting | Compare points per module, failing-cell attribution, report schema with point hashes | 4 |
| Mutation regression | One injected bug per primitive and per transformation; a missed bug is a hard failure, not a triage item | 4 |
| **Total** | | **30** |

The mutation suite is not optional overhead. A checker that says "equivalent"
when it is wrong is worse than no checker, because the gate then rests on a tool
nobody validated; these 4 ew are the engine's own gate evidence.

**Deferred, priced separately:** induction with strengthening invariants and a
reset-state correspondence, 8–14 ew. It is only wanted if a design reaches the
flow with registers renamed or retimed, which is a synthesis-side event, not a
DFT-side one.

Two placements, identical work and tests:

| Option | Effect | Defensible when |
|---|---|---|
| **A (recommended): WP-216 in P2** | P2 goes from 166/187 to 196/187, 105% of the phase's capacity line, inside the 110% rule; the 9 ew over the line comes from reserve | WP-202's decompressor is what breaks name matching, so the engine is wanted at the phase that adds it |
| **B: WP-315 in P3** | P2 stays at 89%; P3 goes from 186/286 to 216/286, 76% | Compression slips past P2, or the approver prefers P2 frozen while the parity runs are open |

## 8. Gate and plan effect

No gate criterion moves and no threshold changes. G1.3 already reads "`SE=0`
netlist equivalent to original"; this engine proves that sentence and nothing
stronger or weaker. G5.1 and G5.3 already require a bypass equivalence proof
with "an equivalence log" as their evidence; this is a candidate producer for it
at M25, not a new requirement.

What changes, if item 2 is approved, is three evidence cells and one sentence:

- G1.3's evidence cell gains the engine's report and counterexample manifest
  beside, or in place of, "ABC `cec` / Yosys report";
- G5.1's and G5.3's evidence cells name the same producer for their bypass
  proofs;
- architecture 14.4 gains one sentence naming the pass, and 8.4's third bullet
  gains the report schema.

That is a plan revision — an evidence cell is part of the gate pack, so it
cannot be edited in place — plus an architecture revision for the sentence. The
phase count, the roster, every other gate and every effort figure are unchanged.
The refusal path costs nothing on paper: G1.3 keeps the recipe, and the first
failure that needs a counterexample is absorbed by WP-313's sustaining line.

## 9. Risks

- **A checker that is trusted before it is validated.** Mitigation is section
  7's mutation suite plus the rule that its result names the compare point and
  the vector, so a reader can disagree with a specific claim rather than with a
  green tick.
- **A pass that proves its own don't-cares.** Every cut in the normalisation
  manifest is a place where equivalence is asserted rather than proved. The
  mitigation is that the manifest is hashed, reviewed with the gate pack, and
  cannot be edited by the run.
- **Name-based correspondence is fragile under generate blocks.** Yosys name
  mangling makes tier 1 miss and tier 2 do the work; tier 2's signature match is
  then load-bearing and must be tested against the same mutation set.
- **A second source of truth for correctness.** Architecture 6.1's argument —
  one database so the netlist that was checked is the netlist that was tested —
  is the reason this belongs on the `.dfdb` and not on a side path of Verilog
  files.
- **Scope creep toward Formality.** If the package starts claiming retiming or
  datapath equivalence, it has become the multi-year tool section 4 refuses and
  it should be cut back, not extended.

## 10. What would have to be true for this to be worth doing

Five conditions, each falsifiable, and each of which would justify a refusal if
it fails:

1. **The register set actually moves before the gate is re-evidenced.** A lockup
   latch at a crossing, or a compressor, arrives before G1.3's evidence is
   refreshed at P2, so the name-matched path fails on a real netlist rather than
   a synthetic one. If every insertion stays mux-D on unchanged instances, the
   recipe path wins and this should be refused.
2. **A failure has to be locatable.** The first real failure is a cell whose
   flattened name does not say where to look, so the engineer would otherwise
   bisect in simulation. If `equiv_status`'s list is enough, the third
   correspondence tier and the hierarchical report are waste.
3. **A counterexample is worth more than a verdict.** The team would have to
   re-derive the distinguishing vector by hand anyway, and the pattern IR
   already exists to carry it.
4. **No seat is already paid for.** This is the condition most likely to fail.
   If a Formality or Conformal seat is licensed for the DFT team, the honest
   answer is 2 ew of integration and no engine, exactly as the Phase 5 buy
   branch reads.
5. **Someone owns it past the first netlist.** A package with a gate criterion
   and an owner, not a script written for one milestone. The candidates are
   G1.3, then G5.1 and G5.3.

One measurement has to be taken early rather than promised: the compare-point
count on a 1 M-gate block, and whether per-point incremental SAT discharges it
inside a gate window. If it does not, the engine needs partitioning before it is
useful, and that is a finding the package reports at its first review, not a
promise in its plan.

## 11. Open questions for the approver

1. Does G1.3's evidence authority accept the recipe's report for the P1 block, or
   does the gate want the engine before the first stitched netlist?
2. Does the mapping file belong in the chip profile, where it is already
   versioned and hashed, or as a separate artefact with its own hash? Proposed:
   the profile, because a mapping that drifts from the profile is the same class
   of error as a profile that drifts from the netlist.
3. Should `equivalent_after_reset` pass G1.3, or be recorded as a limitation?
   Proposed: recorded, because a reset-conditional proof is weaker than the
   gate's wording and the wording is not this proposal's to change.
4. Is the compressor's network a don't-care region, as proposed, or a compare
   point in its own right? The second is a WP-203 question and is not asked
   here.

## 12. References

- `docs/specs/scan-cell-intake-change-proposal.md` sections 2 and 4
- `docs/specs/grx930-dft-atpg-readiness.md` sections 3 and 4
- `dft-atpg-platform-architecture-grx930-g100.md` 6.2, 6.3, 8.1, 8.4, 14.4
- `dft-atpg-implementation-plan.md` sections 3, 10, 15.1
- `src/shell/commands.cpp`, `src/core/frontend/yosys_recipe.cpp`,
  `src/core/frontend/yosys.h`
- `third_party/yosys-0.71.lock`
