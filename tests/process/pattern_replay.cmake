# ADR-010/ADR-013: a masked run's pattern report must replay. This check reads
# patterns.json back, drives the recorded inputs through the scalar simulator,
# and compares only the observations the mask left unmasked.
#
# Two designs pin both sides of the documented limit. The masked combinational
# design detects a fault from the drive plane alone, so its pattern replays and
# the check passes. The masked sequential design's surviving detection reads a
# state element's output, which this IR slice records no seed for, so the check
# fails loudly with `needs state seeding` instead of counting the pattern as
# replayable.

foreach(required GMAX_BINARY FIXTURE_BINARY REPLAY_BINARY WORK_DIR)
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
    COMMAND "${FIXTURE_BINARY}" masked-combinational "${WORK_DIR}/comb.dfdb" "${WORK_DIR}/comb.faults"
    RESULT_VARIABLE comb_fixture
    OUTPUT_VARIABLE comb_fixture_out
    ERROR_VARIABLE comb_fixture_err)
if(NOT "${comb_fixture}" STREQUAL "0")
    message(FATAL_ERROR "masked combinational fixture failed: ${comb_fixture_err}${comb_fixture_out}")
endif()
execute_process(
    COMMAND "${FIXTURE_BINARY}" masking "${WORK_DIR}/seq.dfdb" "${WORK_DIR}/seq.faults"
    RESULT_VARIABLE seq_fixture
    OUTPUT_VARIABLE seq_fixture_out
    ERROR_VARIABLE seq_fixture_err)
if(NOT "${seq_fixture}" STREQUAL "0")
    message(FATAL_ERROR "sequential fixture failed: ${seq_fixture_err}${seq_fixture_out}")
endif()

file(WRITE "${WORK_DIR}/masked.json"
    "{\"capture\": {\"kind\": \"sequential\", \"cycles\": [\n"
    "  {\"intermediate\": \"masked\", \"groups\": [{\"clocks\": [\"clk_a\"], \"edge\": 0}]},\n"
    "  {\"groups\": [{\"clocks\": [\"clk_b\"], \"edge\": 0}]}]}}\n")

