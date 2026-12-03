# Scan-cell intake — change proposal for grx930 blocker 3

- Status: **proposal, no code, no gate effect.** It asks for an architecture
  change and a plan revision; nothing in it authorizes work.
- Deferred on 2026-12-02 until TBD-01d states the path: the intake
  checklist section 4.1 records the approving and closing triggers.
- Owner: DFT lead.
- Written against `main` at `a156a86`; every code statement below was read
  at that commit.
- Companion: `docs/specs/grx930-dft-atpg-readiness.md` sections 3 and 4
  (item 5 names this gap as the smallest piece of tool work on the path).

## 1. The decision requested

Two decisions, taken separately:

| # | Question | Recommendation | Approver | Recorded in |
|---|---|---|---|---|
| 1 | May the front end classify a scan cell at import, so that a stitched netlist yields `GateType::ScanCell`? | Yes, as specified in section 4 | Architecture owner (ARCH) | Architecture 7.1, one sentence naming the pass and its input |
| 2 | Where does the work land? | A new package, WP-013, in P0 at 3 ew; P0 goes 58/60 to 61/60 (102%) | ARCH, plan revision | Plan section 3 table, section 15.1 row |

A refusal either way leaves item 5 of the readiness note open. Sections 6
and 7 are what that costs.

## 2. The gap, as measured

Four facts, each readable at `a156a86`:

- **Liberty already carries the declarations.** `liberty.cpp:450` reads a
  cell's `test_cell` block into `TestCell`, keyed by `signal_type`
  (`liberty.h:70`). `liberty.h:70-71` states the division of work: "WP-101
  turns this into scan mapping; WP-003 only preserves what the library
  declared."
- **The Verilog importer never produces a scan cell.** Every sequential
  `add_gate` in `yosys.cpp` emits `Dff` or `Dlat` (919, 952, 981, 1014,
  1052, 1108, 1166, 1198). A stitched netlist's scan flop is a library
  cell, and it is not mapped there at all: `yosys.cpp:588` sends it to
  `map_library_cell` (1258), which turns it into a module instance whose
  flop semantics are resolved by elaboration through the Liberty
  `ff`/`latch` description. Neither path emits `GateType::ScanCell`.
- **The consumers refuse anything else.** `scan_map.cpp:127` rejects a net
  named in a `--scan-map` whose driver is not a `ScanCell`;
  `derive_chain_map` (:150) collects only that type; `build_scan_view`
  rejects a gate that is not one (:176) and a gate with fewer than two
  fanins (:189), then reads fanin 0 as the data net and fanin 1 as the
  clock (:205).
- **The flat view cannot be repaired afterwards.** `scan_map.h:125` records
  why the map is keyed by the net a cell drives: "the flattened netlist
  keeps no per-gate name". The same holds for the cell type.
  Classification therefore cannot be a pass over the flat graph; it has to
  run where cell types still exist, inside import, before
  `DesignDb::flatten()`.

The database needs no change for it. `GateType::ScanCell` is already in the
serialised enum (`ids.h:42`), the `.dfdb` reader's range check admits it
(`dfdb.cpp:566`), and `constraints.cpp:264` counts it as state-holding
while `:270` counts it as edge-triggered. The gap is in the producer, not
in the store.

## 3. The option that is not taken: widen the map

The shortest fix is to let `--scan-map` name a `Dff` and have
`derive_chain_map` collect whatever the map lists. That is refused here,
because it erases the only property the map has: a chain entry can name a
cell the design itself declares to be a scan cell. If the map may name any
flip-flop, an unstitched netlist and a stitched one are the same document,
DFT001 ("scan cell not assigned to a chain") loses its denominator, and the
fully-scanned set test of WP-104 grades membership in a set nobody defined.
The refusal at `scan_map.cpp:127` is the safety property, not an oversight.

Landing scan replacement (WP-101) early is the other candidate. It is
refused on different grounds: it needs the scan spec, the spec needs
G0-D04, and G0-D04 is open; and it is insertion work, not intake. Doing
nothing is refused by the readiness note's own arithmetic: the mapping
table arrives with the netlist, so without a consumer items 1 to 4 still
end at the refusal.

## 4. The proposed change — classify, do not insert

One pass, in the front end, before flatten:

1. **Input is the TBD-01 mapping table**, in the twelve columns the G0
   sign-off package already requires (section 6.2): library cell,
   sequential type, data pin, clock pin, enable pin, async set/reset pins,
   scan data pin, scan enable pin, scan out pin, active levels, scan
   equivalent cell, source. No second format is invented for it.
