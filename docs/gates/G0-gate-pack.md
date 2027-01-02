# G0 gate pack — Foundation (M2)

- Status: **SIGNED — GO-WITH-WAIVERS (W1, W2), 2026-11-24.** G0 is not recorded
  as met without waivers; WP-101 remains unauthorized until its intake
  conditions are met.
- Phase: P0, gate G0 (plan section 10).
- Reviewed commit: `2649fe8cf81b574fa1f3c8f5bb30c7c84d0c2dc8`.
- Plan: v0.9, `sha256:7862006e8ff8a3a54218a37c2f990e749cc8674da09ef9c74d1d83c746b06bef`.
- Review date: 2026-11-24.
- Chair: DFT lead (Gridworkz, single operator; signature below).

Evidence is pinned to the reviewed commit. A later commit reopens the pack: the
test hashes and the CI run identity below no longer describe it.

> **Note, 2026-11-25 — the pins above are the signed baseline, not the current
> documents.** Plan v0.9 (`7862006e8ff8a3a54218a37c2f990e749cc8674da09ef9c74d1d83c746b06bef`)
> and architecture blob `d9ae07254b87e5b3b5e2b41672613ac8fee340c9` identify the
> revisions this pack was reviewed and signed against. Plan v0.10
> (`sha256:1c86d3f7c89f7da257b2251410740ea9cfd908e94e06dfd1baeac09369f7fc51`) and
> architecture blob `5aaa25e4bd010aea5e2ff4f7ce084e46401f9b8b` supersede them.
> That revision changed no scope, package, gate, effort or capacity figure; it
> re-worded TBD-10 (the G100 bring-up block) as a WP-111/G1 input instead of a
> WP-101-stage condition. The decision, waivers, criterion table and evidence
> hashes in this pack are unchanged and remain the signed G0 record: this note
> adds a pointer and rewrites nothing. Because the note changes the pack's
> bytes, `cc37d5792533389cb25f7529f7efc3db5b06eb1c0300d130dcbc5a2dee2f73e3` is
> the hash of the pack at `3942c65`, the revision the signatures cover, and
> will not match a later checkout.

> **Note, 2026-11-29 — evidence re-pinned to the WP-104 slice 3 tree
> (`287a676`).** Six pinned sources moved between the signed baseline and this
> tree; the rest still hash as recorded. The report generators (`report.h`,
> `report.cpp`, `commands.cpp`) gained the constraints block, the capture
> object and the derived scan-map identity, so `coverage.json` is now schema
> `gmax-coverage-4` and `manifest.json` `gmax-run-manifest-4` (both were `-1`
> at the baseline); `tests/process/iscas85.cmake` asserts that shape and the
> `masked` counters, `tests/CMakeLists.txt` registers the SDC, capture and
> scan-model tests, and `ci.yml` uploads the `g0-evidence` artifact and runs the
> SDC attachment test.
>
> **No coverage number moved.** A fresh local gate run at `287a676`, with the
> pinned Yosys 0.71 and MiniSat 2.2.1, passes G0.1, G0.2, G0.3 and G0.7 and
> reproduces the flow identities exactly: c432 `413dd789` / `424032e8`, raw
> 700, collapsed 484, detected 479, untestable 5, testable 479/479; c499
> `bebace97` / `6796ff49`, 574/574. Diffing the re-produced coverage files
> against the baseline ones leaves the per-fault records, the coverage blocks
> and the budget identical, the counts identical apart from the added
> `masked`/`raw_masked` zeros, and the new `constraints` object reporting
> `absent`. That is what a derived scan map on a design with no `ScanCell`
> should do: c432's manifest records
> `inputs.scan_map = {"hash":"a58a9e25", …, "derived":true}` and grades the
> same 479 faults. Only the generated-file hashes below moved, and only for
> that added report shape; `sat_smoke.json` is byte-identical to its earlier
> pin.
>
> The decision, waivers, criterion table and signatures are unchanged; only
> hashes moved. The reviewed commit, plan and architecture pins stay the signed
> baseline (the plan is now v0.11, `sha256:142cf76c…`). This note changes the
> pack's bytes, so the `cc37d579…` hash above still identifies the pack at
> `3942c65` only.

> **Note, 2026-11-29 — source re-pin for the WP-104 slice 4 tree (`b00111e`).**
> Two of the sixteen pinned sources moved; the other fourteen and all nine
> artifacts still hash as recorded. `src/shell/commands.cpp` (`c8b27e94` →
> `ae9260f8`) gained the `--scan-map` option, the map read and validation ahead
> of the refusal block, and the map-aware `find_capture_refusals` call;
> `tests/CMakeLists.txt` (`200179f9` → `1c166518`) registers
> `cli.capture-refusal-unstitched`. No report generator, criterion test or ADR
> changed.
>
> **No coverage or pattern identity moved.** The gate run at this tree, with the
> pinned Yosys 0.71 and MiniSat 2.2.1 and `GMAX_REPORTS_DIR` at `reports/g0`,
> passes G0.1, G0.2, G0.3 and G0.7 and reproduces all nine artifacts
> byte-identically, so they carry the same hashes as the slice 3 table. The flow
> identities are unchanged: c432 `413dd789` / `424032e8`, raw 700, collapsed
> 484, detected 479, untestable 5, testable 479/479; c499 `bebace97` /
> `6796ff49`, 574/574. That is what the slice should do: condition 2 consults a
> map only when `--scan-map` names one, and a derived map on a design with no
> `ScanCell` still takes the counts overload, so the graded faults cannot differ.
> The new overload and reader are exercised by `cli.capture-refusal-unstitched`
> and its unit cases instead.
>
> The G0.5 evidence cell in section 1 keeps its signed `c8b27e94` pin for
> `commands.cpp`; section 2 is the current-tree record. The decision, waivers,
> criterion table and signatures are unchanged. This note changes the pack's
> bytes, so the `cc37d579…` hash above still identifies the pack at `3942c65`
> only.

