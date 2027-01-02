# gmax

`gmax` is an in-house, deterministic DFT/ATPG platform for the **grx930** and **G100** chips. It consumes qualified gate-level netlists, libraries and constraints and is being built to cover scan insertion, design-rule checking, stuck-at ATPG, fault simulation, test compression and ATE-ready pattern export.

The implementation is **one C++20 command-line tool**, not a collection of unrelated executables. The separate tools in this repository are command surfaces and owned components that share one versioned design database, the same IDs, names, constraints and provenance. That is deliberate: the netlist that is checked must be the netlist that is tested.

> **Status:** foundation work is in place and the command surface covers netlist intake, scan insertion and stitching, scan DRC, fault-list generation, stuck-at ATPG, STIL pattern export/import and SRAM BIST. This is not yet a production ATPG release: the frozen grx930 inputs (TBD-01/TBD-03) and formal equivalence evidence are still open. See the [architecture](dft-atpg-platform-architecture-grx930-g100.md) and [implementation plan](dft-atpg-implementation-plan.md) for the full roadmap.

## Tools at a glance

### Available now

| Tool | Surface | What it does today |
|---|---|---|
| Netlist intake | `gmax read_verilog` | Runs the Yosys front end, flattens a gate-level Verilog design and writes a `.dfdb` database. |
| Liberty reader | C++ library (`src/core/frontend/liberty`) | Parses the cell, pin, function, scan and timing subset needed by the platform. No standalone CLI command yet. |
| SDC reader | `gmax read_sdc` | Parses the restricted SDC subset: clocks, generated clocks, clock groups, false paths, case analysis, input/output delays, driving cells and loads. Unsupported commands warn with command and line. `--design`/`--output` attaches the set to a `.dfdb`. |
| Fault list | `gmax write_faults` | Builds the collapsed single-stuck-at fault list from a flattened `.dfdb`. |
| ATPG engine | `gmax run_atpg`, `gmax run_transition_atpg` | `run_atpg` runs PODEM with a SAT closer over the collapsed stuck-at fault list, with deterministic thread merging. Attached SRAM macros use the memory cut boundary: read data is a controllable pseudo-input, non-clock macro inputs are observables, and the array is reported as `MEMORY_ARRAY`. `run_transition_atpg` builds every slow-to-rise and slow-to-fall fault per logic site from the netlist, then runs two-frame transition-delay ATPG with launch-off-capture or launch-off-shift clocking. |
| Fault simulation | C++ library (`src/core/sim`), `run_atpg`/`run_transition_atpg` reports | 64-lane bit-parallel fault simulation with a scalar-reference differential test. Runs write `faultsim.json` and `uncovered.txt` from independent pattern simulation. `sim::MemorySimulator` evaluates scalar gate-level simulation with the attached WP-511 `SramMemory` models; plain `sim::evaluate()` still returns X for `MEMORY`. |
| SAT smoke check | `gmax sat_smoke` | Runs one SAT and one UNSAT fault through the SAT boundary and writes a diagnostic report. |
| SRAM macro intake | `gmax read_macro` | Reads WP-511 macro metadata. `--design`/`--output` attaches it to a `.dfdb`, replacing the macro module's `BLACKBOX` gates with `MEMORY` gates and storing the metadata. |
| Scan insertion and stitching | `gmax insert_scan` | Replaces `Dff` gates with `ScanCell` gates (mux-D or dedicated scan-flop path from the mapping table), partitions chains by clock, writes the scan map, scan report, scan-inserted netlist and DEF, and accepts a `.dfdb` or gate-level Verilog input with the Liberty set. |
| Scan DRC | `gmax run_drc` | Runs the DFT001–DFT020 rule set over a design and optional scan map and writes a JSON report, with waivers checked at load. |
| Pattern IR and export | `gmax read_stil`, `run_atpg`, `run_transition_atpg` | Runs write STIL 1.1, WGL and tester cycle/timing files from one canonical pattern IR; `read_stil` reads STIL 1.1 or SPF back into the IR. `run_atpg --compression illinois|xor` also writes a compression report. |
| SRAM BIST | `gmax run_bist`, `gmax write_collar`, `insert_bist`, `analyze_repair`, `verify_bist` | Runs March sequences over built-in or attached SRAM models with synchronous read controllers and 1..24 address bits by 1..256 data bits. `insert_bist` integrates one muxed controller and collars over every attached SRAM instance with per-instance retained fail and signature, runs mode DRC, and inserts the collar muxes, shared controller instance and retained result registers into the design database (in place, or to `--output-design`). The inserted controller module is a primitive-gate netlist, and bus port widths are stored in the design database as port-width metadata (`.dfdb` minor 1.9). `analyze_repair` runs BIRA over injected defects and emits a generic fuse map and signature. `verify_bist` runs defect-injected fault-class checks, reports memory coverage in its own pool and writes BIST-mode STIL/WGL/tester vectors. |
| Boundary scan | `gmax insert_bsr`, `insert_bscan_netlist`, `write_bsdl`, `write_bscan_vectors`, `run_bscan_drc`, `verify_bscan` | Partial implementation on fixtures: builds the IEEE 1149.1 BSR map from a package map, inserts WP-501 boundary cells and the WP-502 TAP controller and instruction register into a design database (BoundaryCell gates, TAP/IR gate netlist, additive `.dfdb` minor 1.8 boundary section), writes and validates BSDL, generates EXTEST/SAMPLE/PRELOAD STIL and WGL vectors against a board model, runs boundary-scan DRC with waivers and verifies the TAP, BSDL, vectors and injected board faults. The G5.1 bypass equivalence proof is not done. The unit test checks only the zero-test-mode path; it does not prove that `bscan_shift`, control cells or the TAP preserve functional behavior. The unit test also clock-simulates the inserted TAP netlist against `TapModel` for reset, state transitions, IR capture/shift/update and `tdo` selection. `verify_bscan` includes `bscan-insertion`, which runs the insertion pass and replays the generated EXTEST and SAMPLE/PRELOAD vectors on the inserted netlist; that check does not claim the bypass proof. |

