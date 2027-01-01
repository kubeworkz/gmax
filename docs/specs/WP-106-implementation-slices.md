# WP-106 — Implementation slices

- Status: **Done — WP-106 slices 1–4 recorded on `feat/dft-atpg-combined`;
  the definition of done in section 8 is met (2027-01-01). Vendor STIL simulator
  acceptance stays P1.**
- Owner: FE (ATPG for the compaction seam).
- Package: WP-106 *Pattern IR and STIL* (plan section 5, 11 ew, depends on
  WP-104).
- Design: this sketch, promoted in place to the WP-106 design record with the
  as-built sections. `docs/adr/ADR-010-pattern-ir.md`, the WP-104 design note's
  sections 3, 4 and 11.2, and the WP-105 design note's sections 1.1 and 9 stay
  the design authority above it, with architecture sections 12.1–12.5 and the
  plan's WP-106 row above them.
- Checked against the code at `b2c612c`; slice 1 as-built verification is
  recorded in section 2 (`b111914`, gate-pack source re-pin `642e401`); slice 2
  as-built verification is recorded in section 3 (`c817666`); slice 3 as-built
  verification is recorded in section 4 (`6b5602e`, `98e4b65`); slice 4
  close-out is recorded in section 5.

> The branch already carries the WP-106 draft merged from
> `feat/wp-106-pattern-ir` as `fce6e53` (`b028478`, `a58d534`, `a4ec6c0`):
> `src/core/pattern/ir.{h,cpp}`, `ir_build.{h,cpp}`, `stil.{h,cpp}`,
> `read_stil`, the fuzz targets and corpora, `stil_test` and
> `cli.pattern-stil`. This sketch starts from that base and says for each slice
> what is already in the tree and what still closes the package. Slice 1's two
> open points — the compaction seed seam and multi-fault annotations from
> `Pattern::covers` — are implemented and verified in slice 1 (section 2), which
> is marked done. Slices 2–4 are also done and carry as-built sections.

## 1. Ordering and ground rules

Frames and the STIL writer come first because every later consumer reads the
IR; the reader and round trip close the writer loop; fuzz targets guard the
three text readers; close-out records what shipped. Every slice follows the
same rules as WP-104 and WP-105:

- one slice, one PR, tests in the same commit; `ctest`, `check-format.sh` and
  `check-doc-drift.py` stay green at every slice;
- `-Werror` stays on, no new dependency, no `.dfdb` format change;
- X is a mask bit, never a substituted 0 or 1; high-Z is preserved or masked and
  flagged (architecture 12.4);
- the IR is the only pattern type across a module boundary; STIL, replay and
  parity consume it, and no writer-specific field enters the IR core (ADR-010
  rule 1);
- equality is over normalized IR fields, not STIL text (ADR-010 rule 4);
- determinism is tested per slice: two runs, one and N threads, byte-identical
  pattern hashes and reports (ADR-011);
- coverage does not move; `cli.iscas85` keeps pinning 479/5 and 574/574;
- a slice that moves a pattern or report identity carries the
  `docs/gates/G0-gate-pack.md` re-pin and names the artifact.

Three decisions this sketch takes:

1. **Frames come from WP-104, not a second model.** The IR consumes the
   `scan::ScanFrame` list the run already builds for the capture procedure and
   mask. It copies chain, bit order, values and mask cycles; it adds no
   provisional state list (WP-104 section 11.2).
2. **The compaction seed seam is `compact.h`'s `MergeCandidate`.** WP-105 left
   one seam on purpose: its comment says WP-106's frame lands there and replaces
   the seed source in one place. The candidate's seeds come from the frame view
   rather than from a second seed list on the run record. `compatible`, `merge`,
   `evaluate_pattern`, `absorb` and `absorb_patterns` keep their semantics,
   caps, tie-breaks and output order.
3. **STIL is a thin writer over the IR.** The writer emits the architecture 12.2
   subset. Fields the common subset has no standard home for — the versioned pin
   map, timing details, masks, high-Z flags and frame bits — are written as
   `// gmax ...` comments and restored by the reader, per ADR-010 rule 7. STIL
   export stays gated on `mask_applied` as WP-105 left it; no report schema
   changes.

### 1.1 What is already in the tree