> **Note, 2026-12-31 — evidence re-pinned to the WP-105 slice 1 tree.**
> `run_atpg` now records a pattern for every detected fault, with or without a
> capture mask. `patterns.json` is schema `gmax-patterns-2` (each pattern
> carries `covers`), `manifest.json` is `gmax-run-manifest-5` (the `patterns`
> object carries `frames` beside `count` and `hash`), and the run summary prints
> `patterns:` and `frames:` on every run. The pinned sources that moved are
> `src/core/report/report.cpp`, `src/core/report/report.h`,
> `src/shell/commands.cpp`, `tests/CMakeLists.txt`, `tests/process/iscas85.cmake`
> and `tests/process/threads.cmake`; `tests/process/pattern_unmasked.cmake` is
> added to section 2. No coverage number moved: c432 stays 479/5 and c499
> 574/574, and both coverage files are byte-identical. The c432, c499 and
> thread manifests moved with the schema-5 shape, and a `patterns.json` is now
> preserved for each design and each thread count. The G0.3 pattern-hash leg is
> now exercised: `threads.cmake` compares `patterns.json` byte for byte across
> 1 and 4 threads. W1 is not withdrawn; G1.6 still owns the requirement.
> `sat_smoke.json` was re-produced on this machine; its local evidence hash
> moved by line endings only.
>
> The decision, waivers, criterion table and signatures are unchanged; only
> hashes moved. This note changes the pack's bytes, so the `cc37d579…` hash
> above still identifies the pack at `3942c65` only.

> **Note, 2026-12-31 — evidence re-pinned to the WP-105 slice 2 tree.**
> `run_atpg` now runs the greedy merge pass after the grading workers join:
> `src/core/pattern/compact.h` and `compact.cpp` add the X-neutral compatibility
> predicate, the re-graded merge and the scalar evaluator, and `commands.cpp`
> prints `merged: X refused: Y` on stdout. No schema moved. **Coverage did not
> move**: c432 stays 479/5 and c499 574/574, and both coverage files are
> byte-identical. Pattern identities moved as the package expects: on this
> machine c432's `patterns.json` falls from 479 to 128 patterns and c499's from
> 574 to 145, with every merged pattern re-graded against its whole covered set;
> the c432, c499 and thread manifests and pattern reports carry the new hashes
> below, and `threads.cmake` still shows 1-vs-4 patterns byte-identical. The
> pinned sources that moved are `src/shell/commands.cpp`,
> `tests/CMakeLists.txt` and `tests/process/pattern_unmasked.cmake` (the slice 1
> fixture's three detections now merge to one pattern); `src/core/pattern/compact.h`
> and `compact.cpp` are added, and `tests/process/compact_static.cmake` is the new
> slice 2 process test. `sat_smoke.json` was not re-produced by this slice and
> keeps its slice 1 hash.
>
> The decision, waivers, criterion table and signatures are unchanged; only
> hashes moved. This note changes the pack's bytes, so the `cc37d579…` hash
> above still identifies the pack at `3942c65` only.

> **Note, 2027-01-01 — evidence re-pinned to the WP-105 slice 3 tree.**
> `run_atpg` now runs the dynamic absorb pass after the merge: `compact.{h,cpp}`
> add `absorb` (a constrained `run_podem` call under the pattern's fixed values,
> value folding and a re-grade of the whole covered set) and `absorb_patterns`
> (per-pattern objective cap, wall-clock cap, and dropping redundant patterns),
> and `commands.cpp` prints `absorbed: Z` on stdout. No schema moved and no engine
> entry point was added. **Coverage did not move**: c432 stays 479/5 and c499
> 574/574, and both coverage files are byte-identical. Pattern identities moved
> again: c432's `patterns.json` falls from 128 to 85 patterns (eligible run:
> 127 faults absorbed; before-absorb 128 patterns in 22.3 s, after-absorb 85
> patterns in 25.4 s on this machine, and the wall-clock cap did not cut the pass
> because two runs wrote the same pattern bytes), and c499's falls from 145 to
> 120 patterns. `threads.cmake` still shows 1-vs-4 patterns byte-identical. The
> pinned sources that moved are `src/core/pattern/compact.h`, `compact.cpp`,
> `src/shell/commands.cpp` and `tests/CMakeLists.txt`;
> `tests/process/compact_dynamic.cmake` is the new slice 3 process test.
> `sat_smoke.json` was not re-produced by this slice and keeps its slice 1 hash.
>
> The decision, waivers, criterion table and signatures are unchanged; only
> hashes moved. This note changes the pack's bytes, so the `cc37d579…` hash
> above still identifies the pack at `3942c65` only.

