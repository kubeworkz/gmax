# Third-party freeze — change proposal for the two pins

- Status: **proposal, no code, no gate effect.** It says what closing TBD-09 and
  TBD-11 must produce and which files carry the result. It authorizes no work.
- Owner: WP-001 (build, dependencies, CI skeleton), with Legal for TBD-11 and
  Executive + DFT lead for TBD-09.
- Written against `main` at `e7053f0`; every statement below was read at that
  commit.
- Companion: `third_party/README.md`, `third_party/yosys-0.71.md`,
  `third_party/minisat-2.2.1.md`.

## 1. The decision requested

| # | Question | Recommendation | Approver |
|---|---|---|---|
| 1 | May the two pins be frozen for internal use, on the evidence already in `third_party/`? | Yes, with the four legal answers in section 4 | Legal (TBD-11) |
| 2 | Is the build branch recorded as the answer to TBD-09? | Yes; the pin already serves ADR-002's subprocess boundary | Executive + DFT lead |
| 3 | May a 2 ew WP-001 change set carry the freeze into the repository? | Yes, in one change set: docs and two script lines | ARCH, plan revision |

A refusal of item 1 leaves the warning in place and leaves WP-001's dependency
row open. A refusal of item 2 alone changes nothing mechanical: the freeze is
still gated by item 1, because `third_party/README.md` sequences the two.

## 2. The finding that shapes the change

Closing TBD-09 and TBD-11 does **not** stop the warning by itself. The warning is
a fixed string in two scripts, and nothing in the tree reads a decision record:

- `tools/bootstrap-yosys.sh:53` prints `bootstrap-yosys: TBD-09/TBD-11 are still
  open; this is a developer cache, not a frozen dependency`;
- `tools/bootstrap-minisat.sh:42` prints the same for TBD-11 alone;
- the two lock files say `Not frozen` in their first comment line;
- `third_party/README.md` opens with `No dependency is frozen yet`;
- the two pin documents say `**not frozen**` in their status line;
- `docs/adr/ADR-009-sat-integration.md` lines 19 and 86 say `third_party` is
  unfrozen.

So the freeze is two things taken together: a **recorded decision** (the TBDs)
and a **text change** in seven places. The order matters — the text change
states a fact, so it lands after the decision is recorded, not before.

## 3. What "frozen" has to mean here

Architecture 19.5 asks for dependencies "vendored or pinned by commit hash; no
floating `latest`", and a clean offline build once the cache is populated.
`third_party/README.md` adds four rules: a commit or verified archive hash, the
license, the ADR or package that introduced the pin, and no fetch during
configure or build.

The two pins already meet the first three. What is missing is the fourth: no ADR
or package records that the pins were accepted. The freeze therefore does not
need a vendored tarball in git and does not need a build change. It needs:

1. an approval text naming the pins, the use (internal, subprocess only) and the
   license obligations;
2. one record in the tree that the approval applies to these exact hashes;
3. removal of the seven statements that say the opposite.

Keeping the archives out of git stays correct after the freeze. The offline
build gate proves the cache-only path already; an 18 MB tarball in git would add
nothing to that proof.

## 4. TBD-11 — what Legal must answer

Four answers, each short enough to sit in a memo. The evidence for all four is
already written; none of it needs new engineering:

| # | Question | Evidence supplied | If the answer is no |
|---|---|---|---|
| 1 | Is internal use approved, with attribution? | `third_party/licenses/Yosys-ISC.txt`, `third_party/licenses/MiniSat-MIT.txt`, the component table in `third_party/yosys-0.71.md`, the objects the link puts in the binary | The pins cannot be frozen; WP-001's dependency row stays open |
| 2 | What notice package applies if `gmax` or its evidence leaves the company? | the same table, plus the bundled-but-not-linked list (ABC, Slang, FST) | Distribution stays a separate gate; internal use can still be frozen |
| 3 | Are `libs/ezsat` and `libs/subcircuit` covered by the Yosys ISC notice? | they are Yosys-authored with no separate license file, and are linked into the binary | Either clear them or record them as an open item before distribution |
| 4 | Which side of SymFPU's dual GPL-3.0/BSD-3-Clause applies, given that this build compiles and links it? | `passes/cmds/symfpu.cc` is compiled against `libs/symfpu` and its object is in the binary, so an election is needed now | The record names the side, most likely BSD-3-Clause; the pin cannot freeze without it |

Two smaller points belong in the same memo, because a reviewer will ask:

- **Provenance of the MiniSat archive.** It is the Debian/Ubuntu `minisat2`
  orig tarball, not an upstream GitHub asset, because the upstream mirror tags
  2.0 and 2.2.0 only. `minisat-2.2.1.lock` already says this.
- **Archive retention.** Both pins are remote release or archive URLs. If the
  upstream asset is withdrawn, the hash no longer helps. Ask Legal and IT to
  keep an internal mirror and to record the mirror's hash beside the upstream
  one.

## 5. The proposed change set

One change set, five documents, one new ADR, two script lines, no code and no
build change. Effort 2 ew: 1 ew legal packet and follow-up, 0.5 ew text, 0.5 ew
the guard in section 7.

### 5.1 New record

`docs/adr/ADR-014-pinned-dependencies.md` — the record the architecture and the
README ask for. It states: the two pins, version, tag and commit, archive
SHA-256 and size, license, the frozen CMake and make arguments, the approval
date and owners, the approval scope (internal use; distribution per TBD-11's
answer), and that any change to a `.lock` field is a new decision, not an edit.
The next free ADR number is 014, because 009 to 013 are taken.

