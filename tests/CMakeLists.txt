add_subdirectory(unit)
add_subdirectory(differential)
add_subdirectory(fuzz)

find_program(GMAX_PYTHON_EXECUTABLE NAMES python3 python)

# G0 evidence retention: process tests copy their reports here before deleting
# their work directories. The default lives inside the build tree so a test run
# never writes generated files into the checkout; the gate job overrides it with
# the checkout's reports/g0 path so the retained artifact location stays stable.
# The tree is generated, not tracked; the gate pack
# records the artifact hashes.
set(GMAX_REPORTS_DIR "${CMAKE_BINARY_DIR}/reports/g0" CACHE PATH
  "Directory where process tests preserve coverage and run reports")

# WP-010's executable contract: the schema only matters if the installed gmax
# wires it up. cli_test owns the exhaustive parser and exit-code cases; these
# ctest entries check the process-level flags.
add_test(NAME cli.version COMMAND gmax --version)
set_tests_properties(cli.version PROPERTIES
  PASS_REGULAR_EXPRESSION "gmax [0-9]+\\.[0-9]+\\.[0-9]+")

add_test(NAME cli.help COMMAND gmax -help)
set_tests_properties(cli.help PROPERTIES
  PASS_REGULAR_EXPRESSION "usage: gmax <command>")

add_test(NAME cli.help-command COMMAND gmax help)
set_tests_properties(cli.help-command PROPERTIES
  PASS_REGULAR_EXPRESSION "Commands:")

add_test(NAME cli.no-args COMMAND gmax)
set_tests_properties(cli.no-args PROPERTIES WILL_FAIL TRUE)

add_test(NAME cli.unknown-command COMMAND gmax no-such-command)
set_tests_properties(cli.unknown-command PROPERTIES WILL_FAIL TRUE)

# The command registry only matters if the real binary wires it up. The script
# builds a .dfdb fixture, runs write_faults through the executable, and checks
# the generated artifact plus the usage and design exit codes.
add_test(NAME cli.write-faults
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:fault_cli_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-write-faults
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/write_faults.cmake)

# The ATPG command must load both artifacts, report each fault's status and
# budget counters, and return ATPG-incomplete when a fault exhausts its budget.
add_test(NAME cli.run-atpg
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:atpg_cli_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-run-atpg
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/run_atpg.cmake)

# WP-2xx full-design ATPG over an attached SRAM, compression, transition-delay
# launch/capture clocking, WGL/tester export, fault simulation and uncovered list.
add_test(NAME cli.atpg-extensions
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:full_design_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-atpg-extensions
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/atpg_extensions.cmake)

# ADR-013 section 4: a procedure the run cannot apply refuses the run with exit 2,
# no fault count, no report and an untouched database. Condition 5 is the clock-level
# exclusion emptying the procedure; condition 2 stays silent until the scan model can
# decide it.
add_test(NAME cli.capture-refusal-no-clock
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-refusal-no-clock
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_refusal_no_clock.cmake)

# The granularity boundary of the same condition: one clock that does clock state
# keeps the run alive, so only an emptied clock list refuses.
add_test(NAME cli.capture-refusal-boundary
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-refusal-boundary
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_refusal_boundary.cmake)

# ADR-013 section 5: DFT003 across a sequential clock boundary. A crossing with no
# lockup latch and no excusing false path refuses; a lockup latch grades; an object
# false path excuses; a false path between the two pulsed clocks does not, because it
# removes the capture edge the procedure creates.
add_test(NAME cli.capture-crossing
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:cross_domain_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-crossing
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_crossing.cmake)

# ADR-013 sections 1 and 5: --profile makes a declared grouped procedure reachable,
# so the same-cycle DFT003 pair, a shape the constraints forbid, an unreadable
# profile and a profile that declares nothing are pinned here.
add_test(NAME cli.capture-profile
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:cross_domain_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-profile
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_profile.cmake)

# ADR-013 section 4 condition 1: clocks captured together that the SDC keeps apart, in
# both shapes the condition names -- one group spanning declared groups, and two groups
# of one cycle sharing an edge time.
add_test(NAME cli.capture-refusal-simultaneous
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:cross_domain_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-refusal-simultaneous
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_refusal_simultaneous.cmake)

# Condition 3: one declared group whose clocks disagree on period or waveform.
add_test(NAME cli.capture-refusal-group-timing
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:cross_domain_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-refusal-group-timing
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_refusal_group_timing.cmake)

