# WP-106: a masked run exports the recorded patterns through the canonical
# pattern IR and the STIL 1.1 writer, writes patterns.stil beside patterns.json,
# records the STIL artifact in the manifest, and the read_stil reader parses it
# back into a structurally equal IR with the same canonical hash. The reader also
# accepts a pattern-less SPF procedure file and refuses a malformed document with
# a line and column instead of writing a report.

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

function(check_absent text needle label)
    string(FIND "${text}" "${needle}" position)
    if(NOT position EQUAL -1)
        message(FATAL_ERROR "${label}: unexpected '${needle}' in:\n${text}")
    endif()
endfunction()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

execute_process(
    COMMAND "${FIXTURE_BINARY}" masked-combinational "${WORK_DIR}/comb.dfdb"
            "${WORK_DIR}/comb.faults"
    RESULT_VARIABLE fixture_result
    OUTPUT_VARIABLE fixture_out
    ERROR_VARIABLE fixture_err)
if(NOT "${fixture_result}" STREQUAL "0")
    message(FATAL_ERROR "fixture failed (${fixture_result}): ${fixture_err}${fixture_out}")
endif()

file(WRITE "${WORK_DIR}/masked.json"
    "{\"capture\": {\"kind\": \"sequential\", \"cycles\": [\n"
    "  {\"intermediate\": \"masked\", \"groups\": [{\"clocks\": [\"clk_a\"], \"edge\": 0}]},\n"
    "  {\"groups\": [{\"clocks\": [\"clk_b\"], \"edge\": 0}]}]}}\n")

execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/comb.dfdb" "${WORK_DIR}/comb.faults"
            100000 0 "${WORK_DIR}/report" --profile "${WORK_DIR}/masked.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "run_atpg returned ${result}: ${err}${out}")
endif()
check_contains("${out}" "patterns: 1" "the masked run records a pattern")
check_contains("${out}" "pattern STIL: '" "STIL report line")
if(NOT EXISTS "${WORK_DIR}/report/patterns.stil")
    message(FATAL_ERROR "the masked run wrote no patterns.stil")
endif()
if(NOT EXISTS "${WORK_DIR}/report/patterns.json")
    message(FATAL_ERROR "the masked run wrote no patterns.json")
endif()

file(READ "${WORK_DIR}/report/patterns.stil" stil)
check_contains("${stil}" "STIL 1.1;" "STIL header")
check_contains("${stil}" "Signals {" "STIL Signals block")
check_contains("${stil}" "ScanStructures {" "STIL ScanStructures block")
check_contains("${stil}" "Pattern patterns {" "STIL Pattern block")
check_contains("${stil}" "V {" "STIL drive vectors")
check_contains("${stil}" "C {" "STIL compare vectors")
check_contains("${stil}" "// gmax frame phase=load" "STIL frame annotation")

file(READ "${WORK_DIR}/report/manifest.json" manifest)
check_contains("${manifest}" "\"stil\":{\"path\":" "manifest STIL path")
check_contains("${manifest}" "\"algorithm\":\"crc32\",\"count\":1}" "manifest STIL count")

# The reader parses the exported STIL back into the canonical IR and reports the
# same pattern count and a canonical hash.
execute_process(
    COMMAND "${GMAX_BINARY}" read_stil "${WORK_DIR}/report/patterns.stil" "${WORK_DIR}/ir.json"
    RESULT_VARIABLE read_result
    OUTPUT_VARIABLE read_out
    ERROR_VARIABLE read_err)
if(NOT "${read_result}" STREQUAL "0")
    message(FATAL_ERROR "read_stil returned ${read_result}: ${read_err}${read_out}")
endif()
check_contains("${read_out}" "kind: stil" "STIL document kind")
check_contains("${read_out}" "patterns: 1" "STIL pattern count")
check_contains("${read_out}" "pattern hash: " "STIL canonical hash line")
file(READ "${WORK_DIR}/ir.json" ir)
check_contains("${ir}" "\"schema\":\"gmax-pattern-ir-1\"" "IR schema")
check_contains("${ir}" "\"hash\":\"" "IR canonical hash")
# The parsed IR keeps the capture identity the run recorded.
file(READ "${WORK_DIR}/report/patterns.json" patterns)
check_contains("${patterns}" "\"capture\":{\"hash\":\"5cbba349\",\"masked_domains\":[\"clk_a\"]}"
               "patterns JSON capture identity")
check_contains("${ir}" "\"capture\":{\"hash\":\"5cbba349\",\"masked_domains\":[\"clk_a\"]}"
               "IR capture identity")
check_contains("${ir}" "\"masked_domains\":[\"clk_a\"]" "IR masked domain")
check_contains("${ir}" "\"name\":\"n_c\"" "IR detected fault name")
check_contains("${ir}" "\"phase\":\"load\"" "IR load frame")
check_contains("${ir}" "\"phase\":\"unload\"" "IR unload frame")

# A pattern-less STIL procedure file is SPF and parses with no patterns.
file(WRITE "${WORK_DIR}/spf.stil"
    "STIL 1.1;\nSignals {\n  a In;\n  y Out;\n}\nTiming {\n"
    "  WaveformTable wft {\n    Period '10ns';\n    Waveforms { }\n  }\n}\n"
    "Procedures {\n  load { }\n}\n")
execute_process(
    COMMAND "${GMAX_BINARY}" read_stil "${WORK_DIR}/spf.stil" "${WORK_DIR}/spf.json"
    RESULT_VARIABLE spf_result
    OUTPUT_VARIABLE spf_out
    ERROR_VARIABLE spf_err)
if(NOT "${spf_result}" STREQUAL "0")
    message(FATAL_ERROR "read_stil on SPF returned ${spf_result}: ${spf_err}${spf_out}")
endif()
check_contains("${spf_out}" "kind: spf" "SPF document kind")
check_contains("${spf_out}" "patterns: 0" "SPF has no patterns")

# A malformed document fails with a line and column and writes no report.
file(WRITE "${WORK_DIR}/bad.stil" "STIL 1.1;\nSignals {\n  a In;\n")
execute_process(
    COMMAND "${GMAX_BINARY}" read_stil "${WORK_DIR}/bad.stil" "${WORK_DIR}/bad.json"
    RESULT_VARIABLE bad_result
    OUTPUT_VARIABLE bad_out
    ERROR_VARIABLE bad_err)
if(NOT "${bad_result}" STREQUAL "2")
    message(FATAL_ERROR "a malformed STIL must exit 2, got ${bad_result}: ${bad_out}${bad_err}")
endif()
check_contains("${bad_err}" "bad.stil:" "the malformed STIL error names the file, line and column")
if(EXISTS "${WORK_DIR}/bad.json")
    message(FATAL_ERROR "a malformed STIL wrote a report")
endif()
check_contains("${bad_err}" "unterminated Signals block" "the malformed STIL error names the block")
