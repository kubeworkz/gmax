# TBD-08 — TetraMAX access for the parity baselines (procurement request)

**Status:** Request for procurement and legal review; not a commitment to purchase.
**Owner:** DFT lead (technical), PM (commercial), Legal (TBD-11).
**Needed by:** M1; the first run is at M4 (G1.7). Transition access is needed
before the M9 baseline; the seat is in use through M24 (G4.5).

## 1. Why this is on the critical path

TBD-08 supplies the licensed release that every parity claim is measured
against. It is listed in the plan's schedule-critical external inputs — the
class that "cannot be recovered by working harder" — because a baseline is only
valid on the exact inputs it ran on. A release obtained after the parity blocks
move produces a comparison on a different netlist, which architecture 17.1
rejects. Late access therefore no longer removes ten gate criteria: since
section 15.2 landed, eight of them keep an absolute restatement. It still
costs the comparison in all ten, records G2.2 unmet, and leaves G4.5's
comparison report absent with a signed limitation in its place.

There is nothing to install today: Appendix B of the implementation plan records
that no `tmax` or `tetramax` executable or install root exists on the build
environment.

## 2. What we are asking for

| # | Item | Specification | Quantity | Needed by |
|---|---|---|---|---|
| 1 | TetraMAX ATPG, qualified release | A named release we can freeze; it must be the release the P2 transition protocol's command order is validated against, because command spelling and option support vary between releases. We record the exact version string in the parity ledger and in decision record `D-TR-01`. | 1 concurrent seat, 24 months | M1 (version named), M4 (first run) |
| 2 | Transition-delay (at-speed) feature | Separately licensed from base ATPG. The P2 transition protocol makes it an entry condition: without it the M9 baseline decision is blocked, and substituting a stuck-at run or published data is not permitted. | 1 seat, same term as item 1 | Before M9 |
| 3 | Diagnosis capability | Required at M9 to confirm the P3 target: one run on the frozen netlist, scan map and failing pattern logs, with the version, options and licence recorded. Section 6 of the benchmark document fixes two prerequisites, confirmed at M8 and recorded in `D-DIAG-01`: the run must accept failing-pattern logs we supply in STIL or WGL, not only patterns it generated itself, and it must export a machine-readable ranked suspect list carrying type and group information. Our own STIL output is the 1.1 subset. Whether both sit in the base ATPG seat or on a separate order line is not recorded in any document we hold; see section 5. | Same seat if bundled | M8 (before M9 freeze) |
| 4 | Install host | Linux x86_64 parity host, installed under a fixed install root. Host class, thread count and memory limit are frozen in the baseline record, and the host must match the GMAX runtime host because the runtime criterion is a ratio measured on the same hardware with a warm cache. Licence server must be reachable from that host. | 1 host | M4 |
| 5 | Library view support | The freeze package requires both the Liberty libraries and the TMAX library view, with scan-cell and timing information, plus an SPF test protocol carrying the at-speed launch and capture waveforms. Our side reads a Liberty subset (`cell`, `pin`, `function`, `ff`, `latch`, `statetable`, `test_cell`), imports SPF to replay TMAX patterns, and writes the STIL 1.1 subset. The version ranges the release accepts are not recorded in any document we hold; see section 5. | n/a | M4 |
| 6 | Evaluation access before purchase | The command skeleton in the P2 protocol has never been run against an installed release: Appendix B records no `tmax` or `tetramax` executable or install root on the build host, and protocol section 5.2 notes that command spelling and option support vary by release, so an unvalidated script is illustrative. An evaluation on the target host would settle the command order, the library read, the two diagnosis prerequisites and the transition-delay feature before a purchase is committed. The 30-day term is a commercial choice, not a recorded requirement. | 30 days, 1 host | Before the purchase decision |
| 7 | Output retention confirmation | Legal confirmation that patterns, reports and `report_settings` produced by the tool may be stored in our repositories and CI artifacts and quoted in the parity ledger and release package. This is a TBD-11 input, not a tool feature. | n/a | M1 |

Items 1–5 are the ask. Item 4 is the one most often left off a purchase order
and is the one that costs weeks when it is missing.

## 3. The four run scripts this has to support

These are our deliverables, listed so the ask can be judged against them. Each
freezes its inputs and hashes them before it runs.

| Flow | What it runs | Purpose | First needed |
|---|---|---|---|
| Stuck-at, 50 k block | Build model, common DRC, stuck-at faults, ATPG, pattern write | `G1.7`: the first pattern-count and runtime comparison, and the early warning on pattern-count drift | M4 |
| Stuck-at parity, three blocks | Same flow on the three P2 parity blocks, with the frozen freeze package | `G2.1`–`G2.4`: coverage, pattern count, runtime, fault states | P2 (M6–M9) |
| Transition LOC, and LOS only where qualified | Transition model, LOC launch on the system clock as primary; LOS only where scan enable is routed and timed for at-speed switching and DRC passes | `G3.1`, `G3.2`: the M9 transition baseline the P3 target is fixed against | M9 |
| Diagnosis | Diagnosis on the frozen netlist, scan map and failing pattern logs | `G3.3`: the confirmation attached to the P3 result record | M8–M9 |

A fifth, smaller use: the P2 `WP-210` script-migration table is written from the
same release's command surface, so the version we freeze is also the version
whose commands we alias.

## 4. What we owe back, and how TBD-08 closes

TBD-08 is closed by evidence, not by a purchase order:

- the exact version string and `report_settings` captured and recorded in
  `D-TR-01`;
- the licence feature strings confirmed, including transition and diagnosis,
  and the two diagnosis prerequisites demonstrated: failing-pattern input in
  STIL or WGL, and a machine-readable ranked suspect export;
- `tmax` executes on the frozen host, and a common DRC passes on parity block
  P2-A with its SPF;
- one 50 k-block stuck-at run completes and writes patterns and reports;
- the same-host runtime baseline that `G2.3` compares against;
- the four scripts above committed with their frozen inputs and hashes.

If the version we are offered is not the one the protocol is validated against,
the protocol is updated and the M9 decision record amended before any baseline
run, per the transition protocol's section 5.5. We do not reorder commands to
make a sequence work.

## 5. Questions for the vendor

- Is the transition-delay feature a separate part number, and is it included in
  an evaluation?
- Is diagnosis included in the ATPG seat, or licensed separately? It has to
  cover failing-pattern input in STIL or WGL and a machine-readable ranked
  suspect export carrying type and group information.
- Which Liberty, SPF and STIL versions does the release support? Our side is a
  Liberty subset, SPF import and a STIL 1.1 writer, so a supported range that
  excludes any of those is a gap we need to know about before M4.
- Is the licence node-locked, named-user or floating, and what does a second
  concurrent seat cost during the M9 baseline?
- Are there capacity or block-size tiers above which a different licence
  applies? The plan does not record one and we would rather know before the
  1 M-gate block runs.
