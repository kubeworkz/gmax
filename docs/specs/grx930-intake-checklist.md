# grx930 DFT/ATPG intake checklist — TBD-01 and TBD-03

- Status: **intake request, no gate effect.** It restates G0 requests R4 and
  R5 for grx930, one row per deliverable, and adds the two things neither
  request names for grx930: the stitching statement and a tool consumer
  for the mapping table.
- Owner: DFT lead (intake audit). Design delivers TBD-01; DFT delivers
  TBD-03.
- Written against `main` at `a156a86`; the code statements were read there.
- Scope: grx930 only. G100's set is R5 in the G0 sign-off package and is
  not restated here.

## 1. How a row closes

A row is a deliverable, not a description. It closes only when all four
hold: the artifact is in the repository at a path that cannot change under
it, its per-file SHA-256 is recorded, the DFT lead accepts it against the
check in the row, and the acceptance is recorded in the G0 sign-off package
(section 1 for the snapshot, sections 5 and 6 for the defects it closes).
A verbal delivery, a shared drive path or a file that is edited after
acceptance closes nothing.

## 2. TBD-01 — netlist, libraries and the mapping table

| ID | Deliverable | Minimum content | Acceptance check | Unblocks |
|---|---|---|---|---|
| TBD-01a | grx930 gate-level netlist(s) | One Verilog file per mode, top module named, black boxes declared, every cell reference resolved | `read_verilog` elaborates every mode with no unresolved module, and the cell-count report reconciles against Design's reference | WP-004, WP-111 |
| TBD-01b | Liberty set | Every cell the netlist instantiates, the authoritative functional corner stated, a separate scan library if the scan cells live in one, plain `.lib`, `test_cell` present on every scan cell | Every instantiated cell resolves; every cell the mapping table calls scan carries a `test_cell` block | WP-003, WP-101 |
| TBD-01c | Scan-cell mapping table | One row per sequential cell type, in the twelve columns of G0 section 6.2 | Every sequential type in the netlist has a row; no row names a type the netlist does not instantiate; every active level stated | WP-101; the classification pass in `docs/specs/scan-cell-intake-change-proposal.md` |
| TBD-01d | Stitching statement | The word `unstitched`, or `pre-stitched` plus chain definitions: chain order, and per chain the cells in bit order as Q-net names, with SI, SO and SE port names | A pre-stitched package carries a `--scan-map`-shaped JSON that `run_atpg --scan-map` reads without a refusal; an unstitched package says so in one sentence in its README | Section 4 below; WP-102 |
| TBD-01e | Async and gated control inventory | Reset and set nets, with the group each belongs to; gated clocks, with the enable net; which of them reach the top level | Every async and gated control named, and its top-level reachability stated | WP-101, WP-103 (DFT004, DFT005) |
| TBD-01f | X-source inventory for the block | Memories, analog macros, black boxes and synchronizers, by instance pattern; dated 2026-12-03, the Linux boot path's X-sources as well (section 2.1) | The list covers every instance the netlist has of each named kind | WP-209 (policy is TBD-07, M2) |

TBD-01d is the row that decides the schedule, and section 4 says why. The
package is one delivery: a netlist without its Liberty set or its mapping
table cannot be consumed, and splitting the delivery only moves the
refusal later.

### 2.1 Scope note, 2026-12-03: the chip direction is now Linux compatible

The stated direction for grx930 is now Linux compatible. That is a
direction change, not a change to any deliverable above, and it enlarges
TBD-01f rather than narrowing it: a Linux-capable boot path would be
assumed to touch the caches, the DDR PHY, the PLLs and the analog
macros, so the X-source inventory should be prepared to name those
instances too. The same direction hardens three TBD-03 fields — 5 (clock
plan), 9 (lockup and clock mixing) and 11 (power domains) — because each
now describes clocks, crossings and supplies that must exist for Linux to
run, not only for a stuck-at test.

This note records the scope; it does not order the work. Whether Linux
must boot at speed before or after a stuck-at-only first pass is a
sequencing decision. Phase 5 carries the SRAM BIST and TBD-14 asks for its
memories at M25, so the two orders cost differently and neither is chosen
here: that is an ARCH decision, recorded in the architecture and in the
plan revision. Nothing in the gated plan or architecture documents changes
on the strength of this note.

## 3. TBD-03 — the grx930 scan specification