### Planned next

| Tool | Planned location | Scope |
|---|---|---|
| Physical-aware stitching | `src/core/dft` | DEF/LEF ingest and wirelength-aware chain ordering (WP-311). |
| DRC engine | `src/core/dft` | DFT001–DFT020 rule checks, union-find clock domains, SCC and X-reachability checks, waivers and auto-fix. |
| Tcl and Python shells | `src/shell/tcl`, `src/shell/python` | Thin front ends over the same command surface; Tcl first, Python API second. |
| Diagnosis and scale work | `src/core/atpg`, `DIAG` | Chain diagnosis, full-chip partitioning and later AI-assisted heuristics. |

The component codes used by the architecture (`FE`, `DB`, `DFT`, `ATPG`, `FSIM`, `CMP`, `PAT`, `DIAG`, `AI`, `VER`) are ownership boundaries, not separate products or CLI names.

## How the current flow fits together

```text
gate-level Verilog
        │
        ▼
gmax read_verilog ───► design.dfdb
                             │
              ┌──────────────┴──────────────┐
              ▼                             ▼
     gmax write_faults              gmax run_atpg
              │                             │
              └──────► design.faults ───────┘
                                            │
                                            ▼
                              coverage.json + manifest.json
```

`gmax read_sdc constraints.sdc` parses and reports the constraint set, and with `--design`/`--output` it attaches that set to the design database. An attached set is stored with the netlist: both reports carry its status and canonical hash, and `run_atpg` refuses to grade a design whose set is incomplete. A case-analysis set is applied: `run_atpg` pins those values in PODEM and in the SAT miter, so a fault those values block is decided untestable, and the reports name `case_analysis` in their enforced list.

The constraint set is a side input, not another netlist: attaching it changes no flattening, so the netlist hash and an existing fault list stay valid.

The current ATPG path starts from an already-flattened gate-level database. Scan insertion and stitching are separate commands; `run_atpg` and `run_transition_atpg` export pattern STIL, WGL and tester cycle/timing files and write fault-simulation and uncovered-fault reports.

`gmax read_macro` attaches WP-511 macro metadata to a design database and replaces the macro module's `BLACKBOX` gates with `MEMORY` gates. `sim::MemorySimulator` (`src/core/sim/memory.h/.cpp`) binds the attached `SramMemory` model to each `MEMORY` gate for scalar gate-level evaluation: enable low does not write and still reads; enable and write-enable high write then read back; an unknown control, address or write data returns X without writing. Each port is one scalar net, so bit 0 carries the address, write data and read data. The clock net is not sampled because scalar evaluation has no edge semantics. Writes and injected faults persist across calls. A `MEMORY` gate without a bound model and every `BLACKBOX` gate still return X. Plain `sim::evaluate()` and ATPG keep treating `MEMORY` as an opaque boundary whose output is X.

## Build and test

**Prerequisites**

- CMake 3.20 or newer
- A C++20 compiler with warnings clean under the project's `-Wall -Wextra -Wpedantic -Werror` policy
- Yosys on `PATH`, or `GMAX_YOSYS` pointing at the Yosys executable, for `read_verilog`

The repository provides debug, release and ASan/UBSan presets:

```bash
cmake --preset debug
cmake --build --preset debug -j
ctest --preset debug --output-on-failure
./build/debug/gmax --version
```

