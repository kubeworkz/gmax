# WP-511: the read_macro command reports one macro metadata document and can
# attach it to a design database with --design/--output. The process test pins
# the report-only output, the attachment summary and untouched input database,
# and the usage (exit 1) and design (exit 2) errors.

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

function(expect_exit result expected label err out)
    if(NOT "${result}" STREQUAL "${expected}")
        message(FATAL_ERROR
            "${label}: expected exit ${expected}, got ${result}: ${err}${out}")
    endif()
endfunction()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

set(design "${WORK_DIR}/design.dfdb")
execute_process(
    COMMAND "${FIXTURE_BINARY}" "${design}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "fixture" "${err}" "${out}")

file(WRITE "${WORK_DIR}/macro.json" [=[
{
  "name": "sram_a",
  "address_bits": 2,
  "data_bits": 4,
  "pins": {
    "clock": "clk",
    "enable": "en",
    "write_enable": "we",
    "address": "addr",
    "write_data": "wdata",
    "read_data": "rdata"
  }
}
]=])

# 1. Report only: metadata prints, no database is written.
execute_process(
    COMMAND "${GMAX_BINARY}" read_macro "${WORK_DIR}/macro.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "report-only read_macro" "${err}" "${out}")
check_contains("${out}" "macro: sram_a" "macro name line")
check_contains("${out}" "shape: 2 address bits x 4 data bits" "macro shape line")
check_contains("${out}" "pins: clk en we addr wdata rdata" "macro pin line")
string(FIND "${out}" "wrote '" wrote_position)
if(NOT wrote_position EQUAL -1)
    message(FATAL_ERROR "report-only read_macro reported a database write:\n${out}")
endif()

# 2. Attach: the macro module's BLACKBOX gate becomes MEMORY and the input
# database is not overwritten.
file(SHA256 "${design}" input_hash_before)
set(attached "${WORK_DIR}/attached.dfdb")
execute_process(
    COMMAND "${GMAX_BINARY}" read_macro "${WORK_DIR}/macro.json"
            --design "${design}" --output "${attached}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "attach read_macro" "${err}" "${out}")
check_contains("${out}" "macro: sram_a" "attach macro name line")
check_contains("${out}" "instances: 1" "attach instance count")
check_contains("${out}" "memory gates: 1" "attach memory gate count")
check_contains("${out}" "wrote '${attached}'" "attach output line")
if(NOT EXISTS "${attached}")
    message(FATAL_ERROR "the attach run wrote no database")
endif()
file(SHA256 "${design}" input_hash_after)
if(NOT "${input_hash_before}" STREQUAL "${input_hash_after}")
    message(FATAL_ERROR "read_macro changed its input database")
endif()

# 3. Attaching the same macro to the attached database is refused.
execute_process(
    COMMAND "${GMAX_BINARY}" read_macro "${WORK_DIR}/macro.json"
            --design "${attached}" --output "${WORK_DIR}/again.dfdb"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "duplicate attach" "${err}" "${out}")
check_contains("${err}" "memory macro 'sram_a' is already attached" "duplicate attach error")
if(EXISTS "${WORK_DIR}/again.dfdb")
    message(FATAL_ERROR "a refused attach wrote an output database")
endif()

# 4. Usage errors: --design and --output must be supplied together and must not
# name the same file.
execute_process(
    COMMAND "${GMAX_BINARY}" read_macro "${WORK_DIR}/macro.json" --design "${design}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "design without output" "${err}" "${out}")
check_contains("${err}" "read_macro needs --design and --output together"
    "design/output pair error")
execute_process(
    COMMAND "${GMAX_BINARY}" read_macro "${WORK_DIR}/macro.json"
            --design "${design}" --output "${design}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "same design and output" "${err}" "${out}")
check_contains("${err}" "read_macro never overwrites its input database" "same path error")
file(SHA256 "${design}" input_hash_same)
if(NOT "${input_hash_before}" STREQUAL "${input_hash_same}")
    message(FATAL_ERROR "a refused same-path read_macro changed the database")
endif()

# 5. Design errors: unreadable/malformed macro files, a missing design, and a
# macro module that is not in the design.
execute_process(
    COMMAND "${GMAX_BINARY}" read_macro "${WORK_DIR}/missing.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "missing macro file" "${err}" "${out}")
check_contains("${err}" "cannot read macro file" "missing macro file error")
file(WRITE "${WORK_DIR}/bad.json"
    "{\"name\":\"bad\",\"address_bits\":0,\"data_bits\":4}\n")
execute_process(
    COMMAND "${GMAX_BINARY}" read_macro "${WORK_DIR}/bad.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "malformed macro file" "${err}" "${out}")
check_contains("${err}" "bad.json: field 'address_bits' must be in 1..24"
    "malformed macro file error")
execute_process(
    COMMAND "${GMAX_BINARY}" read_macro "${WORK_DIR}/macro.json"
            --design "${WORK_DIR}/missing.dfdb" --output "${WORK_DIR}/out.dfdb"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "missing design database" "${err}" "${out}")
check_contains("${err}" "cannot load design" "missing design error")
file(WRITE "${WORK_DIR}/other.json"
    "{\"name\":\"sram_missing\",\"address_bits\":2,\"data_bits\":4}\n")
execute_process(
    COMMAND "${GMAX_BINARY}" read_macro "${WORK_DIR}/other.json"
            --design "${design}" --output "${WORK_DIR}/other.dfdb"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "macro module not in design" "${err}" "${out}")
check_contains("${err}" "no module named 'sram_missing' in the design"
    "missing macro module error")
if(EXISTS "${WORK_DIR}/out.dfdb" OR EXISTS "${WORK_DIR}/other.dfdb")
    message(FATAL_ERROR "a refused read_macro attach wrote an output database")
endif()