# The condition 1/3 boundary: the same two-clock group with agreeing timing and a
# grouping SDC grades, so neither condition keys off the number of clocks alone.
add_test(NAME cli.capture-refusal-timing-boundary
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:cross_domain_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-refusal-timing-boundary
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_refusal_timing_boundary.cmake)

# Condition 4: a clock in two cycles or twice in one cycle, and the determinism
# companion that fires it beside condition 3.
add_test(NAME cli.capture-refusal-clock-repeated
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:cross_domain_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-refusal-clock-repeated
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_refusal_clock_repeated.cmake)

# Condition 2: a domain the first cycle captures is usable only when it is fully
# scanned or declared masked, so a partial scan refuses with its counts and the same
# procedure grades on the fully scanned design.
add_test(NAME cli.capture-refusal-intermediate
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-refusal-intermediate
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_refusal_intermediate.cmake)

# WP-104 section 4: condition 2 is a membership test over the map, so a design whose
# cells are all labelled scan but only six of eight are stitched refuses with 6 of 8,
# while the same design grades with no map and with a complete one.
add_test(NAME cli.capture-refusal-unstitched
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-refusal-unstitched
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_refusal_unstitched.cmake)

# ADR-013 section 2's masked state: a masked domain's observation becomes X, so the
# faults that needed it are counted masked inside untestable, with the denominators
# and the per-fault distinction the ADR's test list names.
add_test(NAME cli.capture-mask
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-mask
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_mask.cmake)

# WP-104 section 4: the capture-frame observation list is the run's observation set,
# so a fault reachable only at a scan cell's D input is detected, and the manifest
# names the chain map the set came from.
add_test(NAME cli.capture-frame-observation
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-frame-observation
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_frame_observation.cmake)

# WP-104 section 3.2: a mapped scan cell's Q is a seeded pseudo-primary input, so a
# fault behind it is reachable; the same logic behind a plain flop stays untestable.
add_test(NAME cli.capture-frame-seed
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-frame-seed
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_frame_seed.cmake)

# WP-104 sections 3.2 and 4: a masked domain's PPIs are X in the next frame, so a
# fault that needs that state is masked, while the capturing frame's D observation
# survives with the cycle that masked it.
add_test(NAME cli.capture-frame-mask
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-capture-frame-mask
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/capture_frame_mask.cmake)

# ADR-010/ADR-013: a masked run's pattern report replays through the scalar
# simulator against its unmasked observations, and a pattern that needs a state
# seed fails the check loudly instead of passing as a replayable vector.
add_test(NAME cli.pattern-replay
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DREPLAY_BINARY=$<TARGET_FILE:pattern_replay_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-pattern-replay
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/pattern_replay.cmake)

# WP-106: a masked run exports patterns.stil through the canonical IR, the
# manifest records the STIL artifact, read_stil parses it back, SPF parses as a
# pattern-less procedure file, and a malformed document exits 2 with no report.
add_test(NAME cli.pattern-stil
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-pattern-stil
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/pattern_stil.cmake)

# WP-105 slice 1: a plain unmasked run records a pattern for every detected
# fault, writes patterns.json, and records the frame count in the manifest.
add_test(NAME cli.pattern-unmasked
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:capture_refusal_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-pattern-unmasked
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/pattern_unmasked.cmake)

# WP-105 slice 2: the greedy merge pass re-grades each merge and packs two pairs
# of compatible patterns into two, leaving coverage untouched.
add_test(NAME cli.compact-static
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:compact_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-compact-static
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/compact_static.cmake)

# WP-105 slice 3: the absorb pass re-searches under a pattern's fixed values and
# packs a pair of patterns the merge pass left apart because they conflict.
add_test(NAME cli.compact-dynamic
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:compact_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-compact-dynamic
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/compact_dynamic.cmake)

# ADR-013 s4: an incomplete-constraints run refuses before grading and leaves
# no report directory behind, because creation is deferred to write time.
add_test(NAME cli.report-dir-incomplete
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:atpg_cli_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-report-dir-incomplete
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/report_dir_incomplete.cmake)

