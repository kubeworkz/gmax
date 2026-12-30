# ADR-014: Pinned dependencies — Yosys 0.71 and MiniSat 2.2.1

- Status: **Draft.** Every decision that needs an owner is an open TBD item in
  section 5; no freeze is claimed by this document while they are open.
- Date: 2026-12-09
- Context: WP-001; architecture 19.5; TBD-09 and TBD-11; third_party freeze
  proposal in `docs/specs/third-party-freeze-change-proposal.md`

## Context

Architecture 19.5 requires every dependency to be vendored or pinned by commit
hash — or, when upstream publishes no tag, by a verified release-archive hash —
with no floating `latest`, and a clean offline build once the cache is
populated. `third_party/README.md` adds the fourth rule the architecture implies:
a pin exists when an ADR or package *records* it, beside its license.

Two pins have been selected, built and verified by engineering:

- **Yosys 0.71** for WP-004, which elaborates a netlist and writes JSON;
- **MiniSat 2.2.1** for the G0.2 SAT smoke, as an independent cross-check.

Both meet the first three rules already: each has an exact hash, a license notice
in `licenses/`, and a verification script. What is missing is the fourth — a
record that these exact hashes are accepted — and the two decisions that gate it,
TBD-09 (build vs buy) and TBD-11 (legal review). This ADR is the draft of that
record. It states the pins as facts and the decisions as open items, so the
freeze can land in one change set when the owners answer.

Nothing here is a build change. Both pins stay in a developer cache outside git,
and neither is fetched during configure or build.

## Decision

### 1. The two pins

A pin is the pair of an archive and its SHA-256, plus the source location the
archive came from. A lock file in `third_party/` is the machine-readable copy;
this table is the human-readable one.

| Field | Yosys 0.71 | MiniSat 2.2.1 |
|---|---|---|
| Version | `0.71` | `2.2.1` |
| Tag | `v0.71` | none — upstream tags `2.0` and `2.2.0` only |
| Tag object | `3d96f11b75d8cb521128f55ae9baf6f945837b02` | — |
| Commit | `b4c586fd37d0ec61bb38fc1a85fd6a2fde48fcd1` | — |
| Archive | `https://github.com/YosysHQ/yosys/releases/download/v0.71/yosys.tar.gz` | `https://archive.ubuntu.com/ubuntu/pool/universe/m/minisat2/minisat2_2.2.1.orig.tar.gz` |
| SHA-256 | `2ec7c2ee63bb9b4065d6d5fff2786a1455e834f90ede8eb1d47791153ebef2a5` | `e54afa3c192c1753bc8075c0c7e126d5c495d9066e3f90a2588091149ac9ca40` |
| Size (bytes) | `18847330` | `44229` |
| License | ISC (`third_party/licenses/Yosys-ISC.txt`) | MIT (`third_party/licenses/MiniSat-MIT.txt`) |
| Used by | WP-004 | G0.2 |
| Lock file | `third_party/yosys-0.71.lock` | `third_party/minisat-2.2.1.lock` |
| Build record | `third_party/yosys-0.71.md` | `third_party/minisat-2.2.1.md` |

Two provenance points belong in the record because a reviewer will ask:

- the Yosys archive is built from merge commit `5628c13240f670b97aaaca3d47940c4afb8ff572`,
  whose tree `dfda54af5d9bb47de818337d24e0f770c9456a29` equals the tree of the
  release commit. The tag object, the commit and the tree are all recorded, so
  the tree is the identity even though the archive wraps a merge commit;
- the MiniSat archive is the Debian/Ubuntu `minisat2` orig tarball, not an
  upstream GitHub asset, because upstream publishes no 2.2.1 tag. The verified
  archive hash is therefore the authoritative pin for that release, and Debian's
  own patches are in a separate `debian.tar.xz` that this pin does not use.

### 2. Frozen build inputs

A pin includes the arguments the build used, not only the source. Both are fixed
in the lock file and must not drift:

- Yosys `cmake` arguments:
  `-DCMAKE_BUILD_TYPE=Release -DYOSYS_WITHOUT_ABC=ON -DYOSYS_WITHOUT_TCL=ON -DYOSYS_WITHOUT_READLINE=ON -DYOSYS_WITHOUT_EDITLINE=ON -DYOSYS_WITHOUT_LIBFFI=ON -DYOSYS_WITHOUT_SLANG=ON -DYOSYS_WITHOUT_ZLIB=ON -DYOSYS_ENABLE_UNIT_TESTS=OFF`