2. **Match on the instance's library cell name.** A match produces a
   `ScanCell` gate whose fanins are the data net and then the clock net, in
   that order, so `build_scan_view` reads it unchanged. Latches stay
   unclassified: architecture 8.1 does not scan them in v1.
3. **An unclassified sequential cell type is a diagnostic, not a silent
   `Dff`.** It is an error when the run is scan-aware, meaning a chain map
   or a capture procedure was supplied, and a warning otherwise. That is
   the same line `--scan-map` already draws between a design it can
   describe and one it cannot.
4. **Scan pins are not wired.** A pin is not a net the flat view holds
   (`scan_map.h:28`), so the chain map keeps carrying scan-in, scan-out and
   enable by name. The table's pin columns serve the diagnostic text and,
   later, WP-102.
5. **One new option on the command that already imports.** `read_verilog
   --scan-cells <file>` (`commands.cpp:245`), provisional in exactly the
   sense `--scan-map` is: WP-102 owns the real mapping once stitching
   exists, and this option is replaced rather than extended. Its SHA-256 is
   printed with the scan-cell count. The `.dfdb` gets no provenance
   section: that is a minor-version change this proposal does not ask for,
   and the classification is already covered by the design's netlist hash,
   which moves when a gate type moves.

## 5. What it does not do

- **No insertion.** No mux-D, no scan-equivalent substitution, no test-mode
  or SE port creation, no `SE=0` equivalence proof. Those are WP-101.
- **No stitching.** No chain assignment, no lockup latches, no chain count
  check. Those are WP-102, and the DRC that follows is WP-103.
- **No evidence that a netlist is stitched.** The table says what a cell
  type is, never that the design uses it correctly. A netlist whose scan
  cells are in no chain is still DFT001 material, and the set test still
  refuses it.
- **No gate closure.** G0-D05 needs the delivered TBD-01 set, and this
  proposal does not stand in for it. WP-101 stays unauthorized either way.

## 6. Gate and plan effect

No gate criterion moves and no gate evidence changes: the pass grades
nothing on its own. What moves is scope, and scope moves through change
control: an architecture 7.1 sentence, then a plan revision (v0.13) with a
re-pinned baseline blob and a new hash row in section 15.1.

P0 goes from 58/60 to 61/60, 102% of the phase's capacity line, which is
inside the 110% rule. The alternative placement is P1 ahead of WP-101: P0
stays at 58/60 and P1 goes from 93 to 96 ew. If the architecture owner
prefers the front end frozen until ADR-002's staged integration closes,
that is the cheaper arrangement to defend, and the pass, its tests and its
review are identical either way.

## 7. Risks

- **Misclassification changes what is graded, silently.** A cell the table
  calls scannable that is not makes the frame model observe a D input no
  chain reaches. The mitigation is the table's own status: it is an
  accepted, signed, hashed TBD-01 deliverable, and a type absent from it is
  an error in a scan-aware run (rule 3), not a default.
- **The table and the netlist can disagree about pins.** The pass cannot
  prove that the SI/SE names in the table are the pins the instances carry,
  because it does not read the instance's pin map. That proof arrives with
  WP-101's equivalence run, and until then a disagreement surfaces at the
  first frame that does not replay.
- **Boundary creep toward WP-101.** The pass exists to make a design
  describable. If it starts appearing in insertion tests or grows an SE
  port, the boundary in section 5 has failed and the work belongs in
  WP-101 instead.
- **A fourth CLI surface.** A profile key would be better than a flag, and
  no chip-profile loader reads `profiles/` today: the only profile option
  in the shell is the capture procedure's (`commands.cpp:579`), and
  `read_verilog` takes positionals only. So the flag is the P0 shape and
  the profile key is its replacement, not a parallel path.

## 8. Open questions for the approver

1. Default for an unclassified sequential type with no scan input supplied:
   warning (proposed) or error?
2. Does the pass own the `SE=0` no-op guarantee for a netlist it
   classifies? Proposed: no, that is WP-101's proof.
3. Should the `.dfdb` record the table's hash? Proposed: no, the minor
   version is not worth it and stdout carries it.

## 9. References

- `docs/specs/grx930-dft-atpg-readiness.md` sections 3 and 4
- `docs/gates/G0-sign-off-package.md` sections 5.1 and 6.2
- `dft-atpg-platform-architecture-grx930-g100.md` 7.1, 7.2, 8.1
- `dft-atpg-implementation-plan.md` sections 3, 13 and 15.1
- `src/core/frontend/yosys.cpp`, `liberty.cpp`, `liberty.h`
- `src/core/dft/scan_map.cpp`, `scan_map.h`
- `src/core/db/ids.h`, `dfdb.cpp`, `constraints.cpp`
- `src/shell/commands.cpp`
