# WP-513: the run_bist command runs a built-in or programmable March sequence
# over the built-in small memory model, prints the run summary, and writes the
# generated controller RTL. Bad options exit 1 (usage); an unreadable, malformed
# or unwritable input exits 2 (design) without leaving an RTL file behind.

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

function(check_absent text needle label)
    string(FIND "${text}" "${needle}" position)
    if(NOT position EQUAL -1)
        message(FATAL_ERROR "${label}: unexpected '${needle}' in:\n${text}")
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

# 1. Built-in MATS+ on an explicit 4-word x 4-bit memory.
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist mats_plus "${WORK_DIR}/mats.v"
            --address-bits 2 --data-bits 4
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "MATS+ run" "${err}" "${out}")
check_contains("${out}" "bist: sequence mats_plus" "MATS+ sequence line")
check_contains("${out}" "bist: memory 2 address bits x 4 data bits" "MATS+ shape line")
check_contains("${out}" "bist: operations 20" "MATS+ operation count")
check_contains("${out}" "bist: reads 8" "MATS+ read count")
check_contains("${out}" "bist: signature 9f62cde3" "MATS+ signature")
check_contains("${out}" "bist: read path synchronous" "MATS+ synchronous read path")
check_contains("${out}" "bist: pass" "MATS+ pass line")
check_contains("${out}"
    "bist: controller sram_bist_controller written to ${WORK_DIR}/mats.v"
    "MATS+ controller line")
if(NOT EXISTS "${WORK_DIR}/mats.v")
    message(FATAL_ERROR "the MATS+ run wrote no controller RTL")
endif()
file(READ "${WORK_DIR}/mats.v" mats_rtl)
check_contains("${mats_rtl}" "module sram_bist_controller #(" "MATS+ RTL module")
check_contains("${mats_rtl}" "parameter integer ADDR_W = 2," "MATS+ RTL address width")
check_contains("${mats_rtl}" "parameter integer DATA_W = 4" "MATS+ RTL data width")
check_contains("${mats_rtl}" "localparam integer ELEM_COUNT = 3;" "MATS+ RTL element count")
check_contains("${mats_rtl}" "// Sequence: mats_plus" "MATS+ RTL sequence comment")

# 2. Built-in March C- with a custom module name. The signature must differ from
#    MATS+ on the same memory.
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist march_c_minus "${WORK_DIR}/cminus.v"
            --address-bits 2 --data-bits 4 --module-name march_ctrl
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "March C- run" "${err}" "${out}")
check_contains("${out}" "bist: sequence march_c_minus" "March C- sequence line")
check_contains("${out}" "bist: operations 40" "March C- operation count")
check_contains("${out}" "bist: reads 20" "March C- read count")
check_contains("${out}" "bist: pass" "March C- pass line")
check_contains("${out}" "bist: controller march_ctrl written to" "March C- controller line")
check_absent("${out}" "bist: signature 9f62cde3" "March C- signature differs from MATS+")
file(READ "${WORK_DIR}/cminus.v" cminus_rtl)
check_contains("${cminus_rtl}" "module march_ctrl #(" "March C- RTL module name")
check_contains("${cminus_rtl}" "localparam integer ELEM_COUNT = 6;" "March C- RTL element count")
check_contains("${cminus_rtl}" "// Sequence: march_c_minus" "March C- RTL sequence comment")

# 3. A programmable sequence file.
file(WRITE "${WORK_DIR}/custom.march"
    "# programmable sequence from the CLI process test\n"
    "march custom_march\n"
    "up: w0\n"
    "down: r0 w1\n"
    "up: r1 w0\n")
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist "${WORK_DIR}/custom.march" "${WORK_DIR}/custom.v"
            --address-bits 2 --data-bits 4 --module-name custom_ctrl
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "programmable run" "${err}" "${out}")
check_contains("${out}" "bist: sequence custom_march" "programmable sequence line")
check_contains("${out}" "bist: memory 2 address bits x 4 data bits" "programmable shape line")
check_contains("${out}" "bist: operations 20" "programmable operation count")
check_contains("${out}" "bist: reads 8" "programmable read count")
check_contains("${out}" "bist: pass" "programmable pass line")
file(READ "${WORK_DIR}/custom.v" custom_rtl)
check_contains("${custom_rtl}" "module custom_ctrl #(" "programmable RTL module name")
check_contains("${custom_rtl}" "localparam integer ELEM_COUNT = 3;" "programmable RTL element count")
check_contains("${custom_rtl}" "// Sequence: custom_march" "programmable RTL sequence comment")

# 4. Defaults are 4 address bits and 8 data bits.
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist mats_plus "${WORK_DIR}/default.v"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "default run" "${err}" "${out}")
check_contains("${out}" "bist: memory 4 address bits x 8 data bits" "default shape line")
file(READ "${WORK_DIR}/default.v" default_rtl)
check_contains("${default_rtl}" "parameter integer ADDR_W = 4," "default address width")
check_contains("${default_rtl}" "parameter integer DATA_W = 8" "default data width")

# 5. Usage errors: bad numeric bounds and a bad module name.
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist mats_plus "${WORK_DIR}/bad.v" --address-bits 0
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "invalid address bits" "${err}" "${out}")
check_contains("${err}" "invalid --address-bits '0', expected 1..24" "address bits error")
if(EXISTS "${WORK_DIR}/bad.v")
    message(FATAL_ERROR "the refused address-bits run wrote an RTL file")
endif()
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist mats_plus "${WORK_DIR}/bad.v" --data-bits 257
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "invalid data bits" "${err}" "${out}")
check_contains("${err}" "invalid --data-bits '257', expected 1..256" "data bits error")
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist mats_plus "${WORK_DIR}/bad.v" --module-name 9bad
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "invalid module name" "${err}" "${out}")
check_contains("${err}" "module name '9bad' is not an identifier" "module name error")
if(EXISTS "${WORK_DIR}/bad.v")
    message(FATAL_ERROR "the refused module-name run wrote an RTL file")
endif()

# 6. Design errors: missing file, malformed sequence, and unwritable output.
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist "${WORK_DIR}/missing.march" "${WORK_DIR}/missing.v"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "missing sequence file" "${err}" "${out}")
check_contains("${err}" "cannot read sequence" "missing file error")
file(WRITE "${WORK_DIR}/broken.march"
    "march broken\n"
    "up: r0 nope\n")
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist "${WORK_DIR}/broken.march" "${WORK_DIR}/broken.v"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "malformed sequence" "${err}" "${out}")
check_contains("${err}" "line 2:" "parse error line number")
check_contains("${err}" "unknown operation 'nope'" "parse error detail")
if(EXISTS "${WORK_DIR}/broken.v")
    message(FATAL_ERROR "the malformed sequence wrote an RTL file")
endif()
file(MAKE_DIRECTORY "${WORK_DIR}/blocked")
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist mats_plus "${WORK_DIR}/blocked"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "unwritable RTL path" "${err}" "${out}")
check_contains("${err}" "cannot write controller RTL" "write error")
