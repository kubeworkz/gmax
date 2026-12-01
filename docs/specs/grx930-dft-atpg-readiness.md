# grx930 DFT/ATPG readiness — three blockers

- Status: **position note, no gate effect.** It records why grx930
  DFT/ATPG work cannot start, and what has to land first.
- Owner: DFT lead.
- Checked against `main` at `cb84e09`; every code statement below was read
  at that commit.
- Scope: grx930 only. G100 readiness depends on a different intake set
  (TBD-02) and is not assessed here.

> **Answer: no.** DFT insertion and ATPG cannot start on grx930 today. The
> three blockers are independent — each one alone stops the work. The chip
> inputs have not been delivered; the gate that would authorize the
> insertion package is signed with that package excluded; and the tool
> cannot describe a scan cell even if one arrived.

## 1. Blocker 1 — the chip inputs do not exist yet

Architecture 16.3's grx930 profile is `TBD` in every `[INTAKE]` field: top
module, netlist, libraries, clock domains, chain count and length, test
clocks, compression, ATE format, X sources. The 3.1 intake checklist is
the same list stated as deliverables.

Plan section 13 tracks the two that gate everything else:

| Item | ID | Owner | Needed by | Blocks |
|---|---|---|---|---|
| Netlists and libraries, both chips | TBD-01, TBD-02 | Design | M1 | WP-003, WP-004, WP-111 |
| Scan spec (chains, clocks, SE) | TBD-03 | DFT | M1 | WP-101, WP-102 |

TBD-01 is the grx930 netlist and Liberty set, plus the scan-cell mapping
table the G0 package (section 6.1) asks for: one row per sequential cell
type, with its scan function. No grx930 netlist, Liberty file or scan
mapping is in this repository.

TBD-03 is the frozen scan specification WP-101 and WP-102 consume: scan
style, enable, clocking, chain count, length skew, test-mode pins, lockup
and mixing policy. `docs/specs/TBD-03-scan-spec-draft.md` is a G100 draft
that leaves its unknown values unresolved; it is not TBD-03, must not be
loaded by insertion, and cannot close G0-D04.

## 2. Blocker 2 — WP-101 is not authorized, and G0-D04 is open

The G0 decision is **GO-WITH-WAIVERS (W1, W2)**, signed 2026-11-24, and
the sign-off package states the consequence in its own header: G0 is not
recorded as met without waivers, and **WP-101 is not authorized**. Two
defects stay open:

- **G0-D04** — the TBD-03 scan spec is not accepted; it blocks WP-101.
- **G0-D05** — the TBD-01/TBD-02 input sets are not accepted. The grx930
  set is required before G0-D05 closes and before the grx930 profile
  freezes.

So the sequence is not "wait for data, then start". The spec and the input
sets have to be accepted, their paths and hashes recorded in the G0
package, and a separate written start authorization issued, before WP-101
opens. A delivered netlist on its own changes nothing about that.

## 3. Blocker 3 — there is no scan cell on the grx930 code path

This blocker survives a hypothetical netlist delivery, which is why it is
worth naming now rather than at intake.

- **The Verilog importer never emits a scan cell.**
  `src/core/frontend/yosys.cpp` maps the sequential cells it understands
  to `Dff` or `Dlat` only. Nothing in the importer, the `.dfdb` writer or
  the CLI produces `GateType::ScanCell`, so a stitched netlist read from
  Verilog arrives as ordinary flip-flops.
- **`--scan-map` refuses anything that is not one.**
  `src/core/dft/scan_map.cpp` builds a chain only from nets whose driver
  is a `ScanCell` and rejects the rest with `net '<name>' is not driven by
  a scan cell`; `derive_chain_map` collects the same gate type. An
  externally stitched netlist therefore cannot be described either — the
  reader has no scan cells to point at.
- **Only a hand-built database has them.** `tests/unit/scan_map_test.cpp`
  is the one place a `ScanCell` gate is constructed, because scan-flop
  synthesis is WP-101 work.

The consumers are already shaped for scan cells: PODEM, the SAT miter,
implication, the five-valued evaluator and the capture model all branch on
`ScanCell`. The gap is the producer, not the kernel.

## 4. What has to land first, in order

1. **TBD-01** — grx930 netlist(s), the Liberty set including a scan
   library, and the scan-cell mapping table. Design owns it; plan section
   13 needs it at M1.
2. **TBD-03** — the frozen grx930 scan specification, accepted and hashed.
3. **G0-D04 and G0-D05 closed** — both acceptances recorded in the G0
   sign-off package, with paths and hashes.
4. **WP-101 start authorization** — a new written decision that names
   WP-101 and the evidence it rests on. The signed G0 package is not one.
5. **A scan-cell producer on the front end** — the importer or a scan
   replacement pass must create `ScanCell` gates with their scan pins, or
   `--scan-map` must accept a stitched netlist some other way. Without
   this, items 1–4 still end at a refusal.
6. **WP-102 stitching** — chain assignment, lockup insertion and the scan
   map, then post-insertion DRC (WP-103).

Item 5 is the smallest piece of tool work in the list and the only one the
project controls directly; it is also what makes items 1–4 usable the day
they arrive. Adding it is a scope change, so it goes through architecture
change control and a plan revision rather than starting as a local
decision.

## 5. What is not blocked

Everything that runs on an unscanned design is done or in progress:
netlist read and elaboration, the fault list, PODEM and SAT grading, the
64-lane fault simulator, and the WP-104 scan-frame model, whose four
slices landed (`91c993b`, `8dc61c1`, `287a676`, `b00111e`) on c432/c499
evidence. WP-104's design note is still marked DRAFT and there is no
stitching behind it, so the frame model is a design note with code under
it rather than a released capability.

That work can continue and can be exercised on the public benchmark
blocks. It cannot produce a grx930 pattern.

## 6. What this note is not

- Not a gate record: it moves no gate, and G0's decision and open defects
  stand where they are.
- Not a judgement on the intake: it records the state of the inputs, not
  why they are late.
- Not the decision on item 5: the note says the gap exists and what
  depends on it; the change-control path decides whether it is taken up
  now.

## References

- `dft-atpg-platform-architecture-grx930-g100.md` sections 3.1 and 16.3
- `dft-atpg-implementation-plan.md` section 13
- `docs/gates/G0-sign-off-package.md` sections 1, 5 and 6
- `docs/specs/TBD-03-scan-spec-draft.md`
- `docs/specs/WP-104-scan-frame-model.md`
- `docs/specs/WP-104-implementation-slices.md`