> **Note, 2027-01-01 — WP-105 close-out; plan revision v0.14 recorded.**
> The sketch's close-out carried one plan revision for the WP-105 row: v0.14
> corrects the deliverables to "dynamic compaction objectives, greedy static
> merge, re-grade after every merge or absorb" and moves the X-fill clause to
> WP-207 and WP-202/WP-203, as the sketch's section 5.1 committed. Plan v0.14
> hashes to `sha256:ef3ab3b9a292a0a79f85f4ed4f1630f6658ed8490ccfe0f1ecb9f0adca5a6040`.
> No scope, package, gate, effort or capacity figure changed, and no artifact
> hash moved from the slice 3 pin. The signed baseline pins and decisions stay
> as they are; the sketch itself is promoted to
> `docs/specs/WP-105-compaction-v1.md` with an as-built section.

> **Note, 2027-01-01 — source re-pin for the WP-106 slice 1 tree (`b111914`).**
> Slice 1 moves the compaction seed seam onto a capture-frame view and makes IR
> annotations cover every `Pattern::covers` fault. Three pinned sources moved:
> `src/core/pattern/compact.h` (`d1ae2c09` → `d41819ba`), `compact.cpp`
> (`3e0d6a6b` → `23c701c6`) and `src/shell/commands.cpp` (`cf192241` →
> `ef1c00df`). `ir_build.{h,cpp}` take the collapsed fault list and annotate
> every covered id, and `commands.cpp` builds the frame view from the last graded
> capture `ScanFrame`. No report generator, criterion test, manifest schema or
> pattern schema changed.
>
> **No coverage or pattern identity moved.** A fresh local gate run at this tree,
> with the pinned Yosys 0.71 and `GMAX_REPORTS_DIR` at `reports/g0`, passes G0.1,
> G0.2, G0.3 and G0.7 and reproduces all thirteen artifacts byte-identically, so
> they carry the same hashes as the slice 3 table: c432 85 patterns, c499 120
> patterns, c432 coverage 479/5 and c499 574/574. `sat_smoke.json` keeps its
> slice 1 hash.
>
> The decision, waivers, criterion table and signatures are unchanged; only
> source hashes moved. This note changes the pack's bytes, so the `cc37d579…` hash
> above still identifies the pack at `3942c65` only.

> **Note, 2027-01-01 — source re-pin for the WP-106 slice 3 CI job.**
> `.github/workflows/ci.yml` (`6bb119f6` → `aec7a25c`) gains an eleventh job,
> `clang libFuzzer` (`fuzz`), which configures with clang and
> `-DGMAX_BUILD_FUZZERS=ON`, builds `fuzz_stil`, `fuzz_liberty` and
> `fuzz_yosys`, and runs `fuzz.stil`, `fuzz.liberty` and `fuzz.yosys` on every
> push to `main` and every pull request. No report generator, criterion test,
> artifact hash or schema moved, so the section 2 artifacts and the G0.1–G0.7
> evidence stay as recorded. The G0.4 row keeps its signed ten-job snapshot and
> the branch-protection snapshot; the new job is not yet a required context in
> `docs/gates/G0-branch-protection.json`.

> The decision, waivers, criterion table and signatures are unchanged; only
> the `ci.yml` source hash moved. This note changes the pack's bytes, so the
> `cc37d579…` hash above still identifies the pack at `3942c65` only.

> **Note, 2027-01-01 — plan revision v0.15 recorded for the WP-501–WP-506 boundary-scan status.**
> Plan v0.15 marks the G5.1 and G5.2 gate text as not met where the work is
> open: WP-501 netlist insertion is not done and the G5.1 functional-mode
> bypass equivalence proof is not done. The rows list only the implemented
> checks and name the remaining legs (independent BSDL validator, BSD
> Compiler comparison, real board model). Plan v0.15 hashes to
> `sha256:44955ce63ff9d2d16edb6206c41d5b8dd194ec61affbe0c4d1fd966229d4c743`. No scope, package, gate criterion, effort or
> capacity figure changed; the signed baseline stays v0.9 and the decision,
> waivers, criterion table and signatures are unchanged. This note changes
> the pack's bytes, so the `cc37d579…` hash above still identifies the pack
> at `3942c65` only.

> **Note, 2027-01-01 — plan revision v0.16 recorded for the WP-501 netlist insertion plan and G5.1 limits.**
> Plan v0.16 points the G5.1 gate text at the concrete WP-501 netlist insertion
> plan and the limits that keep G5.1 open, recorded in
> `docs/specs/WP-501-506-boundary-scan.md` section 11. WP-501 netlist insertion
> and the functional-mode bypass equivalence proof remain not done, so G5.1
> stays not met. Plan v0.16 hashes to
> `sha256:75707d49e2abe7e0507f8f85e9ce4bb837498528a07979a096b4a50799d43e53`. No scope, package, gate criterion, effort or
> capacity figure changed; the signed baseline stays v0.9 and the decision,
> waivers, criterion table and signatures are unchanged. This note changes
> the pack's bytes, so the `cc37d579…` hash above still identifies the pack
> at `3942c65` only.