The merged branch already provides the IR types, frame conversion, canonical
payload and hash, `build_pattern_ir`, the STIL writer and STIL/SPF reader, the
`read_stil` command, the manifest STIL fields, the three fuzz targets with seed
corpora, `stil_test` and `cli.pattern-stil`. The gap that remained in slice 1 —
compaction reading the run's `Pattern` seed record through `MergeCandidate`, and
`build_pattern_ir` recording one fault per pattern even though `Pattern::covers`
now names several — is implemented and verified in slice 1 (section 2):
`MergeCandidate` carries its seed view through `FrameView`, and
`build_pattern_ir` annotates every id in `Pattern::covers` against the collapsed
fault list.

## 2. Slice 1 — Pattern IR frames, STIL, and the compact seed seam (4.5 ew)

**Status: done — implemented at `b111914`, verified for close-out 2027-01-01.**
The IR types, `build_pattern_ir`, the STIL writer and the manifest STIL fields
were already in the tree from `b028478` and `a4ec6c0`.

**As-built verification.**

- Six IR parts: `PatternIr` carries the signal map (`signals` with name,
  direction and pin under `logical-1`), timing sets (`timing_sets` with period,
  edges, strobe and clocks), scan chains with capture identity (`scan_chains`,
  `capture_hash`, `masked_domains`), cycles (`drive`, `expected`, `compare`,
  `mask`, `high_z`), scan frames (`ScanFrame` load/capture/unload with X padding
  and mask bits), and annotations (`id`, `detects`, `coverage`). `valid_ir`
  checks vector alignment against the signal map and frame bits.
- Seed seam: `MergeCandidate` carries `FrameView { drive, ppi }`;
  `compact_patterns` and `absorb_patterns` take `MergeCandidate` spans;
  `compact.cpp` reads seeds only from the candidate frame view and syncs
  `Pattern::drive`/`Pattern::ppi` as report copies. `commands.cpp`'s
  `make_candidates` builds the PPI list from the last graded capture `ScanFrame`
  (skipping unknown seeds) and the drive plane from the assigned vector,
  falling back to the pattern PPI list only when no capture frame exists.
- Annotations: `build_pattern_ir` takes the collapsed fault span and annotates
  every `Pattern::covers` id (or the pattern id when `covers` is empty) with net
  name and stuck bit; `coverage` equals the annotation count. `stil_test`
  `test_multiple_detects` pins two annotations and the STIL round trip, and
  `compact_test` pins the frame-view seed seam.
- STIL gate: export runs only under `if (mask_applied)`, builds the IR from the
  run's frames and writes `patterns.stil` only after `valid_ir` passes; the
  manifest records the STIL path, hash and count. `patterns.json` stays
  `gmax-patterns-2`, the manifest stays `gmax-run-manifest-5`, coverage stays
  `gmax-coverage-4`, and no `.dfdb` format change was made.
- Hashes and tests: source hashes for `compact.h`, `compact.cpp` and
  `commands.cpp` moved and were re-pinned in `docs/gates/G0-gate-pack.md` at
  `642e401`; no artifact hash moved (all thirteen gate artifacts byte-identical;
  c432 85 patterns, c499 120 patterns; coverage pins 479/5 and 574/574
  unchanged). Full `ctest` passed 74/74 at `b111914`.

**Remaining for the package.** Slices 2–4 remain. Vendor STIL simulator
acceptance stays P1.

**What lands.**

- The IR carries ADR-010's six parts: signal map, timing sets, cycles
  (drive/expected/compare/mask/high-Z), frames converted from WP-104's
  `ScanFrame` list (load, capture, unload with padding as X and mask set),
  expected values with per-cycle masks, and annotations.
- Annotations stop being single-fault: `detects` and `coverage` come from
  `Pattern::covers` using the collapsed fault list, not only the representative
  fault.
- `compact.h`'s `MergeCandidate` reads its fixed input and PPI seeds from the
  frame view instead of the run's `Pattern` seed lists; the merge and absorb
  algorithms do not change.
- The STIL writer stays thin over the IR, the manifest records the STIL path,
  hash and count, and `patterns.json`, the manifest schema and the IR JSON schema
  stay unchanged.

**Why first.** The IR and STIL are the base for every downstream consumer, and
the compaction seam is the existing consumer already waiting for frames.

**Tests.** `stil_test` pins the build, seeded load frame, hash, validation and
frame/mask cases; `cli.pattern-stil` pins the masked export and manifest fields;
`compact_test`, `cli.compact-static` and `cli.compact-dynamic` keep their merge
and absorb decisions; `cli.threads` keeps 1-vs-4 patterns byte-identical.