The Debug build output is `build/debug/gmax`; Release and ASan use `build/release` and `build/asan`.

### Windows/WSL note for this checkout

This checkout is at `C:\Users\kubew\gmax` and its current build is a WSL build under `build/debug` (`/mnt/c/Users/kubew/gmax/build/debug`). The binary is a Linux executable, so run `build/debug/gmax` from WSL rather than PowerShell. In this WSL environment `cmake` is on `PATH`, but `ctest` is not; invoke the CTest installed beside CMake:

```bash
cd /mnt/c/Users/kubew/gmax
/home/kubew/.local/opt/cmake/bin/ctest --preset debug --output-on-failure
```

The pinned Yosys and optional MiniSat candidates can be populated into a developer cache:

```bash
sh tools/bootstrap-yosys.sh
export GMAX_YOSYS="${XDG_CACHE_HOME:-$HOME/.cache}/gmax/yosys/0.71/bin/yosys"

# Optional independent SAT cross-check for the G0.2 gate
sh tools/bootstrap-minisat.sh
export GMAX_MINISAT="${XDG_CACHE_HOME:-$HOME/.cache}/gmax/minisat/2.2.1/bin/minisat"
```

The bootstrap scripts are developer caches, not frozen dependencies; see [`third_party/README.md`](third_party/README.md) for the dependency policy and open legal/build-vs-buy decisions. Some process tests require the pinned Yosys cache and skip or fail clearly when it is absent.

## Quick start

```bash
# Elaborate a gate-level netlist through Yosys and write the database
./build/debug/gmax read_verilog design.v design.dfdb top

# Build the collapsed single-stuck-at fault list
./build/debug/gmax write_faults design.dfdb design.faults

# Run PODEM with the SAT closer; reports go to reports/
./build/debug/gmax run_atpg design.dfdb design.faults 200 10000 reports/

# Inspect the restricted SDC constraint set; the status and hash are printed
./build/debug/gmax read_sdc constraints.sdc

# Attach the set to the design, then grade the attached copy
./build/debug/gmax read_sdc constraints.sdc --design design.dfdb --output design-sdc.dfdb
./build/debug/gmax run_atpg design-sdc.dfdb design.faults 200 10000 reports/
```

`run_atpg` accepts optional per-fault backtrack and wall-clock limits, `--threads N` for deterministic multi-threaded grading, and `--profile <file>` to declare the capture procedure instead of letting the engine derive one. The profile is a small JSON document because TBD-06 has not frozen the profile format yet (ADR-013 section 1):

```json
{"capture": {"kind": "grouped", "cycles": [{"groups": [
  {"name": "fast", "clocks": ["clk_a"], "edge": 0},
  {"clocks": ["clk_b"], "edge": 20}]}]}}
```

`kind` is `simultaneous`, `grouped` or `sequential`, and the order of `cycles` and of each cycle's `groups` is the procedure. A group may carry `edge`; a cycle places every group or none, and with none the groups are one slowest period apart. A non-final cycle may carry `intermediate` (`"masked"`, or one state per captured clock), which the run records in the procedure identity and enforces while grading: a non-final cycle may hold a domain only when every flop that captures it is a scan cell or the cycle declares it masked, and otherwise the run refuses with `intermediate-state` and exits `2`. The scan-cell test reads the per-clock counts the database records today, and the scan-frame model (WP-104) refines it. Unknown keys are ignored, a clock the SDC does not declare is refused, and a procedure section 4 refuses exits `2` and writes nothing. It returns `4` (`ATPG incomplete`) if any fault aborts. Run `gmax help <command>` for the exact arguments.

## Constraints

`read_sdc` reports the parsed set and its identity. Report-only is the default, so inspecting a file never writes anything:

```text
sdc: constraints.sdc
clocks: 1
  clock clk period=10 source=clk
case analysis: 1
  case test_mode=1
constraints status: complete
constraints hash: 1a2b3c4d
```

To carry the set with the design, name the database to read and the database to write:

```bash
gmax read_sdc constraints.sdc --design design.dfdb --output design-sdc.dfdb
```

`--design` and `--output` are used together or not at all. The output must name a different file from the input: the command refuses to write over the database it read, so a typo cannot destroy a design. The database is loaded and validated before anything is written, and a parse or resolution error leaves no file behind (exit `2`).

Attachment stores the set in the design database and changes nothing else — the flattened netlist, its `netlist_hash` and any fault list built from it stay valid. The constraint section is a minor-version extension of the file format:

- a database with **no** constraints is written as `.dfdb` **1.3** and is byte-identical to what earlier versions wrote, so existing designs and stored evidence do not change;
- an **attached** database is written as `.dfdb` **1.4**, whose only addition is the constraint section.