> **Note, 2027-01-01 — plan revision v0.17 recorded for the WP-501 netlist insertion implementation.**
> Plan v0.17 records the WP-501 netlist insertion implementation on fixtures:
> `BoundaryCell` gate type and record, the additive `.dfdb` minor 1.8 boundary
> section, `insert_bsr_netlist` and `insert_bscan_netlist`, with unit and CLI
> tests. TAP netlist insertion, the functional-mode bypass equivalence proof
> and TBD-13 remain open, so G5.1 stays not met. Plan v0.17 hashes to
> `sha256:06779643af8908183b741313c5a15110bb8f9cf3e6c9767636a9f0f0c839b725`. No scope, package, gate criterion, effort or
> capacity figure changed; the signed baseline stays v0.9 and the decision,
> waivers, criterion table and signatures are unchanged. This note changes
> the pack's bytes, so the `cc37d579…` hash above still identifies the pack
> at `3942c65` only.

> **Note, 2027-01-01 — plan revision v0.21 records the `bscan-insertion` check.**
> Plan v0.21 adds the `bscan-insertion` check to `verify_bscan`. It runs the
> insertion pass, replays the generated EXTEST and SAMPLE/PRELOAD vectors on
> the inserted netlist through the TAP, and compares captured compare bits and
> shifted-in drive bits. The check does not claim functional-mode bypass
> equivalence; that proof stays open until `bscan_shift`, control cells and
> the TAP are covered. TBD-13 remains open, so G5.1 stays not met. Plan v0.21
> hashes to `sha256:ccd3653efd77632528b87777c9ea750c43876bfb2aa001974d4b710594372c04`. No scope, package, gate criterion,
> effort or capacity figure changed; the signed baseline stays v0.9 and the
> decision, waivers, criterion table and signatures are unchanged. This note
> changes the pack's bytes, so the `cc37d579…` hash above still identifies
> the pack at `3942c65` only.

> **Note, 2027-01-01 — plan revision v0.20 records the clocked TAP netlist test and fixes.**
> Plan v0.20 records the clocked gate-level simulation test for the inserted
> TAP netlist against `TapModel` (reset, state transitions, IR
> capture/shift/update and `tdo` selection) and the netlist fixes: IR update
> reset presets IDCODE or BYPASS, capture and update use next-state decode,
> and boundary shift register flops drive the shift chain and
> `bscan_bsr_shift_out`. The functional-mode bypass equivalence proof and
> TBD-13 remain open, so G5.1 stays not met. Plan v0.20 hashes to
> `sha256:868432277001b3435082acaea68d6f298be035492ba628851e227c6ef414bc26`. No scope, package, gate criterion, effort or
> capacity figure changed; the signed baseline stays v0.9 and the decision,
> waivers, criterion table and signatures are unchanged. This note changes
> the pack's bytes, so the `cc37d579…` hash above still identifies the pack
> at `3942c65` only.

> **Note, 2027-01-01 — plan revision v0.19 corrected the bypass status wording.**
> Plan v0.19 records that the `bscan_insert` unit test checks only the
> zero-test-mode path on the fixture. It does not prove that `bscan_shift`,
> control cells or the TAP preserve functional behavior. The G5.1
> functional-mode bypass equivalence proof remains open, so G5.1 stays not
> met. Plan v0.19 hashes to `sha256:3201f239f3712c96e746d8073bc8a98da745b33f23a32b52e5e8e3bc62902b66`. No scope, package, gate
> criterion, effort or capacity figure changed; the signed baseline stays
> v0.9 and the decision, waivers, criterion table and signatures are
> unchanged. This note changes the pack's bytes, so the `cc37d579…` hash
> above still identifies the pack at `3942c65` only.

> **Note, 2027-01-01 — plan revision v0.18 recorded for the WP-502 TAP netlist insertion implementation.**
> Plan v0.18 records the WP-502 TAP controller and instruction register netlist
> insertion on fixtures: TAP state and instruction-register flops, instruction
> decode driving the boundary test-mode nets, BYPASS and IDCODE registers, the
> TAP `tdo` mux and structural unit and CLI tests. The functional-mode bypass
> equivalence proof, clocked gate-level simulation of the inserted TAP and
> TBD-13 remain open, so G5.1 stays not met. Plan v0.18 hashes to
> `sha256:3871b762ae89c0843d3bb67dcb6a3b4fad343af2b496aab4b24869c4a161434d`. No scope, package, gate criterion, effort or
> capacity figure changed; the signed baseline stays v0.9 and the decision,
> waivers, criterion table and signatures are unchanged. This note changes
> the pack's bytes, so the `cc37d579…` hash above still identifies the pack
> at `3942c65` only.

> **Note, 2027-01-01 — required-check snapshot re-pin for the WP-106 slice 3 CI job.**
> `docs/gates/G0-branch-protection.json` (`c5525d0c` → `abc0e0c5`) now lists
> the `clang libFuzzer` job as an eleventh required context on `main`, with
> `app_id` 15368 (GitHub Actions), so the branch-protection snapshot matches the
> eleven-job `ci.yml` (`aec7a25c`). This supersedes the sentence in the note
> above that called the new job "not yet a required context". The G0.4 row keeps
> its signed ten-job snapshot and the decision, waivers, criterion table and
> signatures are unchanged; only the snapshot hash moved. This note changes the
> pack's bytes, so the `cc37d579…` hash above still identifies the pack at
> `3942c65` only.

## 1. Gate criterion table

