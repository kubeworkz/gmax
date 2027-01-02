# WP-514/515/516: repair analysis, full-design BIST integration over 41 SRAM
# instances, mode DRC, defect-injected verification, memory coverage and ATE
# vector export through the CLI.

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

execute_process(
    COMMAND "${FIXTURE_BINARY}" "${WORK_DIR}/design.dfdb"
    RESULT_VARIABLE fixture_result
    OUTPUT_VARIABLE fixture_out
    ERROR_VARIABLE fixture_err)
expect_exit("${fixture_result}" 0 "BIST design fixture" "${fixture_err}" "${fixture_out}")

# 1. Bounds removed: run_bist and write_collar accept shapes beyond 16 x 64.
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist mats_plus "${WORK_DIR}/wide.v"
            --address-bits 17 --data-bits 1
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "run_bist 17 address bits" "${err}" "${out}")
check_contains("${out}" "bist: memory 17 address bits x 1 data bits" "wide run_bist shape")
execute_process(
    COMMAND "${GMAX_BINARY}" run_bist mats_plus "${WORK_DIR}/wide_data.v"
            --address-bits 1 --data-bits 65
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "run_bist 65 data bits" "${err}" "${out}")
check_contains("${out}" "bist: memory 1 address bits x 65 data bits" "wide data run_bist shape")
execute_process(
    COMMAND "${GMAX_BINARY}" write_collar "${WORK_DIR}/wide_collar.v"
            "${WORK_DIR}/wide_collar.rpt" --address-bits 17 --data-bits 65
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "write_collar 17 x 65" "${err}" "${out}")
check_contains("${out}" "collar: 17 address bits x 65 data bits" "wide collar report")

# 2. WP-514 repair analysis: repairable and unrepairable cases.
file(WRITE "${WORK_DIR}/macro.json"
    "{\"name\":\"sram_a\",\"address_bits\":2,\"data_bits\":4}\n")