### 5.2 Status text, changed from "not frozen" to a dated record

| File | Place | New wording |
|---|---|---|
| `third_party/yosys-0.71.lock` | line 1 | `# Yosys pin for WP-004. Frozen <date> under ADR-014; do not edit a field without a new decision.` |
| `third_party/minisat-2.2.1.lock` | line 1 | `# MiniSat pin for G0.2. Frozen <date> under ADR-014; do not edit a field without a new decision.` |
| `third_party/README.md` | opening paragraph | both pins are frozen under ADR-014, and the cache stays outside git |
| `third_party/yosys-0.71.md` | status line | `**Status:** frozen <date> under ADR-014.` |
| `third_party/minisat-2.2.1.md` | status line | the same |
| `docs/adr/ADR-009-sat-integration.md` | lines 19, 86 | "still unfrozen under TBD-11" becomes a reference to ADR-014 |
| `dft-atpg-implementation-plan.md` | 460, 671, 673 | section 9.5 and the two section 13 rows record the closure and name ADR-014 |

### 5.3 Two script lines

- `tools/bootstrap-yosys.sh:53` — delete the warning echo.
- `tools/bootstrap-minisat.sh:42` — delete the warning echo.

Both are `echo ... >&2` lines. Removing them changes no exit code, no output on
stdout, and no behaviour of either script; it removes a message that would then
be false. `tools/check-yosys.sh` and `tools/check-minisat.sh` print no such
warning today and need no edit.

### 5.4 Plan bookkeeping the repository enforces

Editing the plan means recomputing the plan hash in section 15.1 and, if the
architecture text moves, re-pinning the baseline blob. Both are caught by
`check-doc-drift.py`, so they are work in the change set, not after it. Closing
the two TBDs is a scope-affecting statement only in the sense that WP-001's row
closes; no phase, gate, effort or capacity figure moves.

## 6. What does not change

- the build recipe, the CMake and make arguments, and the cache layout;
- the cache stays outside git; no tarball or binary is tracked;
- the offline build gate keeps its "skip when the cache is absent" behaviour,
  because the default gmax build still does not link Yosys or MiniSat;
- `GMAX_G0_2_GATE=1` keeps its hard-failure meaning for the `sat-gate` job;
- no gate threshold moves, and G0.2's evidence does not change.

Making the cache mandatory in CI would change what a clean checkout must fetch
before it can pass. That is a separate proposal; the freeze does not need it.

## 7. Optional hardening, inside the same change set

A freeze that nothing enforces drifts. Two cheap guards, either at 0.5 ew:

- a `third_party/README.md` rule that a `.lock` change must touch ADR-014 in the
  same change set, which a reviewer can check without tooling;
- or a `check-doc-drift.py` case that fails when a `.lock` file's version or
  SHA-256 field differs from the values ADR-014 records.

The first is text and costs nothing. The second is the one that holds after the
people who wrote it have moved on. It is worth taking only if the pins are
expected to move again, which the plan does not currently expect.

## 8. Risks

- **The legal answer is narrower than internal use.** The freeze then covers
  only internal use, and distribution stays a separate gate. That is the planned
  fallback, not a failure: the record states the scope it got.
- **An upstream asset disappears.** The hash detects a change, not an absence.
  Mitigation: the internal mirror and the second hash, section 4.
- **The freeze makes pin moves heavier.** Every later change to a `.lock` field
  needs a new decision. That is the intent, and it is why the ADR must say so
  before the first such change, not after.
- **A text-only freeze.** If the two warning lines are removed but no ADR lands,
  the tree asserts a freeze that no record supports. The change set is one unit
  for that reason.

## 9. What would have to be true for this to be worth doing

1. Legal answers the four questions in section 4 in writing, with a date and a
   named owner.
2. The answer covers internal use for both pins; a narrower answer freezes one
   pin at most.
3. TBD-09 is recorded as build, by the two owners named in the plan's section 13.
4. The seven "not frozen" statements and the two warning lines change in the
   same change set as ADR-014, so no commit claims a freeze before the record
   exists.
5. The plan hash in section 15.1 matches after the plan edit, and
   `check-doc-drift.py` passes.

If any one of them fails, the correct outcome is the tree it has now: the pins
work, the warning is true, and WP-001's dependency row stays open.

## 10. Open questions for the approver

- Does Legal want the memo to cover the review host's own copies, or only what
  is tracked in this repository?
- Is the internal mirror an IT or a Legal obligation, and which store does it
  use?
- Does the freeze cover the 0.70 fallback in `yosys-0.71.md`? This proposal
  assumes not: a fallback is a pin that was never verified.
- Should the guard in section 7 land in the same change set, or wait for the
  first pin move?

## 11. References

- `dft-atpg-platform-architecture-grx930-g100.md` 19.5 and 20.1
- `dft-atpg-implementation-plan.md` section 9.5, section 13, WP-001, WP-004,
  WP-008
- `third_party/README.md`, `third_party/yosys-0.71.lock`,
  `third_party/minisat-2.2.1.lock`
- `third_party/yosys-0.71.md`, `third_party/minisat-2.2.1.md`
- `docs/adr/ADR-002`, `docs/adr/ADR-009-sat-integration.md`
- `tools/bootstrap-yosys.sh`, `tools/bootstrap-minisat.sh`,
  `tools/check-offline-build.sh`, `check-doc-drift.py`