One frozen file at `profiles/grx930/<block>-scan.yaml` (or the recorded
immutable path), using architecture section 3's `scan:` and `constraints:`
keys plus a signed table for values that do not fit them. A value that
cannot be final is marked `provisional: true` with the decision that will
replace it; nothing is blank or `TBD`.

| # | Field | grx930 requirement |
|---|---|---|
| 1 | Chip, block, profile | `chip: grx930`, block name, profile path. No G100 substitute. |
| 2 | Scan style | `mux_d` or a dedicated scan-flop path; if hybrid, which cell types use which. LSSD is out of scope. |
| 3 | Sequential-cell scope | Every scannable type; latches excluded, bypassed or reported as a DRC error; black boxes listed; no unclassified sequential instance. |
| 4 | Chain plan | Chain count, target and maximum length, maximum length skew (5% default), and whether the count is final or provisional pending TBD-04. |
| 5 | Clock plan | Test clock names and top-level ports; domains and compatible groups; shift versus capture role; generated-clock relationships; the SDC path and its hash. |
| 6 | Scan enable | SE port name or names, active level, sharing rule, reset and test-mode default. The capture value must be 0 for the G1.3 `SE=0` proof. |
| 7 | Test-mode pins | Name, direction, active level, default, and the relationship to SE. Every test-mode control insertion needs must be reachable from the top level. |
| 8 | Scan I/O | SI and SO port names, counts, directions, bit order (1-based from scan-in unless stated). Chain count must not exceed the available pins. |
| 9 | Lockup and clock mixing | Lockup policy (`auto`, `always`, `never`), insertion points at domain crossings or segment boundaries, and the clock groups that may never share a chain. |
| 10 | Async and gated controls | Async set/reset pins and groups with their test-mode value or bypass; the gated-clock bypass method and ports. Uncontrolled async or gated clocks are errors, not defaults. |
| 11 | Power domains | Power-domain boundaries for chain partitioning, or an explicit single-domain statement. |
| 12 | Chain order | Deterministic order and tie-breaks within a chain, and the scan-map bit numbering convention. |

The spec is grx930's and no other chip's.
`docs/specs/TBD-03-scan-spec-draft.md` is a G100 draft with its unknown
values still unresolved; it is not this
delivery, must not be loaded as grx930's, and cannot close G0-D04.

## 4. The decision the package has to make: stitched or unstitched

Today neither path works, and that is what TBD-01d forces into the open.

- **Unstitched.** The netlist is functional Verilog. Every scan cell has to
  be created by this project, which is WP-101, and WP-101 is unauthorized
  until G0-D04 closes and a separate written start authorization is issued.
  Until then an unstitched grx930 netlist can be read, elaborated and
  graded as an unscanned design, and nothing more.
- **Pre-stitched.** The netlist arrives from Design with its scan cells
  already in the design and its chains defined. That removes WP-101 from
  the critical path but hits blocker 3 head on: the importer cannot see a
  scan cell, and `--scan-map` rejects a `Dff`. The classification pass
  proposed in `docs/specs/scan-cell-intake-change-proposal.md` is what
  makes this path work, and it is the only path that does not wait on
  WP-101.

The ask is not "choose one and be silent about the other". Deliver the
mapping table either way, and state which path the block is on, because the
mapping table is what both paths consume and the statement is what decides
whether the schedule waits on a gate or on a change proposal.

### 4.1 Decision, 2026-12-02: the classification pass waits for TBD-01d

`docs/specs/scan-cell-intake-change-proposal.md` is deferred, not refused
and not scrapped. WP-013 is not approved today, no effort is booked against
it, and P0 stays at 58/60. The reason is that the pass's value rests on a
fact nobody has delivered: on a pre-stitched netlist it is the only path
that does not wait on WP-101, and on an unstitched one it buys nothing,
because the cells it would classify do not exist until WP-101 creates them.
Approved now, it would spend three engineer-weeks in a phase the plan says
has no reserve (61/60 as proposed), on tests that could only be synthetic —
the same reason WP-103's six rules were cut.

Three outcomes, each with its trigger, so the deferral ends at a named
event instead of at the next review:

- **TBD-01d says `pre-stitched`.** WP-013 is approved in the same week.
  ARCH records it in architecture 7.1, and the plan revision puts it in P1
  ahead of WP-101 (93 to 96 ew, 92%), not in P0. The chain definitions in
  TBD-01d are the acceptance corpus, so the tests are real netlists rather
  than synthetic ones, and the decision is taken once.