# WP-011's benchmark exit check: the pinned Yosys frontend, fault collapse, and
# PODEM are exercised on the real ISCAS'85 netlists, including the coverage
# denominators, hashes, manifest, and repeated-run report determinism.
add_test(NAME cli.iscas85
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DGMAX_SOURCE_DIR=${CMAKE_SOURCE_DIR}
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-iscas85
    -DGMAX_REPORTS_DIR=${GMAX_REPORTS_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/iscas85.cmake)

# ADR-012: the attachment path against a real Yosys netlist. read_verilog
# ingests c432, read_sdc --design/--output attaches a case-analysis set, and
# run_atpg must report that set's status and hash, naming case_analysis in the
# enforced list and claiming no capture because no clock is declared.
# It shares the pinned-Yosys prerequisite with the ISCAS'85 test and is made
# mandatory by GMAX_G0_1_GATE=1 in the gate job.
add_test(NAME cli.sdc-attach
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DGMAX_SOURCE_DIR=${CMAKE_SOURCE_DIR}
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-sdc-attach
    -DGMAX_REPORTS_DIR=${GMAX_REPORTS_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/sdc_attach.cmake)

# ADR-012 section 4: clocks are resolved against the netlist and reported, not
# enforced. A clock on a top-level input is silent, one on any other net warns,
# and the summary counts the declared clocks that actually clock a flop. Both
# fixtures are written by C++ helpers, so this test needs no Yosys.
add_test(NAME cli.sdc-clocks
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DCLOCK_FIXTURE_BINARY=$<TARGET_FILE:clock_domain_fixture>
    -DFAULT_FIXTURE_BINARY=$<TARGET_FILE:fault_cli_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-sdc-clocks
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/sdc_clocks.cmake)

# ADR-012: set_clock_groups members are resolved against the declared clock
# names. An unknown member and a clock in more than one -group of one command
# warn in the summary without changing the set's status; membership needs no
# netlist, so the report-only form covers the findings and this needs no Yosys.
add_test(NAME cli.sdc-clock-groups
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DCLOCK_FIXTURE_BINARY=$<TARGET_FILE:clock_domain_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-sdc-clock-groups
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/sdc_clock_groups.cmake)

# ADR-012 section 4: a generated clock's -master_clock is resolved against the
# declared clock names and checked against the command's -source. An unknown
# master and a master the -source does not lead to warn in the summary without
# changing the set's status; linkage needs no netlist, so this needs no Yosys.
add_test(NAME cli.sdc-generated-clocks
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DCLOCK_FIXTURE_BINARY=$<TARGET_FILE:clock_domain_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-sdc-generated-clocks
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/sdc_generated_clocks.cmake)

# ADR-012 section 4: an implicit -source must carry exactly one clock, and a
# -master_clock chain must reach a primary clock. Both findings warn in the
# summary without changing the set's status; like the master checks they need
# no Yosys, and the attachment case proves the warnings change neither the
# status nor the domain count.
add_test(NAME cli.sdc-generated-clock-chains
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DCLOCK_FIXTURE_BINARY=$<TARGET_FILE:clock_domain_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-sdc-generated-clock-chains
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/sdc_generated_clock_chains.cmake)

# ADR-012 section 4: a false-path endpoint that came from a clock query must
# name a declared clock, and every endpoint is resolved against the design at
# attachment. Both findings are warnings: the path is kept, the set stays
# complete, and neither the hash nor the domain count changes.
add_test(NAME cli.sdc-false-paths
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DCLOCK_FIXTURE_BINARY=$<TARGET_FILE:clock_domain_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-sdc-false-paths
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/sdc_false_paths.cmake)

# G0.3 / ADR-011: c432 run with one worker thread and with four must write
# identical coverage and manifests that differ only in the recorded count. The
# test shares the pinned-Yosys prerequisite with the ISCAS'85 test and is made
# mandatory by GMAX_G0_3_GATE=1 in the gate job.
add_test(NAME cli.threads
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DGMAX_SOURCE_DIR=${CMAKE_SOURCE_DIR}
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-threads
    -DGMAX_REPORTS_DIR=${GMAX_REPORTS_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/threads.cmake)

# G0.7 / architecture 10.4: the 64-lane fault simulator must match the scalar
# reference on every net. Raw faults on all c432 nets are simulated over a fixed
# pattern set and any disagreement fails the test. It shares the pinned-Yosys
# prerequisite with the ISCAS'85 test and is made mandatory by GMAX_G0_7_GATE=1
# in the gate job.
add_test(NAME sim.fault-diff
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DDIFF_BINARY=$<TARGET_FILE:fault_diff>
    -DGMAX_SOURCE_DIR=${CMAKE_SOURCE_DIR}
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/fault-diff
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/fault_diff.cmake)

# G0.2 requires an independent SAT cross-check, not just a second call into
# our own solver. This runs the two c432 smoke cases through Yosys `sat` on a
# two-copy miter and, when GMAX_MINISAT is set, through the pinned MiniSat
# 2.2.1 binary on the same CNFs. Both engines must return the same verdicts.
# The default developer run may omit GMAX_MINISAT and then uses Yosys only;
# GMAX_G0_2_GATE=1 makes MiniSat mandatory so the gate cannot pass on Yosys
# alone.
add_test(NAME cli.sat-smoke
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DGMAX_SOURCE_DIR=${CMAKE_SOURCE_DIR}
    -DPYTHON_EXECUTABLE=${GMAX_PYTHON_EXECUTABLE}
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-sat-smoke
    -DGMAX_REPORTS_DIR=${GMAX_REPORTS_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/sat_smoke.cmake)

# WP-101/WP-102: insert_scan replaces flip-flops with scan cells, stitches eight
# chains over the 64-flop fixture, writes the map/report/netlist/DEF and a clean
# post-insertion DRC result.
add_test(NAME scan.cli
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:scan_fixture>
    -DGMAX_SOURCE_DIR=${CMAKE_SOURCE_DIR}
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/scan-cli
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/scan_cli.cmake)

# WP-101/WP-102: library-independent SE=0 equivalence proof over the 64-flop
# fixture for mux-D, hybrid, dedicated and hybrid-fallback insertion with the
# pinned Yosys, each with a corrupted-netlist control.
add_test(NAME scan.equiv
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:scan_fixture>
    -DGMAX_SOURCE_DIR=${CMAKE_SOURCE_DIR}
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/scan-equiv
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/scan_equiv.cmake)

# WP-513: run_bist runs a built-in or programmable March sequence over the
# built-in small memory model and writes the controller RTL. The process test
# pins the summary, RTL contents, defaults, usage errors and design errors.
add_test(NAME bist.cli
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/bist-cli
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/bist_cli.cmake)

# WP-512: write_collar writes the collar wrapper RTL for one SRAM macro and its
# per-macro gate-count report. The process test pins defaults, custom shape,
# pipeline stages, module names, gate-count lines and error paths.
add_test(NAME collar.cli
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/collar-cli
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/collar_cli.cmake)

# WP-511: read_macro reports one macro metadata document and attaches it to a
# design database, replacing the macro module's BLACKBOX gates with MEMORY.
add_test(NAME macro.cli
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:macro_cli_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/macro-cli
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/read_macro.cmake)

# WP-513: the generated MATS+ and March C- BIST controllers are compiled with
# Icarus Verilog and simulated over a small memory. The clean run must match
# the March engine's CRC-32 signature and a stuck-at cell must raise fail. The
# test registers only when both iverilog and vvp are on PATH.
find_program(GMAX_IVERILOG NAMES iverilog)
find_program(GMAX_VVP NAMES vvp)
# WP-514..WP-516: repair analysis, full-design BIST integration and mode DRC,
# defect-injected verification, memory coverage and ATE vector export.
add_test(NAME bist.extensions
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:bist_design_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/bist-extensions
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/bist_extensions.cmake)

if(GMAX_IVERILOG AND GMAX_VVP)
    add_test(NAME bist.rtl
    COMMAND ${CMAKE_COMMAND}
      -DGMAX_IVERILOG=${GMAX_IVERILOG}
      -DGMAX_VVP=${GMAX_VVP}
      -DFIXTURE_BINARY=$<TARGET_FILE:bist_rtl_fixture>
      -DTESTBENCH=${CMAKE_CURRENT_SOURCE_DIR}/process/bist_controller_tb.v
      -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/bist-rtl
      -P ${CMAKE_CURRENT_SOURCE_DIR}/process/bist_rtl.cmake)
endif()

# WP-501..WP-506: boundary-scan CLI process test: BSR map, BSDL, EXTEST and
# SAMPLE/PRELOAD vectors, boundary-scan DRC with waivers and verification.
add_test(NAME bscan.cli
  COMMAND ${CMAKE_COMMAND}
    -DGMAX_BINARY=$<TARGET_FILE:gmax>
    -DFIXTURE_BINARY=$<TARGET_FILE:bscan_fixture>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/bscan-cli
    -P ${CMAKE_CURRENT_SOURCE_DIR}/process/bscan_cli.cmake)
