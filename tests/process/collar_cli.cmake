# WP-512: the write_collar command writes the collar wrapper RTL for one SRAM
# macro and its per-macro gate-count report. The process test pins the default
# and custom shapes, pipeline stages, module names, gate-count lines, and the
# usage (exit 1) and design (exit 2) errors.

foreach(required GMAX_BINARY WORK_DIR)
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

# 1. Defaults: 4 address bits x 8 data bits, no pipeline, default module names.
execute_process(
    COMMAND "${GMAX_BINARY}" write_collar "${WORK_DIR}/wrap.v" "${WORK_DIR}/gates.rpt"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "default collar run" "${err}" "${out}")
check_contains("${out}"
    "collar: 4 address bits x 8 data bits, 0 pipeline stage(s): 50 gates (mux 42, read isolation 8, pipeline 0)"
    "default report line")
check_contains("${out}" "wrapper: sram_bist_wrapper written to ${WORK_DIR}/wrap.v"
    "default wrapper line")
check_contains("${out}" "report: written to ${WORK_DIR}/gates.rpt" "default report path line")
if(NOT EXISTS "${WORK_DIR}/wrap.v" OR NOT EXISTS "${WORK_DIR}/gates.rpt")
    message(FATAL_ERROR "the default run wrote no wrapper RTL or gate report")
endif()
file(READ "${WORK_DIR}/wrap.v" wrap_rtl)
check_contains("${wrap_rtl}" "module sram_bist_wrapper #(" "default wrapper module")
check_contains("${wrap_rtl}" "parameter integer ADDR_W = 4," "default address width")
check_contains("${wrap_rtl}" "parameter integer DATA_W = 8" "default data width")
check_contains("${wrap_rtl}" "sram_bist_controller #(" "default controller instance")
check_contains("${wrap_rtl}" "// Collar gates: 50 total (mux 42, read isolation 8, pipeline 0)."
    "default RTL gate comment")
check_contains("${wrap_rtl}" "mem_en = func_en;" "default functional bypass")
file(READ "${WORK_DIR}/gates.rpt" gates_report)
check_contains("${gates_report}"
    "collar: 4 address bits x 8 data bits, 0 pipeline stage(s): 50 gates (mux 42, read isolation 8, pipeline 0)"
    "default report file")

# 2. Custom shape, two pipeline stages and custom module names.
execute_process(
    COMMAND "${GMAX_BINARY}" write_collar "${WORK_DIR}/macro.v" "${WORK_DIR}/macro.rpt"
            --address-bits 2 --data-bits 4 --pipeline-stages 2
            --module-name macro_wrap --controller-module march_ctrl
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "custom collar run" "${err}" "${out}")
check_contains("${out}"
    "collar: 2 address bits x 4 data bits, 2 pipeline stage(s): 124 gates (mux 24, read isolation 4, pipeline 96)"
    "custom report line")
check_contains("${out}" "wrapper: macro_wrap written to ${WORK_DIR}/macro.v"
    "custom wrapper line")
file(READ "${WORK_DIR}/macro.v" custom_rtl)
check_contains("${custom_rtl}" "module macro_wrap #(" "custom wrapper module")
check_contains("${custom_rtl}" "march_ctrl #(" "custom controller instance")
check_contains("${custom_rtl}" "reg pipe_en_0;" "custom pipeline first stage")
check_contains("${custom_rtl}" "reg pipe_en_1;" "custom pipeline second stage")
check_contains("${custom_rtl}" "pipe_en_1 <= pipe_en_0;" "custom pipeline shift")
check_contains("${custom_rtl}" "mem_en = pipe_en_1;" "custom pipeline mux select")
check_contains("${custom_rtl}"
    "// Collar gates: 124 total (mux 24, read isolation 4, pipeline 96)."
    "custom RTL gate comment")
file(READ "${WORK_DIR}/macro.rpt" custom_report)
check_contains("${custom_report}"
    "collar: 2 address bits x 4 data bits, 2 pipeline stage(s): 124 gates (mux 24, read isolation 4, pipeline 96)"
    "custom report file")

# 3. Usage errors: bad numeric bounds, pipeline stages and module names.
set(bad_rtl "${WORK_DIR}/bad.v")
set(bad_report "${WORK_DIR}/bad.rpt")
execute_process(
    COMMAND "${GMAX_BINARY}" write_collar "${bad_rtl}" "${bad_report}" --address-bits 0
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "invalid address bits" "${err}" "${out}")
check_contains("${err}" "invalid --address-bits '0', expected 1..16" "address bits error")
execute_process(
    COMMAND "${GMAX_BINARY}" write_collar "${bad_rtl}" "${bad_report}" --data-bits 65
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "invalid data bits" "${err}" "${out}")
check_contains("${err}" "invalid --data-bits '65', expected 1..64" "data bits error")
execute_process(
    COMMAND "${GMAX_BINARY}" write_collar "${bad_rtl}" "${bad_report}" --pipeline-stages 5
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "invalid pipeline stages" "${err}" "${out}")
check_contains("${err}" "invalid --pipeline-stages '5', expected 0..4" "pipeline stages error")
execute_process(
    COMMAND "${GMAX_BINARY}" write_collar "${bad_rtl}" "${bad_report}" --module-name 9bad
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "invalid wrapper module name" "${err}" "${out}")
check_contains("${err}" "wrapper module name '9bad' is not an identifier" "wrapper name error")
execute_process(
    COMMAND "${GMAX_BINARY}" write_collar "${bad_rtl}" "${bad_report}"
            --controller-module bad-name
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "invalid controller module name" "${err}" "${out}")
check_contains("${err}" "controller module name 'bad-name' is not an identifier"
    "controller name error")
if(EXISTS "${bad_rtl}" OR EXISTS "${bad_report}")
    message(FATAL_ERROR "a refused write_collar run wrote an output file")
endif()

# 4. Design errors: unwritable RTL or report path.
file(MAKE_DIRECTORY "${WORK_DIR}/blocked")
execute_process(
    COMMAND "${GMAX_BINARY}" write_collar "${WORK_DIR}/blocked" "${WORK_DIR}/blocked.rpt"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "unwritable RTL path" "${err}" "${out}")
check_contains("${err}" "cannot write collar RTL" "RTL write error")
if(EXISTS "${WORK_DIR}/blocked.rpt")
    message(FATAL_ERROR "a refused RTL write still wrote the report")
endif()
execute_process(
    COMMAND "${GMAX_BINARY}" write_collar "${WORK_DIR}/ok.v" "${WORK_DIR}/blocked"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "unwritable report path" "${err}" "${out}")
check_contains("${err}" "cannot write collar report" "report write error")