| # | Criterion | Threshold | Status | Evidence | Hash / run |
|---|---|---|---|---|---|
| G0.1 | c432 and c499 end-to-end from CLI | 100% of testable faults on both | **Met** | `tests/process/iscas85.cmake`; CI step "run G0.1 ISCAS'85 coverage gate" | test `sha256:f820c0c0…`; run `45454925112` at `1c4572d`, job `138661665180`; `cli.iscas85` passed |
| G0.2 | SAT smoke | ≥1 SAT and ≥1 UNSAT on c432; MiniSat agrees | **Met** | `tests/process/sat_smoke.cmake`, `sat_smoke.py`; `cross_check` (Yosys 0.71) and `minisat_check` (2.2.1) | test `sha256:f9b07fab…`, `sha256:6a85ea4f…`; same run, step "run G0.2 SAT smoke gate", success |
| G0.3 | Determinism | 1-thread and N-thread pattern/coverage hashes identical | **Waived — coverage leg met, pattern leg deferred** (W1) | `tests/process/threads.cmake`: 1 vs 4 workers, byte-identical `coverage.json`, manifests differ only `options.threads` | test `sha256:91a5b26c…`; same run, step "run G0.3 thread determinism gate", success |
| G0.4 | Commit gate | Debug/release, unit tests, sanitizer smoke, format/lint block a merge | **Met** | `.github/workflows/ci.yml` runs all ten jobs on push to `main` and once per pull-request head; `main` branch protection requires every one, strict and enforced for admins (verified 2026-11-24); PR #1 reported `blocked` then `clean`; PR #3 produced one suite; red run `45326575526`, green run `45436627671` | config `sha256:6bb119f6…`; protection snapshot `docs/gates/G0-branch-protection.json` `sha256:c5525d0c…` (`protected: true`, 10 contexts, `enforce_admins: true`) |
| G0.5 | Reproducibility | Every run emits a complete manifest | **Waived — ATPG-run scope** (W2) | `run_atpg` writes `manifest.json`; `cli.iscas85` asserts schema, netlist/fault/coverage/stage hashes and byte-identical repeat | `src/core/report/report.cpp` `sha256:c9852f12…`; `report.h` `sha256:cf393445…`; `src/shell/commands.cpp` `sha256:c8b27e94…` |
| G0.6 | ADRs | 009–011 accepted | **Met** | `docs/adr/ADR-009-sat-integration.md`, `ADR-010-pattern-ir.md`, `ADR-011-deterministic-threading.md`, all `Accepted` | `sha256:9c15584c…`, `sha256:a97521ab…`, `sha256:57e5549e…` |
| G0.7 | Simulation agreement | 64-lane matches scalar on every net of c432 | **Met** | `tests/differential/fault_diff.cpp`, `tests/process/fault_diff.cmake`; 350 nets, 700 raw faults, 256 patterns, **691 detected**, detection and first-pattern agreement | `sha256:e71178b0…`, `sha256:8dfe0c03…`; same run, step "run G0.7 fault-simulation differential gate", success |

The pinned-tool job (`G0 pinned-tool gates`, job `138661665180`) ran all four
G0.1/G0.2/G0.3/G0.7 steps successfully on the reviewed commit. Its Yosys is the
pinned 0.71 build and its MiniSat is the pinned 2.2.1 build.

## 2. Evidence artifacts, by path and hash

Tracked evidence sources current for the WP-106 slice 1 tree (re-pinned
2027-01-01; the signed baseline remains `2649fe8`, and the plan row keeps its
signed v0.9 pin by design):

| Path | SHA-256 |
|---|---|
| `.github/workflows/ci.yml` | `aec7a25c695c3c705af4348a6ca0396c45d9739701a6d8772193e8672b095d01` |
| `docs/gates/G0-branch-protection.json` | `abc0e0c5cd0819bedfc86387a902c28c84fd04630db4fe253430671874102e0b` |
| `tests/process/iscas85.cmake` | `8da980d51a5e1b306a0f705a990797db69fdc9f6ad495e57c4d83380baf98768` |
| `tests/process/pattern_unmasked.cmake` | `a2923a0462e02801da1214b9d82fb0eaa82d4bd86e4b9063d897e662c8dac9e0` |
| `tests/process/compact_static.cmake` | `af36d4b767aeb52b1ce7bf4fae9785ec3b3d27c46ded4328b695f022cb688b6b` |
| `tests/process/compact_dynamic.cmake` | `fb8c7f596b84e4926f415a1d8d69661693818039956550f2e657e6d46e6aa774` |
| `tests/process/sat_smoke.cmake` | `f9b07fab44c2d51350ebebaad106ce61be8939c4a718e47afedb67c7cae97d3b` |
| `tests/process/sat_smoke.py` | `6a85ea4fde3021d5803bfa8143455f4d77f9bdadde4c1f1fbcf6383a1040320a` |
| `tests/process/threads.cmake` | `2f2e3aa817c10a6fe2225dccad66f80066c47b494ee689851671cc76465bae40` |
| `tests/process/fault_diff.cmake` | `8dfe0c03e49cfc9ec2c939dac484ef4d7ba5e5ad66950f5b787f869578df799d` |
| `tests/differential/fault_diff.cpp` | `e71178b0308c2b74889e0c98d6ed43d6631de81ce77578faaa491f107bca3100` |
| `tests/CMakeLists.txt` | `beadfdd4443899e0899a21ccab3e5f24f9e0f796c0760060f680e774e30a0258` |
| `src/core/pattern/compact.h` | `d41819ba7e9d20fbc4b0c8c8716468d230084c727974a32ba16ca3d8cc49b056` |
| `src/core/pattern/compact.cpp` | `23c701c65ec5435fb355df21425e6392e9edfebc9ba2f9c726ca7c87142c1ed0` |
| `src/core/report/report.cpp` | `874abe68b803800b150818ad4be9965e61d96cd5831cee1544a0c75b8f8fe300` |
| `src/core/report/report.h` | `3b88b0fe3b3961aeff1d531f4b45542c82aeff71c88bca85e1a329f7146c1014` |
| `src/shell/commands.cpp` | `ef1c00df9ce7a3ddf3a75959473c5f7ab795e2b37bec4b2e5cd1b5b1c900aa61` |
| `docs/adr/ADR-009-sat-integration.md` | `9c15584c361586de8e9205421ea696ffd9281a741d52a640ce55e5c0d8437b9a` |
| `docs/adr/ADR-010-pattern-ir.md` | `a97521ab3ac649f56538f6ccd69f0319af715fd9d9da0d40afd35fe5317f7938` |
| `docs/adr/ADR-011-deterministic-threading.md` | `57e5549e2d4dea01f06de1351cef3b9211b5175f791ef78418860f22b8c940fc` |
| `dft-atpg-implementation-plan.md` | `7862006e8ff8a3a54218a37c2f990e749cc8674da09ef9c74d1d83c746b06bef` (v0.9, the signed baseline; v0.21 is `ccd3653e…`) |