function(run_atpg design faults report)
    file(REMOVE_RECURSE "${report}")
    execute_process(
        COMMAND "${GMAX_BINARY}" run_atpg "${design}" "${faults}" 100000 0 "${report}"
                --profile "${WORK_DIR}/masked.json"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
    if(NOT "${result}" STREQUAL "0")
        message(FATAL_ERROR "run_atpg ${design} returned ${result}: ${err}${out}")
    endif()
    set(RUN_OUT "${out}" PARENT_SCOPE)
endfunction()

# 1. The combinational detection replays: the drive plane carries every value the
#    detection needs, and only q_c is compared because q_a0 is masked.
run_atpg("${WORK_DIR}/comb.dfdb" "${WORK_DIR}/comb.faults" "${WORK_DIR}/comb-report")
check_contains("${RUN_OUT}" "patterns: 1" "the masked combinational run records a pattern")
if(NOT EXISTS "${WORK_DIR}/comb-report/patterns.json")
    message(FATAL_ERROR "the masked combinational run wrote no patterns.json")
endif()
execute_process(
    COMMAND "${REPLAY_BINARY}" "${WORK_DIR}/comb.dfdb" "${WORK_DIR}/comb-report/patterns.json"
    RESULT_VARIABLE comb_replay
    OUTPUT_VARIABLE comb_replay_out
    ERROR_VARIABLE comb_replay_err)
if(NOT "${comb_replay}" STREQUAL "0")
    message(FATAL_ERROR "the combinational pattern did not replay (${comb_replay}): ${comb_replay_err}")
endif()
check_contains("${comb_replay_err}" "fault n_c: detected" "the combinational fault replays")
check_contains("${comb_replay_err}" "replayed: 1 detected: 1 needs_state: 0 failed: 0"
    "the replay summary")

# 2. The sequential detection needs a state seed, and the check says so loudly
#    instead of reporting success. This is the documented gap, enforced here.
run_atpg("${WORK_DIR}/seq.dfdb" "${WORK_DIR}/seq.faults" "${WORK_DIR}/seq-report")
check_contains("${RUN_OUT}" "patterns: 1" "the masked sequential run records a pattern")
execute_process(
    COMMAND "${REPLAY_BINARY}" "${WORK_DIR}/seq.dfdb" "${WORK_DIR}/seq-report/patterns.json"
    RESULT_VARIABLE seq_replay
    OUTPUT_VARIABLE seq_replay_out
    ERROR_VARIABLE seq_replay_err)
if(NOT "${seq_replay}" STREQUAL "2")
    message(FATAL_ERROR
        "a state-seeded pattern must fail the replay with 2, got ${seq_replay}: ${seq_replay_err}")
endif()
check_contains("${seq_replay_err}" "fault n_b: needs state seeding"
    "the sequential pattern names the missing seed")
check_contains("${seq_replay_err}" "this pattern IR slice records none"
    "the replay explains the documented limit")

# 3. A pattern whose fault sits on primary-input logic but whose only unmasked
#    observation is a state element's output. The fault site is known from the
#    drive, so a fault-site test called this `undetected`; the record cannot
#    compare q_d without seeding the flop, so the replay must say so. The pattern
#    is hand-written because the structural engine stops at a state element and
#    cannot produce this shape until scan frames exist.
execute_process(
    COMMAND "${FIXTURE_BINARY}" masked-crossing "${WORK_DIR}/crossing.dfdb"
            "${WORK_DIR}/crossing.faults"
    RESULT_VARIABLE crossing_fixture
    OUTPUT_VARIABLE crossing_fixture_out
    ERROR_VARIABLE crossing_fixture_err)
if(NOT "${crossing_fixture}" STREQUAL "0")
    message(FATAL_ERROR "masked crossing fixture failed: ${crossing_fixture_err}${crossing_fixture_out}")
endif()
run_atpg("${WORK_DIR}/crossing.dfdb" "${WORK_DIR}/crossing.faults" "${WORK_DIR}/crossing-report")
check_contains("${RUN_OUT}" "patterns: 0" "the crossing design has no detectable fault")
file(WRITE "${WORK_DIR}/crossing-pattern.json"
    "{\"schema\":\"gmax-patterns-2\",\"capture\":{\"hash\":\"00000000\","
    "\"masked_domains\":[\"clk_a\"]},\"patterns\":[{\"id\":1,"
    "\"fault\":{\"name\":\"n_d\",\"stuck\":0},\"cycle\":1,\"group\":0,"
    "\"drive\":[{\"name\":\"clk_a\",\"value\":\"x\"},{\"name\":\"clk_b\",\"value\":\"x\"},"
    "{\"name\":\"a\",\"value\":\"1\"},{\"name\":\"b\",\"value\":\"1\"}],"
    "\"observations\":[{\"name\":\"q_a0\",\"expected\":\"x\",\"masked\":{\"cycle\":0}},"
    "{\"name\":\"q_d\",\"expected\":\"x\",\"masked\":null}]}]}")
execute_process(
    COMMAND "${REPLAY_BINARY}" "${WORK_DIR}/crossing.dfdb" "${WORK_DIR}/crossing-pattern.json"
    RESULT_VARIABLE crossing_replay
    OUTPUT_VARIABLE crossing_replay_out
    ERROR_VARIABLE crossing_replay_err)
if(NOT "${crossing_replay}" STREQUAL "2")
    message(FATAL_ERROR
        "an unknown downstream observation must fail with 2, got ${crossing_replay}: ${crossing_replay_err}")
endif()
check_contains("${crossing_replay_err}" "fault n_d: needs state seeding"
    "the known fault with an unknown observation needs a seed")
check_contains("${crossing_replay_err}" "observation 'q_d' unknown"
    "the replay names the observation that needs the seed")

# 4. A pattern whose detection needs a loaded PPI seed. The masked clk_a element is
#    beside a clk_b scan cell that the load frame seeds and the primary output
#    reads, so the recorded PPI value makes the pattern replay as detected instead
#    of needing state seeding.
execute_process(
    COMMAND "${FIXTURE_BINARY}" masked-seeded "${WORK_DIR}/seeded.dfdb"
            "${WORK_DIR}/seeded.faults"
    RESULT_VARIABLE seeded_fixture
    OUTPUT_VARIABLE seeded_fixture_out
    ERROR_VARIABLE seeded_fixture_err)
if(NOT "${seeded_fixture}" STREQUAL "0")
    message(FATAL_ERROR "masked seeded fixture failed: ${seeded_fixture_err}${seeded_fixture_out}")
endif()
run_atpg("${WORK_DIR}/seeded.dfdb" "${WORK_DIR}/seeded.faults" "${WORK_DIR}/seeded-report")
check_contains("${RUN_OUT}" "patterns: 1" "the masked seeded run records a pattern")
file(READ "${WORK_DIR}/seeded-report/patterns.json" seeded_patterns)
check_contains("${seeded_patterns}" "\"ppi\":[{\"name\":\"n_s\",\"value\":\"1\"}]"
    "the pattern records the PPI value the search seeded")
execute_process(
    COMMAND "${REPLAY_BINARY}" "${WORK_DIR}/seeded.dfdb" "${WORK_DIR}/seeded-report/patterns.json"
    RESULT_VARIABLE seeded_replay
    OUTPUT_VARIABLE seeded_replay_out
    ERROR_VARIABLE seeded_replay_err)
if(NOT "${seeded_replay}" STREQUAL "0")
    message(FATAL_ERROR
        "a PPI-seeded pattern must replay as detected, got ${seeded_replay}: ${seeded_replay_err}")
endif()
check_contains("${seeded_replay_err}" "fault n_t: detected"
    "the state-seeded fault replays")
check_contains("${seeded_replay_err}" "replayed: 1 detected: 1 needs_state: 0 failed: 0"
    "the state-seeded replay summary")