**Risk.** The seed swap can change a merge or absorb decision if the frame view
orders or masks bits differently from the run record. Any move in the compact
tests or the c432/c499 counts is a conversion bug, not a re-baseline.

## 3. Slice 2 — STIL/SPF reader and round-trip equality (3 ew)

**Status: done — reader and round-trip pin verified 2027-01-01.** The reader,
`read_stil` command and round-trip cases were already in the tree from `b028478`
and `a58d534`. This slice owns the round-trip pin and any gap found, including
merged patterns with several covered faults.

**As-built verification.**

- Writer and reader: `write_stil` emits the STIL 1.1 subset plus `// gmax`
  annotations for the pin map, capture identity, timing values, per-cycle mask
  and high-Z names, pattern annotations and scan frames; `read_stil` restores all
  of them and `read_spf` refuses a document with a Pattern block. Unknown
  top-level blocks are skipped; a malformed known block, an unknown signal, a
  duplicate signal, a bad direction, a `C` block without `V`, an unterminated
  block or comment, and a truncated `Pattern` block return a line and column
  error.
- Round-trip pin: `stil_test` `test_round_trip` checks structural equality,
  canonical hash and a byte-identical second write; `test_multiple_detects`
  checks merged patterns with two covered faults; `test_seeded_load_frame`
  checks the seeded load frame; `test_capture_identity_round_trip` checks
  capture hash and masked domains including escaping and empty lists. This slice
  adds `test_merged_patterns_round_trip`: a two-pattern set with a merged
  pattern carrying two covered faults, a second cycle with a high-Z drive point
  and a masked compare, structural equality, the same canonical hash and a
  byte-identical second write.
- Command surface: `cli.pattern-stil` checks the masked export and manifest STIL
  fields, `read_stil` on the exported file (`kind: stil`, `gmax-pattern-ir-1`,
  capture identity and frames in the IR JSON), an SPF file (`kind: spf`,
  `patterns: 0`) and the malformed exit path (exit 2, error names file, line and
  column, no report written).
- Checks: `stil` and `cli.pattern-stil` both pass after the new test; the reader
  and writer sources did not need a change, so no gate pack hash moved.

**Remaining for the package.** Slices 3–4 remain; vendor STIL simulator
acceptance stays P1.

**What lands.** The reader accepts the writer's STIL 1.1 subset and a
pattern-less SPF file through the same grammar, reports `stil` or `spf`, skips
unknown top-level blocks, and refuses a malformed known block with a line and
column error. A parsed IR is structurally equal to the written IR and carries
the same canonical hash. `read_stil <input> <ir.json>` prints the summary and
hash and writes `gmax-pattern-ir-1`.

**Why second.** The writer's subset is a contract only once a reader restores
it and structural equality passes.

**Tests.** `stil_test` covers round trip, capture identity, hash/equality,
SPF detection, malformed input and plain STIL; `cli.pattern-stil` covers the
exported file, the SPF file and the malformed exit path; other report and
coverage tests stay untouched.

**Risk.** Local round-trip equality does not prove vendor STIL acceptance; the
vendor-simulator run stays the P1 acceptance activity.

## 4. Slice 3 — Fuzz targets and seed corpora (2 ew)

**Status: done — targets, corpora and seed smoke test verified 2027-01-01.** The
targets, corpora and seed smoke test were already in the tree from `b028478`.
This slice owns the corpus coverage and the clang job.

**As-built verification.**

- Targets: `fuzz_stil`, `fuzz_liberty` and `fuzz_yosys` build only with
  `-DGMAX_BUILD_FUZZERS=ON` and clang (the CMake configure fails on other
  compilers); each links `gmax_core`, builds with `-fsanitize=fuzzer,address,undefined`
  and is registered as `fuzz.stil`, `fuzz.liberty` and `fuzz.yosys` with
  `-runs=500` over its corpus directory.
- Corpus copy: libFuzzer writes new seeds into the corpus directory it is
  given, so the tests now use a copy in the build directory (`98e4b65`). A
  `fuzz_corpus` target copies `tests/fuzz/corpus` to
  `${CMAKE_CURRENT_BINARY_DIR}/corpus` at build time, each fuzzer target depends
  on it, and the three tests pass that copy, so a test run never dirties the
  source tree.
- CI job: `.github/workflows/ci.yml` now has a `clang libFuzzer` job (`fuzz`)
  that installs clang, configures with `-DGMAX_BUILD_FUZZERS=ON`, builds
  `fuzz_stil`, `fuzz_liberty` and `fuzz_yosys`, and runs `fuzz.stil`,
  `fuzz.liberty` and `fuzz.yosys`. It runs on push to `main` and on pull
  requests, so the targets are checked on every change instead of locally only.
  The new `ci.yml` hash is re-pinned in `docs/gates/G0-gate-pack.md` (section 2,
  `aec7a25c`).