Flow content identities (stable across checkout paths after the Yosys
source-name normalization):

| Check | Netlist hash | Fault-list hash | Result |
|---|---|---|---|
| c432 end-to-end | `413dd789` | `424032e8` | raw 700, collapsed 484, detected 479, untestable 5, aborted 0; testable 479/479 (100%) |
| c499 end-to-end | `bebace97` | `6796ff49` | raw 574, collapsed 574, detected 574, untestable 0, aborted 0; testable 574/574 (100%) |
| G0.3 c432 1 vs 4 threads | `413dd789` | `424032e8` | `coverage.json` and `patterns.json` byte-identical; manifests equal except `options.threads` 1 vs 4 |
| G0.7 c432 differential | `413dd789` | raw list (700) | 700 faults, 256 patterns, 691 detected, zero disagreements |

As of `a15b347`, the process tests preserve their reports under
`GMAX_REPORTS_DIR` before deleting their work directories. The default is
`${CMAKE_BINARY_DIR}/reports/g0`, inside the build tree, so a test run never
writes generated files into the checkout; the `G0 pinned-tool gates` job sets it
to `${GITHUB_WORKSPACE}/reports/g0` explicitly, so the artifact paths below stay
stable. The tree is generated and ignored by git. These artifacts were re-produced by
the local gate run on 2027-01-01 at the WP-106 slice 1 tree, with the pinned
Yosys 0.71 and `GMAX_REPORTS_DIR` at the gate path `reports/g0`; the full
`ctest` matrix passed (74/74). All thirteen artifacts are byte-identical to the
slice 3 pin (c432 85 patterns, c499 120 patterns), and `sat_smoke.json` keeps
its slice 1 hash. The manifests embed this machine's
work-directory paths, so their hashes are local evidence identities, as before,
not CI identities.

| Artifact path | SHA-256 |
|---|---|
| `reports/g0/iscas85/c432/coverage.json` | `e88f7dd496501f201bd51bcf5e53f35298be4fb0bba349746339453314ad9054` |
| `reports/g0/iscas85/c432/manifest.json` | `2570490a73515407f2aa55a8b59f81af0619b2381fc572443ba08306859c8aac` |
| `reports/g0/iscas85/c432/patterns.json` | `7f65a5bb9bc8b9c48b5b3c614ae5109fc7cb4d0c00c44ca523a36279d57d4de1` |
| `reports/g0/iscas85/c499/coverage.json` | `e1dc15b0d86eb22650d6eedb8fe77178c87d6098ae82f1846e8f40b90af6d6c9` |
| `reports/g0/iscas85/c499/manifest.json` | `a7f9f4e60848e86593f257eb460ba0cdbebf28ca1aefd285a2ca5f9524d7ccbb` |
| `reports/g0/iscas85/c499/patterns.json` | `6c98438056354de532dc9e1ba514bcaeb33e185abcf330c36d5492a93b281783` |
| `reports/g0/sat_smoke.json` | `725ee839ad8b28c7de97a2f8eabefb70731199b8ab634c2d1771d1cf45899b20` |
| `reports/g0/threads/one/coverage.json` | `e88f7dd496501f201bd51bcf5e53f35298be4fb0bba349746339453314ad9054` |
| `reports/g0/threads/one/manifest.json` | `1f9ab5021048b3da958c32d43e3f0a8897da9806cfc380c2c8b54115e49be6dc` |
| `reports/g0/threads/one/patterns.json` | `7f65a5bb9bc8b9c48b5b3c614ae5109fc7cb4d0c00c44ca523a36279d57d4de1` |
| `reports/g0/threads/four/coverage.json` | `e88f7dd496501f201bd51bcf5e53f35298be4fb0bba349746339453314ad9054` |
| `reports/g0/threads/four/manifest.json` | `723f3be1522862e114a577222ab2906ebe933f3c82eeac4ba0e69fcdc2c6749a` |
| `reports/g0/threads/four/patterns.json` | `7f65a5bb9bc8b9c48b5b3c614ae5109fc7cb4d0c00c44ca523a36279d57d4de1` |

