# WP-2xx ATPG extension process check: full-design ATPG over an attached SRAM
# macro, test compression, transition-delay ATPG with launch/capture clocking,
# WGL and tester cycle/timing export, independent fault simulation and the
# uncovered-fault list.

foreach(required GMAX_BINARY FIXTURE_BINARY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

set(database "${WORK_DIR}/full.dfdb")
set(faults "${WORK_DIR}/full.faults")
set(report_dir "${WORK_DIR}/report")
set(transition_dir "${WORK_DIR}/transition")
set(los_dir "${WORK_DIR}/los")

execute_process(
    COMMAND "${FIXTURE_BINARY}" "${database}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE fixture_out
    ERROR_VARIABLE fixture_err)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "fixture failed (${result}): ${fixture_err}${fixture_out}")
endif()

execute_process(
    COMMAND "${GMAX_BINARY}" write_faults "${database}" "${faults}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "write_faults returned ${result}: ${err}")
endif()
if(NOT out MATCHES "raw faults: 28" OR NOT out MATCHES "collapsed faults: 24")
    message(FATAL_ERROR "unexpected full-design fault counts: ${out}")
endif()
if(NOT out MATCHES "memory gates: 1"
   OR NOT out MATCHES "memory array excluded: 16 bits \\(MEMORY_ARRAY\\)")
    message(FATAL_ERROR "missing SRAM exclusion report: ${out}")
endif()

# Stuck-at ATPG with the memory cut produces complete coverage, compression
# and every export artifact. The independent fault simulation must agree.
execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${database}" "${faults}" 100000 0
            "${report_dir}" --compression xor
            --compression-channels 2 --compression-outputs 2
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "run_atpg returned ${result}: ${err}${out}")
endif()
if(NOT out MATCHES "coverage collapsed: 24/24")
    message(FATAL_ERROR "SRAM full-design stuck-at coverage is not complete: ${out}")
endif()
if(NOT out MATCHES "fault simulation: .* detected 24/24")
    message(FATAL_ERROR "independent fault simulation disagrees with ATPG: ${out}")
endif()
if(NOT out MATCHES "uncovered faults: .* count 0")
    message(FATAL_ERROR "expected an empty uncovered list: ${out}")
endif()
if(NOT out MATCHES "compressed patterns:")
    message(FATAL_ERROR "missing compression report line: ${out}")
endif()
foreach(artifact patterns.stil patterns.wgl patterns.tester
                 faultsim.json uncovered.txt compression.json coverage.json manifest.json)
    if(NOT EXISTS "${report_dir}/${artifact}")
        message(FATAL_ERROR "missing report artifact ${artifact}")
    endif()
    file(SIZE "${report_dir}/${artifact}" size)
    if(size EQUAL 0 AND NOT "${artifact}" STREQUAL "uncovered.txt")
        message(FATAL_ERROR "empty report artifact ${artifact}")
    endif()
endforeach()
file(READ "${report_dir}/patterns.wgl" wgl)
if(NOT wgl MATCHES "WGL")
    message(FATAL_ERROR "WGL writer output has no WGL header")
endif()
file(READ "${report_dir}/patterns.tester" tester)
if(NOT tester MATCHES "cycle")
    message(FATAL_ERROR "tester writer output has no cycle records")
endif()
file(READ "${report_dir}/compression.json" compression)
if(NOT compression MATCHES "\"channels\":2")
    message(FATAL_ERROR "compression channels option was not applied: ${compression}")
endif()
file(READ "${report_dir}/manifest.json" manifest)
if(NOT manifest MATCHES "\"fault_simulation\""
   OR NOT manifest MATCHES "\"wgl\""
   OR NOT manifest MATCHES "\"tester\""
   OR NOT manifest MATCHES "\"compression\"")
    message(FATAL_ERROR "manifest does not name the new artifacts: ${manifest}")
endif()

# Transition-delay ATPG: launch-off-capture with an explicit clock and period,
# two-cycle timing sets, independent fault simulation and full coverage.
execute_process(
    COMMAND "${GMAX_BINARY}" run_transition_atpg "${database}"
            "${transition_dir}" --mode loc --clock mem_clk --period 20
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "run_transition_atpg returned ${result}: ${err}${out}")
endif()
if(NOT out MATCHES "mode: loc"
   OR NOT out MATCHES "launch clock: mem_clk edge 0"
   OR NOT out MATCHES "capture clock: mem_clk edge 20")
    message(FATAL_ERROR "missing launch/capture clocking: ${out}")
endif()
if(NOT out MATCHES "transition faults: 28"
   OR NOT out MATCHES "transition coverage: 28/28")
    message(FATAL_ERROR "SRAM full-design transition coverage is not complete: ${out}")
endif()
foreach(artifact transition.json patterns.stil patterns.wgl patterns.tester
                 faultsim.json uncovered.txt)
    if(NOT EXISTS "${transition_dir}/${artifact}")
        message(FATAL_ERROR "missing transition artifact ${artifact}")
    endif()
    file(SIZE "${transition_dir}/${artifact}" size)
    if(size EQUAL 0 AND NOT "${artifact}" STREQUAL "uncovered.txt")
        message(FATAL_ERROR "empty transition artifact ${artifact}")
    endif()
endforeach()
file(READ "${transition_dir}/transition.json" report)
if(NOT report MATCHES "\"mode\":\"loc\""
   OR NOT report MATCHES "\"launch_clock\":\"mem_clk\""
   OR NOT report MATCHES "\"capture_clock\":\"mem_clk\""
   OR NOT report MATCHES "\"period\":20")
    message(FATAL_ERROR "transition report has wrong procedure: ${report}")
endif()
file(READ "${transition_dir}/faultsim.json" faultsim)
if(NOT faultsim MATCHES "\"fault_model\":\"transition\""
   OR NOT faultsim MATCHES "\"total_faults\":28"
   OR NOT faultsim MATCHES "\"detected_faults\":28")
    message(FATAL_ERROR "transition fault simulation report is wrong: ${faultsim}")
endif()

# Launch-off-shift uses a separate capture clock by default.
execute_process(
    COMMAND "${GMAX_BINARY}" run_transition_atpg "${database}"
            "${los_dir}" --mode los --clock scan_clk --period 50
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "run_transition_atpg --mode los returned ${result}: ${err}${out}")
endif()
if(NOT out MATCHES "mode: los"
   OR NOT out MATCHES "launch clock: scan_clk edge 0"
   OR NOT out MATCHES "capture clock: clk_capture edge 50")
    message(FATAL_ERROR "wrong launch-off-shift clocking: ${out}")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