- Corpora: each corpus has two seeds — a valid document and a malformed one:
  `stil/basic.stil` and `stil/truncated.stil`, `liberty/basic.lib` and
  `liberty/junk.lib`, `yosys/basic.json` and `yosys/broken.json`.
- Seed smoke test: `fuzz.seeds` builds with the normal compiler and runs in the
  default ctest matrix. The gap closed in this slice: the smoke test now
  requires at least one malformed seed per corpus and checks that every
  malformed seed returns a non-empty error (the STIL reader's `error`, the
  Liberty reader's `Status::message()`, and an error diagnostic with a non-empty
  message from the Yosys importer). Before this slice it only required one valid
  seed per corpus and checked the empty error on STIL only.
- Checks: `fuzz.seeds` passes after the change; the readers and corpora did not
  change, so no gate pack hash moved. On 2027-01-01 the clang libFuzzer targets
  were built in a separate build directory (`build/fuzz-clang`) with clang
  23.1.7 and `GMAX_BUILD_FUZZERS=ON`. The test run passed 3/3 (`fuzz.stil`,
  `fuzz.liberty`, `fuzz.yosys`, about 2.5 s total) with no crash; the new seeds
  landed in `build/fuzz-clang/tests/fuzz/corpus`, and `tests/fuzz/corpus` kept
  only the six tracked seeds. The MSYS2 clang rejects `-fsanitize=fuzzer` for
  its `x86_64-w64-windows-gnu` target, so the build used a temporary compiler
  wrapper outside the repo; no project file changed for that.

**Remaining for the package.** Slice 4 remains; vendor STIL simulator acceptance
stays P1.

**What lands.** One libFuzzer target per text reader — Yosys JSON, Liberty and
STIL/SPF — built with `-DGMAX_BUILD_FUZZERS=ON` and clang. A compiler-independent
seed smoke test runs every corpus through its reader in the default `ctest`
matrix. Each corpus has at least one valid seed and one malformed seed; bad
input returns a clean error, never a crash or an empty error.

**Why third.** The readers are the attack surface that does not block the
format; the smoke test keeps the corpora alive on every compiler.

**Tests.** `fuzz.seeds` in the default matrix; `fuzz.stil`, `fuzz.liberty` and
`fuzz.yosys` registered when `GMAX_BUILD_FUZZERS=ON`; existing parser tests stay
green.

**Risk.** The libFuzzer targets build only with clang, so a fuzz-only regression
waits for the clang job; the seed smoke test is therefore mandatory in the
default matrix.

## 5. Slice 4 — Close-out and as-built record (1.5 ew)

**Status: done — package close-out verified 2027-01-01.**

**As-built verification.**

- Definition of done (section 8): the IR carries the six IR parts with frames
  built from WP-104's `ScanFrame`; annotations name every `Pattern::covers`
  fault of a pattern; compaction reads its seeds through `MergeCandidate`'s
  `FrameView` seam with identical merge and absorb results
  (`cli.compact-static`, `cli.compact-dynamic`); the STIL 1.1 writer and
  STIL/SPF reader round-trip with structural equality and matching canonical
  hash; the Yosys, Liberty and STIL readers have fuzz targets and seed corpora,
  with `fuzz.seeds` in the default matrix; `check-format.sh` is clean,
  `check-doc-drift.py` passes 4/4, and the full `ctest` matrix passed 74/74 on
  2027-01-01.
- Gate pack hashes: all twenty pinned sources in `docs/gates/G0-gate-pack.md`
  section 2 match the current tree; the plan row keeps its signed v0.9 pin by
  design (v0.14 is recorded in the pack note). The full matrix re-run
  re-produced all thirteen `reports/g0` artifacts byte-identically, so no
  artifact hash moved: c432 85 patterns, c499 120 patterns, c432 coverage 479/5
  and c499 574/574, `sat_smoke.json` unchanged. No gate pack re-pin was needed;
  section 2 keeps its WP-106 slice 1 tree label (`642e401`).