- MiniSat `make` arguments:
  `r CXXFLAGS=-fpermissive`

The Yosys set is a scope decision as much as a build one: WP-004 elaborates and
writes JSON and does not synthesize, so ABC, Tcl, readline, libffi, Slang and
zlib are left out of the pin. Those components are still in the archive and stay
in the license analysis in section 3. The MiniSat flag restores the historical
compiler behavior that GCC 13 rejects.

Neither binary is linked into `gmax`. Yosys is invoked as a subprocess, per
ADR-002's subprocess boundary, and MiniSat is a test-only subprocess reached
through `GMAX_MINISAT`.

### 3. License position — TBD-11

The component view the answers rest on. Each "in this build" cell was read from
the pinned build in the developer cache, not from upstream's defaults. The link
rule passes `--whole-archive CMakeFiles/yosys.dir/objects.a`, so every object in
that archive is in `yosys.exe`; `linkLibs.rsp`, the object files under the build
tree, and the symbol strings left in `yosys.exe` were read with it:

| Component | In the archive | In this build | License |
|---|---|---|---|
| Yosys core | yes | yes — invoked as a subprocess | ISC (`third_party/licenses/Yosys-ISC.txt`) |
| `libs/ezsat` | yes | yes — `ezsat.cc.obj` is in the link set and `ezSAT` symbols are in `yosys.exe` | Yosys-authored, no separate notice file |
| `libs/subcircuit` | yes | yes — `subcircuit.cc.obj` is in the link set and `SubCircuit` symbols are in `yosys.exe` | Yosys-authored, no separate notice file |
| ABC | yes, under `abc/` | no — `-DYOSYS_WITHOUT_ABC=ON`, and the only ABC-named objects built are Yosys's own `abc9` wrappers | permissive UC Berkeley text in `abc/copyright.txt` |
| Slang | yes, under `libs/slang` | no — `-DYOSYS_WITHOUT_SLANG=ON` | MIT (`libs/slang/LICENSE`) |
| SymFPU | yes, under `libs/symfpu` | yes — `passes/cmds/symfpu.cc` includes its headers and `symfpu.cc.obj` is in the link set | dual GPL-3.0/BSD-3-Clause (`LICENSE`, `LICENSE-BSD`, `LICENSE-GPL3`) |
| bundled `libs/minisat` | yes | yes — `Solver.cc.obj`, `SimpSolver.cc.obj`, `System.cc.obj` and `Options.cc.obj` are in the link set | MIT |
| fmt | yes, under `libs/fmt` | yes — `libfmt.a` is on the link line | MIT (`libs/fmt/LICENSE`) |
| MiniSat 2.2.1 (its own pin) | own archive | no — test subprocess only, through `GMAX_MINISAT` | MIT (`third_party/licenses/MiniSat-MIT.txt`) |

This is not the whole bundle. `third_party/yosys-0.71.md` lists the rest — json11,
bigint, sha1 and the techlibs — and the TBD-11 memo should work from that list,
not from this table.

Two rows correct what the pin document says, and both corrections change the
legal answer:

- **ABC's license is not the MIT text.** ABC ships `abc/copyright.txt`, a
  permissive UC Berkeley notice: permission is granted "without written
  agreement and without license or royalty fees", provided the copyright notice
  and the two following paragraphs appear in all copies. `yosys-0.71.md` calls it
  "MIT-style"; the freeze change set should quote the file, not the nickname, and
  TBD-11 should confirm the two paragraphs are reproduced wherever they must be.
- **SymFPU is linked in this build.** The pin document says SymFPU is "not linked
  by this pin, so no GPL election is needed". The build shows otherwise: Yosys
  compiles `passes/cmds/symfpu.cc` against `libs/symfpu`, and that object is in
  the link set. The election under the dual GPL-3.0/BSD-3-Clause license is
  therefore live, and section 5 asks it that way.

What this ADR does **not** do is answer the legal questions. They are TBD-11 and
stay open; section 5 lists them with the owner who must answer each. Until they
are answered this section records engineering's reading and nothing more.

### 4. Changing a pin is a new decision, not an edit

A field of either `.lock` file — version, tag, commit, archive URL, hash, size,
license, build arguments — is part of this record. Changing one is not a
maintenance edit:

- any change to a `.lock` field needs an amendment to this ADR, or a successor
  ADR, in the same change set as the `.lock` edit;
- the `third_party/README.md` rule that a `.lock` change must touch the ADR is
  the enforcement, and a reviewer rejects a lock-only change;
