# WP-105 slice 2: the greedy merge pass packs compatible patterns and re-grades
# every merge. The fixture has two independent cones with a conflict between them,
# and two faults in each cone, so four detected faults yield four patterns before
# compaction and two after: each merged pattern covers its pair. Coverage and the
# per-fault statuses do not move.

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
    COMMAND "${FIXTURE_BINARY}" static "${WORK_DIR}/design.dfdb" "${WORK_DIR}/design.faults"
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

check_contains("${out}" "detected: 4" "detected count")
check_contains("${out}" "untestable: 0" "untestable count")
check_contains("${out}" "aborted: 0" "aborted count")
check_contains("${out}" "patterns: 2" "merged pattern count")
check_contains("${out}" "merged: 2 refused: 0" "merge diagnostics")

file(READ "${WORK_DIR}/report/coverage.json" coverage)
check_contains("${coverage}"
    "\"counts\":{\"raw\":4,\"collapsed\":4,\"detected\":4,\"untestable\":0,\"aborted\":0,\"raw_detected\":4,\"raw_untestable\":0,\"raw_aborted\":0,\"masked\":0,\"raw_masked\":0}"
    "coverage counts are unchanged")
check_contains("${coverage}" "\"name\":\"n1\",\"stuck\":0,\"status\":\"detected\""
    "the first cone's net fault stays detected")
check_contains("${coverage}" "\"name\":\"y1\",\"stuck\":0,\"status\":\"detected\""
    "the first cone's output fault stays detected")
check_contains("${coverage}" "\"name\":\"n2\",\"stuck\":0,\"status\":\"detected\""
    "the second cone's net fault stays detected")
check_contains("${coverage}" "\"name\":\"y2\",\"stuck\":0,\"status\":\"detected\""
    "the second cone's output fault stays detected")

if(NOT EXISTS "${WORK_DIR}/report/patterns.json")
    message(FATAL_ERROR "the run wrote no patterns.json")
endif()
file(READ "${WORK_DIR}/report/patterns.json" patterns)
check_contains("${patterns}" [=["schema":"gmax-patterns-2"]=] "pattern schema")
check_contains("${patterns}" [=["covers":[0,1]]=] "the first merged pattern covers its pair")
check_contains("${patterns}" [=["covers":[2,3]]=] "the second merged pattern covers its pair")
string(REGEX MATCHALL [=["fault":\{"net":]=] pattern_faults "${patterns}")
list(LENGTH pattern_faults pattern_count)
if(NOT pattern_count EQUAL 2)
    message(FATAL_ERROR "expected two patterns, found ${pattern_count}")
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
    message(FATAL_ERROR "the merged pattern report is not deterministic")
endif()