Constraint objects are named the way the netlist names them: a top-level port, or an internal net by the name the Verilog source gave it, queried with `get_nets`:

```tcl
set_case_analysis 0 [get_nets N118]
```

The frontend keeps a source name in preference to a Yosys-generated alias for the same net, so an internal net can be addressed by the name it has in the design rather than by an implementation detail that changes with the Yosys version.

While attaching, every constraint target is examined against the flattened design. A case value on a net that is not a top-level input port cannot be applied by the current engine, so the record is kept but the set is marked **incomplete** rather than dropped or silently ignored.

### Status and hash

| Status | Meaning |
|---|---|
| `absent` | The database carries no constraint set. |
| `complete` | Every target can be applied, so the ATPG engines may grade the design. |
| `incomplete` | A target cannot be applied, or the SDC used an unsupported construct. `run_atpg` refuses such a design with exit `2` and prints the reasons; there is no implicit "ignore the SDC" mode. |

`constraints_hash` is a CRC32 over a canonical form of the set: records sorted by their primary keys, member lists and `-group` lists sorted, numbers in shortest round-trip decimal, and the source path, comments, whitespace, line numbers and warning text excluded. Two SDC files that describe the same set hash the same, so reformatting a file or moving it does not change its identity. The value sits beside `netlist_hash` and `fault_list_hash` and is never folded into them, so one netlist graded with and without constraints keeps one netlist identity.

## Reports

`run_atpg` with a report directory writes `coverage.json` (`gmax-coverage-4`) and `manifest.json` (`gmax-run-manifest-4`). Both carry a `constraints` block beside the hashes:

```json
"constraints":{"status":"complete","hash":"1a2b3c4d","algorithm":"crc32","enforced":["case_analysis","clock_groups"],"false_paths":[],"capture":{"status":"enforced","procedure":"grouped","derived":true,"hash":"9f2c1ab0"}}
```

- `status` and `hash` report the set the run actually loaded, so a run can be reproduced from its report. An `absent` set reports `"hash":null` rather than a hash of nothing.
- `enforced` lists the construct kinds the run applied. `case_analysis` appears when a complete set was resolved and handed to the engines; an absent set, an incomplete one, or one with no case values still reports `[]`, and that empty list is what tells a reader the attached set did not influence the result. `clock_groups` and `false_paths` appear when the run applied the capture procedure; the remaining construct kinds are parsed, persisted and reported but not consumed yet, so they never appear here.
- `capture` is an object, not a status string: `status` is `absent` when no procedure ran (`procedure`, `derived` and `hash` are null) and `enforced` when one did, with `procedure` (`simultaneous`, `grouped` or `sequential`), `derived` (declared by the profile, or derived by the engine) and `hash` (CRC32 of the canonical procedure). The manifest adds `cycles`, and a masked run names its profile and pattern report there. A refused run writes no report at all.

The manifest repeats the same status and hash under `constraints`. Its `path` field is currently empty because the source SDC file is not stored in the database; the ADR makes provenance optional and it is never part of the hash.

## Repository layout

```text
src/core/
  db/          versioned design database and .dfdb persistence
  frontend/    Yosys, Liberty and restricted SDC readers
  dft/         scan replacement, stitching and DRC        (planned)
  atpg/        fault list, PODEM, SAT, implication
  sim/         four-state and bit-parallel fault simulation
  compress/    XOR/Illinois/EDT constraints               (planned)
  pattern/     pattern IR and ATE writers                 (planned)
  report/      coverage, SAT smoke and run manifests
src/shell/     command-line parser and commands; Tcl/Python front ends (planned)
tests/         unit, differential and process tests; ISCAS'85 benchmark fixtures
profiles/      grx930 and G100 profile locations
docs/          ADRs and gate evidence
tools/         dependency bootstrap, formatting, offline-build checks
```

## Design documents

- [Platform architecture](dft-atpg-platform-architecture-grx930-g100.md) — component model, data model, command surface and verification strategy.
- [Implementation plan](dft-atpg-implementation-plan.md) — work packages, gates, schedule and ownership.
- [`docs/adr/`](docs/adr) — decision records for SAT integration, the pattern IR and deterministic threading.
- [`docs/specs/`](docs/specs) — design notes and intake drafts, including the [WP-104 scan frame model](docs/specs/WP-104-scan-frame-model.md).
- [`docs/gates/`](docs/gates) — G0 gate pack and sign-off evidence.
- [`docs/ci-queue-policy.md`](docs/ci-queue-policy.md) — what to do while a hosted run sits queued, and when the recurrence stops being bad luck.

The governing rule across all tools is determinism: the same netlist, library, constraints and seed must produce byte-identical patterns and reports, and multithreaded results must merge in fault-ID order.
