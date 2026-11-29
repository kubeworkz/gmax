# WP-104 section 4: a scan cell's data input is an observation in the capture
# frame. The fixture's only combinational path out of `n_d` is the scan cell that
# samples it, so under the old primary-output list the fault had no observation
# point and the SAT/PODEM engines classified it untestable; with the frame model's
# capture list it is an observation and the fault is detected.
#
# The manifest also names the chain map the observation set came from, with the
# provenance flag a derived map carries until WP-102 lands.

foreach(required GMAX_BINARY FIXTURE_BINARY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

function(check_contains text needle label)
    string(FIND "${text}" "${needle}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "${label}: missing '${needle}' in:\n${text}")
    endif()
endfunction()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

execute_process(
    COMMAND "${FIXTURE_BINARY}" frame-observation "${WORK_DIR}/frame.dfdb"
            "${WORK_DIR}/frame.faults"
    RESULT_VARIABLE fixture_result
    OUTPUT_VARIABLE fixture_out
    ERROR_VARIABLE fixture_err)
if(NOT "${fixture_result}" STREQUAL "0")
    message(FATAL_ERROR "fixture failed (${fixture_result}): ${fixture_err}${fixture_out}")
endif()

execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/frame.dfdb" "${WORK_DIR}/frame.faults"
            100000 0 "${WORK_DIR}/report"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "run_atpg returned ${result}: ${err}${out}")
endif()

# Both faults are detected: the D-input fault through the capture-frame observation
# and the scan cell's own output fault through the primary output it drives.
check_contains("${out}" "detected: 2" "detected count")
check_contains("${out}" "untestable: 0" "untestable count")

file(READ "${WORK_DIR}/report/coverage.json" coverage)
check_contains("${coverage}" "\"name\":\"n_d\",\"stuck\":0,\"status\":\"detected\""
    "the D-input fault is detected")
check_contains("${coverage}" "\"name\":\"n_q\",\"stuck\":0,\"status\":\"detected\""
    "the cell output fault is detected")

# WP-104: the map that produced the observation set is a run input, recorded with
# its hash and whether it was derived.
file(READ "${WORK_DIR}/report/manifest.json" manifest)
check_contains("${manifest}" "\"scan_map\":{\"hash\":\"" "manifest chain map hash")
check_contains("${manifest}" "\"algorithm\":\"crc32\",\"derived\":true" "manifest map derived")

# Determinism: the same design and inputs produce the same report bytes.
execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/frame.dfdb" "${WORK_DIR}/frame.faults"
            100000 0 "${WORK_DIR}/repeat"
    RESULT_VARIABLE repeat_result
    OUTPUT_VARIABLE repeat_out)
if(NOT "${repeat_result}" STREQUAL "0")
    message(FATAL_ERROR "repeat run returned ${repeat_result}: ${repeat_out}")
endif()
file(READ "${WORK_DIR}/repeat/coverage.json" repeat_coverage)
if(NOT repeat_coverage STREQUAL coverage)
    message(FATAL_ERROR "the coverage report is not deterministic")
endif()
