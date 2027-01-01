# WP-105 slice 1: a run with no capture mask records a pattern for every detected
# fault. The plain unmasked run writes patterns.json, prints the pattern and frame
# counts, and records the frame total beside the pattern count in the manifest.
# The fixture's scan-frame procedure has five frames and three detected faults.
# WP-105 slice 2: the three detected faults share one compatible vector, so the
# greedy merge pass packs them into one pattern covering all three; the frame
# total is the procedure's five frames times the one surviving pattern.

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
    COMMAND "${FIXTURE_BINARY}" masked-combinational "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/design.faults"
    RESULT_VARIABLE fixture_result
    OUTPUT_VARIABLE fixture_out
    ERROR_VARIABLE fixture_err)
if(NOT "${fixture_result}" STREQUAL "0")
    message(FATAL_ERROR "fixture failed (${fixture_result}): ${fixture_err}${fixture_out}")
endif()

execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/design.dfdb" "${WORK_DIR}/design.faults"
            100000 0 "${WORK_DIR}/report"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "run_atpg returned ${result}: ${err}${out}")
endif()

check_contains("${out}" "detected: 3" "unmasked detected count")
check_contains("${out}" "patterns: 1" "unmasked pattern count")
check_contains("${out}" "frames: 5" "unmasked frame count")
check_contains("${out}" "merged: 2 refused: 0" "merge diagnostics")
check_contains("${out}" "pattern report: '" "pattern report line")
check_contains("${out}" "run manifest: '" "run manifest line")

if(NOT EXISTS "${WORK_DIR}/report/patterns.json")
    message(FATAL_ERROR "an unmasked run wrote no patterns.json")
endif()
file(READ "${WORK_DIR}/report/patterns.json" patterns)
check_contains("${patterns}" [=["schema":"gmax-patterns-2"]=] "pattern schema")
check_contains("${patterns}" [=["masked_domains":[]=] "no masked domains")
check_contains("${patterns}" "\"covers\":[" "pattern covers list")
check_contains("${patterns}" [=["covers":[0,1,3]]=] "the merged pattern covers all three faults")
check_contains("${patterns}" [=["masked":null]=] "unmasked observations")
check_contains("${patterns}" "\"name\":\"q_a0\"" "unmasked observation point")

file(READ "${WORK_DIR}/report/manifest.json" manifest)
check_contains("${manifest}" "gmax-run-manifest-5" "manifest schema")
check_contains("${manifest}" [=["patterns":{"path":]=] "manifest pattern report")
check_contains("${manifest}" [=["algorithm":"crc32","count":1,"frames":5}]=]
    "manifest pattern count and frames")

# Determinism: a second run in the same directory writes the same pattern bytes.
execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/design.dfdb" "${WORK_DIR}/design.faults"
            100000 0 "${WORK_DIR}/report"
    RESULT_VARIABLE repeat_result
    OUTPUT_VARIABLE repeat_out
    ERROR_VARIABLE repeat_err)
if(NOT "${repeat_result}" STREQUAL "0")
    message(FATAL_ERROR "repeat run returned ${repeat_result}: ${repeat_err}${repeat_out}")
endif()
file(READ "${WORK_DIR}/report/patterns.json" repeat_patterns)
if(NOT "${repeat_patterns}" STREQUAL "${patterns}")
    message(FATAL_ERROR "the unmasked pattern report is not deterministic")
endif()
