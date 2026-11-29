# WP-104 section 3.2: a mapped scan cell is a pseudo-primary input the load frame
# seeds, so a fault behind its Q is reachable. The two fixtures are the same logic
# sampled by a scan cell and by an ordinary flop; the fault needs the sampled value
# to be 1, which only a seeded PPI can justify. Without seeding -- the flop design,
# whose Q is an unknown state element -- the fault is untestable, so the test fails
# if seeding is silently skipped.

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

function(build_and_run mode report)
    execute_process(
        COMMAND "${FIXTURE_BINARY}" "${mode}" "${WORK_DIR}/${mode}.dfdb"
                "${WORK_DIR}/${mode}.faults"
        RESULT_VARIABLE fixture_result
        OUTPUT_VARIABLE fixture_out
        ERROR_VARIABLE fixture_err)
    if(NOT "${fixture_result}" STREQUAL "0")
        message(FATAL_ERROR "${mode} fixture failed (${fixture_result}): ${fixture_err}${fixture_out}")
    endif()
    execute_process(
        COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/${mode}.dfdb"
                "${WORK_DIR}/${mode}.faults" 100000 0 "${WORK_DIR}/${report}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
    if(NOT "${result}" STREQUAL "0")
        message(FATAL_ERROR "${mode} run returned ${result}: ${err}${out}")
    endif()
    set(RUN_OUT "${out}" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

# 1. A seeded PPI makes the fault reachable.
build_and_run(frame-seed seeded)
check_contains("${RUN_OUT}" "detected: 1" "seeded detected")
file(READ "${WORK_DIR}/seeded/coverage.json" seeded_coverage)
check_contains("${seeded_coverage}" "\"name\":\"n_t\",\"stuck\":0,\"status\":\"detected\""
    "the fault behind the seeded PPI is detected")

# 2. The same design with an ordinary flop instead of the scan cell: nothing loads
#    it, so the state is X and the fault is untestable.
build_and_run(frame-unseeded unseeded)
check_contains("${RUN_OUT}" "untestable: 1" "unseeded untestable")
file(READ "${WORK_DIR}/unseeded/coverage.json" unseeded_coverage)
check_contains("${unseeded_coverage}" "\"name\":\"n_t\",\"stuck\":0,\"status\":\"untestable\""
    "an unseeded state element leaves the fault untestable")
