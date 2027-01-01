# WP-105 slice 3: the absorb pass packs a pair of detected faults that the merge
# pass left apart. The fixture's two faults share one capture frame but their
# individual patterns fix conflicting values of `x`, so merge leaves two patterns;
# absorb re-searches the second fault under the first pattern's fixed values and
# reaches one pattern covering both. Coverage and the per-fault statuses do not move.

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
    COMMAND "${FIXTURE_BINARY}" dynamic "${WORK_DIR}/design.dfdb" "${WORK_DIR}/design.faults"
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

check_contains("${out}" "detected: 2" "detected count")
check_contains("${out}" "untestable: 0" "untestable count")
check_contains("${out}" "aborted: 0" "aborted count")
check_contains("${out}" "merged: 0 refused: 0" "merge diagnostics")
check_contains("${out}" "absorbed: 1" "absorb diagnostics")
check_contains("${out}" "patterns: 1" "absorbed pattern count")

file(READ "${WORK_DIR}/report/coverage.json" coverage)
check_contains("${coverage}"
    "\"counts\":{\"raw\":2,\"collapsed\":2,\"detected\":2,\"untestable\":0,\"aborted\":0,\"raw_detected\":2,\"raw_untestable\":0,\"raw_aborted\":0,\"masked\":0,\"raw_masked\":0}"
    "coverage counts are unchanged")
check_contains("${coverage}" "\"name\":\"nC\",\"stuck\":0,\"status\":\"detected\""
    "the x=1 cone's fault stays detected")
check_contains("${coverage}" "\"name\":\"n2\",\"stuck\":0,\"status\":\"detected\""
    "the n2 fault stays detected")

if(NOT EXISTS "${WORK_DIR}/report/patterns.json")
    message(FATAL_ERROR "the run wrote no patterns.json")
endif()
file(READ "${WORK_DIR}/report/patterns.json" patterns)
check_contains("${patterns}" [=["schema":"gmax-patterns-2"]=] "pattern schema")
check_contains("${patterns}" [=["covers":[0,1]]=] "the absorbed pattern covers both faults")
string(REGEX MATCHALL [=["fault":\{"net":]=] pattern_faults "${patterns}")
list(LENGTH pattern_faults pattern_count)
if(NOT pattern_count EQUAL 1)
    message(FATAL_ERROR "expected one pattern, found ${pattern_count}")
endif()

# Determinism: a second run in the same directory writes the same bytes.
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
    message(FATAL_ERROR "the absorbed pattern report is not deterministic")
endif()