- adding a third pin is a new ADR section here, not a new file, so one document
  answers "what is frozen" for the whole tree;
- a withdrawn upstream asset does not change the pin. The hash stays, the build
  fails loudly, and an internal mirror with its own recorded hash replaces the
  URL under the same rule.

### 5. Open items

This section is the whole reason the ADR is a draft. Each row is a decision that
an owner must make and record before the freeze change set lands.

| Item | Question this ADR leaves open | Owner | Effect when answered |
|---|---|---|---|
| `TBD-09` | Is the build branch — pin and build upstream Yosys 0.71 and MiniSat 2.2.1 — recorded as the answer to build vs buy, so WP-001's dependency row closes? | Executive + DFT lead | A buy decision leaves only the WP-001..WP-010 subset standing and voids these pins |
| `TBD-11` | Is internal use of both pins approved, with attribution? | Legal | If no, the pins cannot be frozen and WP-001's row stays open |
| `TBD-11` | What notice package applies if `gmax` or its evidence leaves the company? | Legal | Distribution stays a separate gate; internal use can still be frozen |
| `TBD-11` | Are `libs/ezsat` and `libs/subcircuit` covered by the Yosys ISC notice? | Legal | Either cleared here or carried as an open item before distribution |
| `TBD-11` | Which side of SymFPU's dual GPL-3.0/BSD-3-Clause applies, given that this build compiles and links `passes/cmds/symfpu.cc`? | Legal | An election is needed for this build, not only before distribution; the BSD-3-Clause side is the likely one |
| `TBD-11` | Is an internal mirror of both archives kept, with its hash recorded beside the upstream one? | Legal + IT | Protects the pin if an upstream asset is withdrawn |

The approval date and the approver names are also open: this row cannot be
filled until `TBD-09` and `TBD-11` close.

| Approval | Value |
|---|---|
| Approved by | `TBD-09` owner, `TBD-11` owner |
| Approval date | open |
| Scope | internal use, subprocess only; distribution per the `TBD-11` answer |

When every row above is answered, this document moves from **Draft** to
**Accepted**, gains the date, the seven "not frozen" statements named in the
proposal change to point here, and the two bootstrap warning lines are deleted in
the same change set. Answering the TBDs without that text change would leave the
tree telling a reader the opposite of this record.

## Consequences

- A reader can answer "what is pinned, at which hash, with which build arguments"
  from one document instead of three, and can see which decisions are still open.
- The freeze is one change set, not two: the record and the seven text changes
  land together, so no commit claims a frozen dependency before the record exists.
- The pins stay out of git and out of the build, so a fresh checkout still builds
  and tests without a cache; the G0.2 gate keeps bootstrapping its own caches.
- Cost while `TBD-09` and `TBD-11` are open: two documents now describe the same
  unresolved state (this ADR and the proposal), and this one must not drift from
  the lock files. Section 1 is copied from them, so a lock change without an ADR
  edit is a defect in both.
- Risk if the freeze lands but the legal answers change: the ADR is amended under
  section 4 rather than the pins being silently re-pointed.

## Checks

- `check-doc-drift.py` passes on the tree, with `main`'s plan hash unchanged: this
  change touches no plan, architecture or protocol document.
- Every value in section 1 matches its lock file. A script that compares the two
  would be a later, cheap guard; the proposal lists it as optional.
- `tools/check-yosys.sh` and `tools/check-minisat.sh` still pass with the pins
  built from the recorded archives, which proves the hashes and arguments are the
  ones in use.
- No file outside `docs/` changes, so no CI job's behaviour moves.

## References

- `docs/specs/third-party-freeze-change-proposal.md`, sections 2 to 5 — the seven
  statements that say the opposite today and the change set that removes them.
- `third_party/README.md` — the four rules a pin must meet, and the sequencing of
  `TBD-09` before `TBD-11`.
- `third_party/yosys-0.71.md`, `third_party/minisat-2.2.1.md` — the build records
  the values in section 1 come from.
- `third_party/yosys-0.71.lock`, `third_party/minisat-2.2.1.lock` — the
  machine-readable copy of section 1 and section 2.
- `docs/adr/ADR-009-sat-integration.md` — the SAT integration record, whose
  unfrozen-pin statements this ADR supplies the missing record for.
- `dft-atpg-platform-architecture-grx930-g100.md`, 19.5.
- `dft-atpg-implementation-plan.md`, WP-001, and section 13's `TBD-09` and
  `TBD-11` rows.