At `2649fe8`, the gate job uploads this tree with `actions/upload-artifact@v4`
as `g0-evidence`. The step uses `if: always()` so a failed gate still yields the
reports it produced, `if-no-files-found: error` so a green gate that retained
nothing fails instead of silently passing, and `overwrite: true` so re-running
the job replaces the earlier attempt's artifact.

The pull-request run at `2649fe8` (`45481612647`) uploaded artifact
`14962375562`: 19,045 bytes, zip digest
`sha256:033c201161260709ee52b6240721e81556d6013ad70b1d480de16a19535298d9`,
expires 2027-02-22. It contains all nine files. The `coverage.json` hashes match
the table; the manifests and `sat_smoke.json` carry environment-specific
absolute paths and tool identities, so their CI hashes differ from the local run.
The table's hashes remain the local evidence identity.

CI evidence identities:

- Pinned-tool gates: run `45454925112`, job `138661665180` — all four steps
  success, including `cli.iscas85`.
- G0.4 red run: `45326575526` on `824d632` (Windows `NOMINMAX` failure).
- G0.4 green run: `45436627671` on `fa90c6b`, all ten jobs success.
- G0.4 pull-request verification: PR #1 was `mergeable_state: blocked` while
  the last macOS check was queued, then `clean` once all 21 check runs passed;
  merged as `645474b`.
- G0.4 trigger policy: push workflows run only on `main`; feature branches are
  validated once by `pull_request`. PR #3 produced one workflow run and 11 check
  runs (ten jobs plus GitGuardian) instead of 21, and merged as `1c4572d`.
- G0.4 enforcement: `main` protected 2026-11-24; required contexts `format`,
  `G0 pinned-tool gates`, `ubuntu-latest Debug`, `ubuntu-latest Release`,
  `windows-latest Debug`, `windows-latest Release`, `macos-latest Debug`,
  `macos-latest Release`, `asan+ubsan`, `offline build`; strict up-to-date
  required; `enforce_admins` enabled; force pushes and deletions disabled.
  Verified by `GET /repos/kubeworkz/gmax/branches/main` (`protected: true`) and
  the protection endpoint (10 contexts). Snapshot:
  `docs/gates/G0-branch-protection.json`.
- Gate run at the prior pin `1c4572d`: `45454925112` concluded **success**; all
  ten jobs passed. The macOS Debug job waited about ten minutes for a runner,
  then completed successfully. The `32e1237` retention change re-ran the three
  evidence tests locally (all passed) and is revalidated by its pull request
  (G0-D03 closed). The `a15b347` reports-path change re-ran the same three tests
  successfully. The `2649fe8` gate change adds the `g0-evidence` upload; this
  change's pull-request run validates it.

## 3. Open defects

| ID | Defect | Severity | Owner | Blocks |
|---|---|---|---|---|
| G0-D04 | TBD-03 scan spec (chains, clocks, SE) is open | High (for WP-101) | DFT | Starting WP-101 |
| G0-D05 | TBD-01/TBD-02 libraries with `test_cell` are absent; the repo carries no Liberty library, only parser fixtures | High (for WP-101 completion) | Design + DFT | Real-library insertion and G1.3 equivalence |

G0-D01 **closed 2026-11-24**: `main` now requires all ten CI checks, with
strict up-to-date and admin enforcement, verified through the branch and
protection APIs. The rule also rejects direct pushes whose commit has no check
runs (`GH006: 10 of 10 required status checks are expected`), so changes land
through pull requests. PR #1 demonstrated the gate: `blocked` while the macOS
checks were queued, `clean` once all 21 check runs passed, then merged.

G0-D02 **closed 2026-11-24**: the process tests now preserve `coverage.json`,
`manifest.json` and `sat_smoke.json` under `GMAX_REPORTS_DIR` (default
`${CMAKE_BINARY_DIR}/reports/g0`; the gate job pins
`${GITHUB_WORKSPACE}/reports/g0`); the artifact hashes are in section 2, and the
gate job uploads the tree as `g0-evidence`.

No Critical defect is open. G0.1/G0.2/G0.3/G0.7 regressions are caught by the
pinned-tool job; G0.4 enforcement now lives in repository configuration, and
the remaining gate defects are intake (G0-D04, G0-D05).

## 4. Parity ledger

Not applicable at G0. The ledger is opened by WP-204 in P1; P0 has no parity
runs to record.

## 5. Waivers

A waiver requires an owner, a reason, an expiry date, a written risk acceptance
and an approver under plan section 15. Both below narrow a gate criterion, so
the approver is the **architecture owner**. Both were approved on 2026-11-24 by
Gridworkz, the single operator, who signs for all roles.

### W1 — G0.3 pattern-hash leg deferred to WP-106

| Field | Value |
|---|---|
| Criterion | G0.3 determinism |
| Owner | ATPG (WP-106) |
| Reason | P0 writes no test patterns. The only artifact with a stable identity is `coverage.json`; the "pattern/coverage hashes" threshold names a pattern artifact that WP-106 introduces. |
| Scope granted | G0.3 is met on the coverage leg: 1-thread and 4-thread runs produce byte-identical coverage and manifests differing only in the recorded worker count (ADR-011). The pattern-hash leg is carried into G1.6, which repeats the test when patterns exist. |
| Risk accepted | A nondeterministic pattern order could escape until WP-106. ADR-011 fixes fault chunks, merge by fault ID, seed handling and forbidden ordering sources; G1.6's determinism test runs the full flow, including patterns, once they exist, and would catch a violation before the G1 gate. |
| Expiry | WP-106 merge, and no later than the G1 gate (proposed hard date 2027-04-30) |
| Approver | Architecture owner (ARCH) — Gridworkz (single operator) |
| Signature | `/s/ Gridworkz` |
| Date | 2026-11-24 |
| Recorded in | This pack; plan section 10 G0.3 |