- Slices and commits: slice 1 `b111914` plus gate-pack source re-pin `642e401`;
  slice 2 `c817666`; slice 3 `6b5602e` and `98e4b65`; slice 4 is the commit that
  carries this record. Deviations from the sketch: none in scope; slice 2 added a
  multi-pattern round-trip case and slice 3 tightened the seed smoke test, both
  inside their recorded slices. No schema, `.dfdb` format or coverage pin
  changed.
- Promotion: this sketch is promoted in place to the WP-106 design record; no
  separate design note was written. No plan revision is raised because the
  package's scope and deliverables did not change.
- Not verified here: vendor STIL simulator acceptance (P1), recorded in
  section 3. The clang libFuzzer targets were built and run outside the default
  matrix as recorded in section 4.

**Tests.** Full `ctest`, `check-format.sh` and `check-doc-drift.py`; the
existing coverage pins (c432 479/5, c499 574/574) stay green.

## 6. Sequence at a glance

| Slice | Files | Behaviour visible | Tests | ew | Base in tree |
|---|---|---|---|---|---|
| 1 | `ir.{h,cpp}`, `ir_build.{h,cpp}`, `stil.{h,cpp}`, `compact.h`, `commands.cpp` | IR frames and annotations, `patterns.stil`, seed seam | `stil_test`, `cli.pattern-stil`, compact tests | 4.5 | done; as-built in section 2 |
| 2 | `stil.{h,cpp}`, `commands.cpp` (`read_stil`) | STIL/SPF reader and round trip | `stil_test`, `cli.pattern-stil` | 3 | done; as-built in section 3 |
| 3 | `tests/fuzz/*` | fuzz targets and corpora | `fuzz.seeds`, clang fuzz tests | 2 | done; as-built in section 4 |
| 4 | `docs/specs`, `docs/gates/G0-gate-pack.md` | as-built record, re-pin if needed | full matrix | 1.5 | done; as-built in section 5 |

Cumulative effort is the plan's 11 ew; the split is indicative.

## 7. What is deliberately outside these slices

- **Replay and detection match (WP-107).** The IR records the seed values and
  frames replay needs; WP-107 consumes them and compares recorded against
  replayed detections.
- **Further writers (WP-211, WP-215).** The vendor ATE writer and the WGL writer
  read the same IR; neither adds IR semantics here.
- **A real physical pin map.** The IR carries `logical-1`; a library or board pin
  map is a later input change.
- **Transition and multi-timeframe frames (WP-301), compression and mask
  accounting (WP-202, WP-203, WP-209).** These are other packages; the IR
  records the single-capture frame sequence and the mask it is given.
- **A new report schema, `.dfdb` change or STIL beyond the validated 1.1
  subset.** Vendor extensions stay behind a flag; no vendor acceptance is
  claimed locally.

## 8. Definition of done for WP-106

The IR carries architecture 12.1's six parts with frames built from WP-104's
`ScanFrame`; annotations name every `covers` fault of a pattern; compaction reads
its seeds through the `compact.h` seam with identical merge and absorb results;
the STIL 1.1 writer and STIL/SPF reader round-trip with structural equality and
matching canonical hash; the Yosys, Liberty and STIL readers have fuzz targets
and seed corpora, with the seed smoke test in the default matrix;
`check-format.sh`, `check-doc-drift.py` and the full `ctest` matrix are green;
artifact moves carry their G0 gate pack re-pin; and this sketch is promoted to a
design note with an as-built record or superseded by one.

Close-out check on 2027-01-01: every clause above is met — the sketch is the
design record with as-built sections 2–5, no artifact hash moved, the full
`ctest` matrix passed 74/74, `check-format.sh` is clean and
`check-doc-drift.py` passes 4/4. The vendor STIL simulator acceptance remains
the P1 activity.

## References

- `dft-atpg-implementation-plan.md`, WP-106, WP-107, WP-204, WP-211, WP-215,
  G1.5, G1.6, sections 5 and 9.2
- `dft-atpg-platform-architecture-grx930-g100.md`, sections 12.1–12.5, 14.4,
  17.1
- `docs/adr/ADR-010-pattern-ir.md`, `ADR-011-deterministic-threading.md`,
  `ADR-013-multi-clock-capture.md`
- `docs/specs/WP-104-scan-frame-model.md`, sections 3, 4, 10 and 11.2
- `docs/specs/WP-105-compaction-v1.md`, sections 1.1 and 9
- `src/core/pattern/pattern.h`, `compact.h`, `ir.h`, `ir_build.h`, `stil.h`
- `src/core/dft/scan_frame.h`, `src/shell/commands.cpp`, `tests/fuzz/CMakeLists.txt`