file(WRITE "${WORK_DIR}/defects_ok.json" "[{\"row\":0,\"column\":1},{\"row\":2,\"column\":1}]\n")
execute_process(
    COMMAND "${GMAX_BINARY}" analyze_repair "${WORK_DIR}/macro.json"
            "${WORK_DIR}/defects_ok.json" "${WORK_DIR}/repair_ok.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "repairable defects" "${err}" "${out}")
check_contains("${out}" "repair: repairable" "repairable line")
check_contains("${out}" "repair: fuse bits 4 words 1 signature" "fuse summary")
file(READ "${WORK_DIR}/repair_ok.json" repair_ok)
check_contains("${repair_ok}" "\"repairable\":true" "repair report repairable")
check_contains("${repair_ok}" "\"repaired_columns\":[1]" "repair report column")

file(WRITE "${WORK_DIR}/defects_bad.json"
    "[{\"row\":0,\"column\":0},{\"row\":0,\"column\":1},{\"row\":1,\"column\":0},{\"row\":1,\"column\":1}]\n")
execute_process(
    COMMAND "${GMAX_BINARY}" analyze_repair "${WORK_DIR}/macro.json"
            "${WORK_DIR}/defects_bad.json" "${WORK_DIR}/repair_bad.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "unrepairable defects" "${err}" "${out}")
check_contains("${out}" "repair: unrepairable" "unrepairable line")
file(READ "${WORK_DIR}/repair_bad.json" repair_bad)
check_contains("${repair_bad}" "\"repairable\":false" "repair report unrepairable")
check_contains("${repair_bad}" "\"present\":false" "repair report no fuse")

# 3. WP-515 integration over every instance and mode DRC.
execute_process(
    COMMAND "${GMAX_BINARY}" insert_bist "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/bist.v" "${WORK_DIR}/bist_report.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "insert_bist" "${err}" "${out}")
check_contains("${out}" "bist: instances 41" "integration instance count")
check_contains("${out}" "bist: select bits 6" "integration select bits")
check_contains("${out}" "bist: drc clean (errors 0, warnings 0)" "integration DRC clean")
check_contains("${out}" "bist: netlist controller sram_bist_controller instances 1 collars 41" "netlist insertion counts")
check_contains("${out}" "bist: design written to ${WORK_DIR}/design.dfdb" "netlist design output")
# The input database is updated with the collars and shared controller, then
# reloaded by the verification step below.
file(READ "${WORK_DIR}/bist_report.json" bist_report_netlist)
check_contains("${bist_report_netlist}" "\"netlist\":{\"inserted\":true" "report netlist inserted")
check_contains("${bist_report_netlist}" "\"controller_instances\":1" "report controller instance")
check_contains("${bist_report_netlist}" "\"collar_instances\":41" "report collar instances")
check_contains("${bist_report_netlist}" "\"controller_implementation\":\"primitive_gates\"" "report primitive-gate controller")
check_contains("${bist_report_netlist}" "\"controller_gate_netlist\":true" "report controller gate netlist")
check_contains("${bist_report_netlist}" "\"port_width_metadata\":true" "report port-width metadata")
check_contains("${out}" "netlist controller implementation primitive gates" "netlist controller implementation message")
file(READ "${WORK_DIR}/bist.v" bist_rtl)
check_contains("${bist_rtl}" "module sram_bist_controller #(" "shared controller module")
check_contains("${bist_rtl}" "module sram_bist_subsystem #(" "subsystem module")
check_contains("${bist_rtl}" "parameter integer INSTANCE_COUNT = 41" "sustem instance count")
check_contains("${bist_rtl}" "inst_40_mem_addr" "last instance collar")
check_contains("${bist_rtl}" "bist_fail_retained" "retained fail outputs")
check_contains("${bist_rtl}" "bist_signatures_retained" "retained signatures")
file(READ "${WORK_DIR}/bist_report.json" bist_report)
check_contains("${bist_report}" "\"instances\":41" "report instance count")
check_contains("${bist_report}" "\"select\":40" "report last instance select")
check_contains("${bist_report}" "\"clean\":true" "report DRC clean")

# 4. WP-516 defect-injected verification, memory coverage and ATE vectors.
execute_process(
    COMMAND "${GMAX_BINARY}" verify_bist "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/verify"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "verify_bist" "${err}" "${out}")
check_contains("${out}" "bist: instances 41" "verification instance count")
check_contains("${out}" "bist: memory cells 644" "verification memory cell count")
check_contains("${out}" "bist: coverage met" "verification coverage met")
check_contains("${out}" "bist: warning closure clean" "verification warning closure")
foreach(vector bist_verification.json bist_vectors.stil bist_vectors.wgl bist_vectors.tester)
    if(NOT EXISTS "${WORK_DIR}/verify/${vector}")
        message(FATAL_ERROR "verify_bist did not write ${vector}")
    endif()
endforeach()
file(READ "${WORK_DIR}/verify/bist_verification.json" verify_report)
check_contains("${verify_report}" "\"memory_coverage\":{\"pool\":\"memory\"" "memory coverage pool")
check_contains("${verify_report}" "\"logic_coverage\":null" "logic coverage separate")
check_contains("${verify_report}" "\"detected\":287" "all injected faults detected")
check_contains("${verify_report}" "\"valid\":true" "ATE vector IR valid")
file(READ "${WORK_DIR}/verify/bist_vectors.stil" vectors_stil)
check_contains("${vectors_stil}" "STIL 1.1;" "STIL vector header")
file(READ "${WORK_DIR}/verify/bist_vectors.wgl" vectors_wgl)
check_contains("${vectors_wgl}" "module patterns;" "WGL vector module")
file(READ "${WORK_DIR}/verify/bist_vectors.tester" vectors_tester)
check_contains("${vectors_tester}" "gmax-tester-1" "tester vector header")

# 5. Refused inputs leave no output files.
execute_process(
    COMMAND "${GMAX_BINARY}" insert_bist "${WORK_DIR}/missing.dfdb"
            "${WORK_DIR}/missing.v" "${WORK_DIR}/missing.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "insert_bist missing design" "${err}" "${out}")
if(EXISTS "${WORK_DIR}/missing.v" OR EXISTS "${WORK_DIR}/missing.json")
    message(FATAL_ERROR "a refused insert_bist wrote an output file")
endif()
execute_process(
    COMMAND "${GMAX_BINARY}" verify_bist "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/refused" --target 1.5
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "verify_bist bad target" "${err}" "${out}")
if(EXISTS "${WORK_DIR}/refused")
    message(FATAL_ERROR "a refused verify_bist created a report directory")
endif()
execute_process(
    COMMAND "${GMAX_BINARY}" insert_bist "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/again.v" "${WORK_DIR}/again.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "insert_bist already inserted" "${err}" "${out}")
check_contains("${err}" "already contains BIST mode pin" "insert_bist refusal reason")
if(EXISTS "${WORK_DIR}/again.v" OR EXISTS "${WORK_DIR}/again.json")
    message(FATAL_ERROR "a refused second insert_bist wrote an output file")
endif()