### W2 — G0.5 manifest scope limited to ATPG runs

| Field | Value |
|---|---|
| Criterion | G0.5 reproducibility |
| Owner | VER (WP-011) |
| Reason | `run_atpg` is the only P0 stage that emits a manifest; `read_verilog` and `write_faults` do not. The manifest's `inputs.profile` is `null`, `inputs.libraries` is `[]`, and there is no Yosys recipe/version hash, because P0 has no profile or library input. |
| Scope granted | G0.5 is met for runs that start from a `.dfdb` and `.faults`: tool version, netlist hash, fault-list hash, coverage hash, stage hashes, budget, seed and result are recorded, and repeated runs are byte-identical. Manifest coverage for ingest stages (`read_verilog`, `write_faults`) is deferred to the next WP-011 maintenance change; manifest coverage for profile and library inputs is deferred to WP-111, which first makes them gate-relevant. |
| Risk accepted | A run cannot be reproduced from its manifest alone across Yosys builds. Mitigated by pinning Yosys 0.71 and by the netlist hash identifying the elaborated input. |
| Expiry | WP-111 bring-up, and no later than the G1 gate (proposed hard date 2027-04-30) |
| Approver | Architecture owner (ARCH) — Gridworkz (single operator) |
| Signature | `/s/ Gridworkz` |
| Date | 2026-11-24 |
| Recorded in | This pack; plan section 10 G0.5 |

## 6. Sets named by a criterion

G0 names no rule list, corpus or block set that needs a separate record. The
c432/c499 circuits are pinned by netlist and fault-list hashes above; G0.7's
"every net" set is the raw stuck-at list derived deterministically from the
c432 netlist hash `413dd789` (700 faults). G0.2's two cases are the enumerated
faults 168 SA1 (SAT) and 51 SA0 (UNSAT).

## 7. Decision

**Decision: GO-WITH-WAIVERS (W1, W2), signed 2026-11-24.** The gate conditions:

1. G0-D01 — **closed 2026-11-24**: `main` requires all ten CI checks (strict,
   admins enforced); the protection snapshot is hashed in section 2.
2. W1 and W2 — **signed 2026-11-24** by the architecture owner with dates and
   expiries.
3. G0-D02 — **closed 2026-11-24**: the process tests preserve their reports
   under `GMAX_REPORTS_DIR` (build-tree default; the gate job pins `reports/g0`),
   with hashes in section 2 and a downloadable `g0-evidence` artifact.
4. G0-D03 — **closed 2026-11-24**: run `45454925112` passed all ten jobs at the
   prior pin `1c4572d`; the retention change at `32e1237` and the reports-path
   change at `a15b347` are revalidated by this change's pull request.
5. The decision below — **signed 2026-11-24** by the DFT lead, architect and
   verification lead.

**G0 is not recorded as met without waivers; it is passed for phase entry by the
signed GO-WITH-WAIVERS decision. WP-101 is not authorized to start:** TBD-03 and
a `test_cell` library remain open, and a separate written start authorization is
required. The PM signature is not required at G0; it is required at the release gate.

### What blocks starting WP-101

1. **A separate written WP-101 start authorization.** The G0 decision is signed,
   but it does not authorize implementation. The start record must name the
   scope and the accepted intake.
2. **TBD-03, the scan spec (chains, clocks, SE).** Plan section 13 lists it as
   needed by M1 and blocking WP-101 and WP-102. Without it the insertion target
   is undefined; only library-independent scaffolding can proceed, and only
   under a written intake risk acceptance.
3. **A library with `test_cell` (TBD-01/TBD-02).** Section 13 lists these
   against WP-003, WP-004 and WP-111, not WP-101 directly. WP-101 nevertheless
   inserts scan cells from `test_cell` and must prove functional-mode equivalence,
   and the repository carries no Liberty library — only parser fixtures. Real
   insertion and the G1.3 equivalence proof cannot complete without one.

Not blocking: pinned Yosys 0.71 is available and its `equiv_make`/`equiv_simple`
path is the ADR-009 choice; the G0.1/G0.2/G0.3/G0.7 gates are green in CI.

Any WP-101 start authorization before intake lands should cover only the
library-independent slice — mux-D insertion scaffolding, `test_cell` scan-cell
detection with the acknowledgement warning, and the ≤ 6-input exhaustive function
check — and hold real-library insertion and its equivalence proof until TBD-03
and a library arrive.

| Role | Name | Decision | Signature | Date |
|---|---|---|---|---|
| DFT lead (chair) | Gridworkz | GO-WITH-WAIVERS (W1, W2) | `/s/ Gridworkz` | 2026-11-24 |
| Architect | Gridworkz | GO-WITH-WAIVERS (W1, W2) | `/s/ Gridworkz` | 2026-11-24 |
| Verification lead | Gridworkz | GO-WITH-WAIVERS (W1, W2) | `/s/ Gridworkz` | 2026-11-24 |

Gridworkz is the single operator and signs the architecture-owner and all three
gate roles.
