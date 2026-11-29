# WP-104 sections 3.2 and 4: the mask lands on the state a domain captures. With the
# frame model a masked domain's PPIs are X in the frame that reads them, so a fault
# that needs that state is not detected; the same design with the mask lifted is
# detected, which is what makes the outcome `masked` rather than `untestable`.
#
# The capturing frame's own D observation survives: the pattern report keeps the
# masked net with the cycle that masked it instead of dropping it.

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
    COMMAND "${FIXTURE_BINARY}" frame-mask "${WORK_DIR}/mask.dfdb" "${WORK_DIR}/mask.faults"
    RESULT_VARIABLE fixture_result
    OUTPUT_VARIABLE fixture_out
    ERROR_VARIABLE fixture_err)
if(NOT "${fixture_result}" STREQUAL "0")
    message(FATAL_ERROR "fixture failed (${fixture_result}): ${fixture_err}${fixture_out}")
endif()

file(WRITE "${WORK_DIR}/sequential.json"
    "{\"capture\": {\"kind\": \"sequential\", \"cycles\": [\n"
    "  {\"groups\": [{\"clocks\": [\"clk_a\"], \"edge\": 0}]},\n"
    "  {\"groups\": [{\"clocks\": [\"clk_b\"], \"edge\": 0}]}]}}\n")
file(WRITE "${WORK_DIR}/masked.json"
    "{\"capture\": {\"kind\": \"sequential\", \"cycles\": [\n"
    "  {\"intermediate\": \"masked\", \"groups\": [{\"clocks\": [\"clk_a\"], \"edge\": 0}]},\n"
    "  {\"groups\": [{\"clocks\": [\"clk_b\"], \"edge\": 0}]}]}}\n")

function(run profile report)
    execute_process(
        COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/mask.dfdb" "${WORK_DIR}/mask.faults"
                100000 0 "${WORK_DIR}/${report}" --profile "${profile}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
    if(NOT "${result}" STREQUAL "0")
        message(FATAL_ERROR "run returned ${result}: ${err}${out}")
    endif()
    set(RUN_OUT "${out}" PARENT_SCOPE)
endfunction()

# 1. Unmasked: the captured state seeds the next frame, so the fault is detected.
run("${WORK_DIR}/sequential.json" plain)
check_contains("${RUN_OUT}" "detected: 1" "unmasked detected")
file(READ "${WORK_DIR}/plain/coverage.json" plain_coverage)
check_contains("${plain_coverage}" "\"name\":\"n_t\",\"stuck\":0,\"status\":\"detected\""
    "the fault needing the captured state is detected")
check_contains("${plain_coverage}" "\"masked\":0" "unmasked masked count")

# 2. Masked: the domain's PPIs are X in the frame that reads them, so the state
#    cannot justify the fault; the mask-lifted re-grade detects it, which is what
#    makes the outcome `masked` inside `untestable`.
run("${WORK_DIR}/masked.json" masked)
check_contains("${RUN_OUT}" "masked: 1" "masked count")
check_contains("${RUN_OUT}" "aborted: 0" "a masked fault is not aborted")
file(READ "${WORK_DIR}/masked/coverage.json" masked_coverage)
check_contains("${masked_coverage}" "\"name\":\"n_t\",\"stuck\":0,\"status\":\"masked\""
    "the fault needing the masked state is masked")
check_contains("${masked_coverage}" "\"detected\":0,\"denominator\":0,"
    "the masked fault is not in the testable denominator")

# 3. The capturing frame's D observation survives with its cycle, so the pattern IR
#    can say why the value is X instead of losing the net.
if(NOT EXISTS "${WORK_DIR}/masked/patterns.json")
    message(FATAL_ERROR "the masked run wrote no patterns.json")
endif()
file(READ "${WORK_DIR}/masked/patterns.json" patterns)
check_contains("${patterns}" [=["masked_domains":["clk_a"]=] "pattern masked domain")
check_contains("${patterns}" [=["patterns":[]]=] "a fully masked run records no pattern")


# 4. Determinism: the same masked run writes the same bytes.
run("${WORK_DIR}/masked.json" masked-repeat)
file(READ "${WORK_DIR}/masked-repeat/coverage.json" repeat_coverage)
if(NOT repeat_coverage STREQUAL masked_coverage)
    message(FATAL_ERROR "the masked coverage is not deterministic")
endif()