- **TBD-01d says `unstitched`.** The proposal is closed. Sections 2 to 5
  stay in the tree as the record of the gap and its measured evidence;
  WP-013 is not carried as deferred scope, and no gate pack, package list
  or capacity line cites it. The mapping table is still delivered. The
  work returns only if a stitched design turns up later, as a new proposal.
- **No statement by the P0 gate review.** TBD-01d is escalated as schedule
  risk rather than carried quietly into P1. The P0 gate pack records the
  date of this decision, the absence of a stitching statement, and the cost
  of both paths — WP-101 behind an open G0-D04 on one side, an unapproved
  scope change on the other. Plan section 13 makes escalation at the gate
  the default for an intake item still open at its needed-by date; the PM
  records it, and ARCH is named for the architecture sentence the
  pre-stitched path would need.

The wait is bounded by the gate. It has no other date, and silence does not
extend it: a later gate with still no statement escalates again rather than
renewing the deferral.

## 5. Acceptance procedure

1. **Design delivers one package** at a path that cannot change under it,
   with a per-file SHA-256 list. Record: the package README.
2. **DFT runs the intake audit.** Netlist elaborates and reconciles; every
   sequential type appears in the mapping table; every Liberty cell the
   netlist instantiates is present; every port named in TBD-03 exists in
   the netlist; a pre-stitched package's chain JSON parses. Record: the
   audit output, attached to the package.
3. **The DFT lead accepts or rejects each row.** A rejection names the row,
   the field and the reason. Record: this checklist, signed (section 8).
4. **Paths and hashes go into the G0 sign-off package.** G0-D04 closes on
   the accepted TBD-03 file; G0-D05 closes on the accepted TBD-01 set.
   Record: the gate pack's snapshot, with the package hash.
5. **A written WP-101 start authorization is issued**, naming WP-101 and
   the evidence it rests on. The signed G0 package is not one. Record: a
   new decision, not an edit to this checklist.
6. **The grx930 profile is frozen**: every `[INTAKE]` field of architecture
   16.3 filled from the accepted artifacts. Record: `profiles/grx930/` plus
   the profile hash.

Step 2 is manual today, and the checklist should say so rather than imply a
tool that is not there: the importer does not report unclassified
sequential types, so the cell-type audit is a netlist grep against the
mapping table until the classification pass lands.

## 6. State at a156a86

| Item | State | Why |
|---|---|---|
| grx930 netlist | Does not exist | No grx930 netlist in the tree; every `[INTAKE]` field of architecture 16.3 except the assumed mux-D scan style is `TBD` |
| grx930 Liberty set | Does not exist | No grx930 library in the tree |
| Scan-cell mapping table | Does not exist | And it would have no consumer today: the importer emits no scan cell (readiness note section 3) |
| grx930 scan spec | Does not exist | The G100 draft is not it; the draft's own unresolved-values table is the evidence |
| G0-D04 | Open | Blocks WP-101 |
| G0-D05 | Open | Closes only on the accepted grx930 set |
| grx930 profile | `TBD` except the assumed mux-D scan style | `profiles/grx930/` holds only `.gitkeep` |

## 7. Not in this checklist

Each of these is its own request, with its own gate, and bundling them here
would let a partial delivery look complete:

- **TBD-06**, the capture procedure (M1; WP-201, G2.6).
- **TBD-07**, the X-source policy (M2; WP-209) — TBD-01f is only the
  block's inventory.
- **TBD-04**, the ATE platform and pin map (M1; WP-211).
- **TBD-05**, the compression decision (M3; WP-202).
- **TBD-08**, the TMAX version, license and scripts (M1; G2.1 to G2.4).

## 8. Sign-off

| Role | Name | Accept or reject | Signature | Date |
|---|---|---|---|---|
| Design (netlist, libraries, mapping table) | | | | |
| DFT lead (owner of this checklist) | | | | |
| DFT (author of the scan spec) | | | | |

## 9. References

- `docs/specs/grx930-dft-atpg-readiness.md` sections 1 to 4
- `docs/gates/G0-sign-off-package.md` sections 1, 5 and 6
- `docs/specs/scan-cell-intake-change-proposal.md`
- `dft-atpg-platform-architecture-grx930-g100.md` 3, 3.1, 16.3
- `dft-atpg-implementation-plan.md` section 13
