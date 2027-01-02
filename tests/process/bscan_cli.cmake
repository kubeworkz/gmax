# WP-501..WP-506: boundary-scan CLI process test. Builds the BSR map, writes a
# validated BSDL, generates EXTEST/SAMPLE/PRELOAD STIL and WGL vectors, runs the
# boundary-scan DRC with and without a waiver, and verifies the TAP, BSDL,
# vectors and injected board faults.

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
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "fixture" "${err}" "${out}")

file(WRITE "${WORK_DIR}/package.json"
    "{\"package\":\"qfp16\","
    "\"tap\":{\"tck\":\"TCK\",\"tms\":\"TMS\",\"tdi\":\"TDI\",\"tdo\":\"TDO\",\"trst_n\":\"TRST_N\"},"
    "\"pins\":["
    "{\"pin\":\"1\",\"port\":\"a\",\"direction\":\"input\"},"
    "{\"pin\":\"2\",\"port\":\"y\",\"direction\":\"output\",\"control\":\"oe\"},"
    "{\"pin\":\"3\",\"port\":\"b\",\"direction\":\"input\"},"
    "{\"pin\":\"4\",\"port\":\"io\",\"direction\":\"bidir\",\"cell\":\"BC_7\",\"control\":\"oe\"},"
    "{\"pin\":\"5\",\"port\":\"rx\",\"direction\":\"input\"},"
    "{\"pin\":\"6\",\"port\":\"oe\",\"direction\":\"input\"}]}\n")
file(WRITE "${WORK_DIR}/board.json"
    "{\"board\":\"fixture\","
    "\"nets\":["
    "{\"name\":\"n_y_rx\",\"driver\":\"2\",\"receivers\":[\"5\"]},"
    "{\"name\":\"n_io_a\",\"driver\":\"4\",\"receivers\":[\"1\"]}],"
    "\"faults\":["
    "{\"name\":\"open_rx\",\"kind\":\"open\",\"pin\":\"5\"},"
    "{\"name\":\"open_a\",\"kind\":\"open\",\"pin\":\"1\"},"
    "{\"name\":\"short_y_io\",\"kind\":\"short\",\"pins\":[\"2\",\"4\"]}]}\n")

# 1. insert_bsr builds and writes the BSR map and report.
execute_process(
    COMMAND "${GMAX_BINARY}" insert_bsr "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package.json" "${WORK_DIR}/bsr-report.json"
            --bsr "${WORK_DIR}/bsr.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "insert_bsr" "${err}" "${out}")
check_contains("${out}" "package: qfp16" "insert_bsr package line")
check_contains("${out}" "boundary cells: 6" "insert_bsr cell count")
file(READ "${WORK_DIR}/bsr-report.json" report)
check_contains("${report}" "\"schema\":\"gmax-bscan-report-1\"" "BSR report schema")
check_contains("${report}" "\"ok\":true" "BSR report ok")
file(READ "${WORK_DIR}/bsr.json" bsr)
check_contains("${bsr}" "\"boundary_length\":6" "BSR map length")
check_contains("${bsr}" "\"port\":\"oe\"" "BSR map control cell")
check_contains("${bsr}" "\"is_control\":true" "BSR map marks the control cell")

# 2. write_bsdl writes a validated BSDL file.
execute_process(
    COMMAND "${GMAX_BINARY}" write_bsdl "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package.json" "${WORK_DIR}/top.bsdl"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "write_bsdl" "${err}" "${out}")
check_contains("${out}" "boundary length: 6" "write_bsdl length line")
file(READ "${WORK_DIR}/top.bsdl" bsdl)
check_contains("${bsdl}" "entity bscan_top is" "BSDL entity")
check_contains("${bsdl}" "attribute INSTRUCTION_OPCODE of bscan_top : entity is \"EXTEST (0000), SAMPLE (0001), IDCODE (0010), BYPASS (1111)\";" "BSDL opcode list")
check_contains("${bsdl}" "1 (BC_1, y, OUTPUT3, X, 5, 0, Z)" "BSDL control reference")

# 3. write_bscan_vectors writes STIL, WGL and IR JSON.
execute_process(
    COMMAND "${GMAX_BINARY}" write_bscan_vectors "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package.json" "${WORK_DIR}/board.json"
            "${WORK_DIR}/vectors.stil" --wgl "${WORK_DIR}/vectors.wgl"
            --ir "${WORK_DIR}/vectors.json" --module-name fixture
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "write_bscan_vectors" "${err}" "${out}")
check_contains("${out}" "extest patterns: 4" "EXTEST pattern count")
check_contains("${out}" "sample patterns: 1" "SAMPLE pattern count")
check_contains("${out}" "faults detected: " "fault detection line")
file(READ "${WORK_DIR}/vectors.stil" stil)
check_contains("${stil}" "STIL 1.1;" "vector STIL header")
check_contains("${stil}" "Pattern patterns {" "vector STIL pattern block")
file(READ "${WORK_DIR}/vectors.wgl" wgl)
check_contains("${wgl}" "WGL" "WGL header")
check_contains("${wgl}" "module fixture;" "WGL module")
file(READ "${WORK_DIR}/vectors.json" ir)
check_contains("${ir}" "\"schema\":\"gmax-pattern-ir-1\"" "vector IR schema")

# 4. read_stil reads the generated vectors back.
execute_process(
    COMMAND "${GMAX_BINARY}" read_stil "${WORK_DIR}/vectors.stil" "${WORK_DIR}/read-ir.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "read_stil vectors" "${err}" "${out}")
check_contains("${out}" "patterns: 5" "generated STIL has five patterns")

# 5. run_bscan_drc is clean on the valid package map and exits 3 on a refusable one.
execute_process(
    COMMAND "${GMAX_BINARY}" run_bscan_drc "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package.json" "${WORK_DIR}/drc.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "run_bscan_drc clean" "${err}" "${out}")
check_contains("${out}" "boundary-scan DRC: clean" "clean DRC summary")
file(WRITE "${WORK_DIR}/package-bad.json"
    "{\"package\":\"qfp16\",\"pins\":["
    "{\"pin\":\"2\",\"port\":\"y\",\"direction\":\"output\",\"control\":\"oe\"},"
    "{\"pin\":\"3\",\"port\":\"b\",\"direction\":\"input\"},"
    "{\"pin\":\"4\",\"port\":\"io\",\"direction\":\"bidir\",\"cell\":\"BC_7\",\"control\":\"oe\"},"
    "{\"pin\":\"5\",\"port\":\"rx\",\"direction\":\"input\"},"
    "{\"pin\":\"6\",\"port\":\"oe\",\"direction\":\"input\"}]}\n")
execute_process(
    COMMAND "${GMAX_BINARY}" run_bscan_drc "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package-bad.json" "${WORK_DIR}/drc-bad.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 3 "run_bscan_drc missing boundary cell" "${err}" "${out}")
check_contains("${out}" "BSC002" "BSR reachability rule")
file(WRITE "${WORK_DIR}/waivers.json"
    "{\"waivers\":["
    "{\"rule\":\"BSC002\",\"subject\":\"package\",\"owner\":\"dft lead\",\"reason\":\"fixture\",\"expiry\":\"2099-12-31\"}]}\n")
execute_process(
    COMMAND "${GMAX_BINARY}" run_bscan_drc "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package-bad.json" "${WORK_DIR}/drc-waived.json"
            --waivers "${WORK_DIR}/waivers.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "run_bscan_drc waived" "${err}" "${out}")
check_contains("${out}" "waived" "waived DRC summary")
file(WRITE "${WORK_DIR}/waivers-expired.json"
    "{\"waivers\":[{\"rule\":\"BSC001\",\"owner\":\"dft lead\",\"reason\":\"fixture\",\"expiry\":\"2020-01-01\"}]}\n")
execute_process(
    COMMAND "${GMAX_BINARY}" run_bscan_drc "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package.json" "${WORK_DIR}/drc-expired.json"
            --waivers "${WORK_DIR}/waivers-expired.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 3 "run_bscan_drc expired waiver" "${err}" "${out}")

# 6. verify_bscan runs the WP-506 verification and writes the report.
execute_process(
    COMMAND "${GMAX_BINARY}" verify_bscan "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package.json" "${WORK_DIR}/board.json"
            "${WORK_DIR}/verify.json" --bsdl "${WORK_DIR}/verified.bsdl"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "verify_bscan" "${err}" "${out}")
check_contains("${out}" "ok tap-idcode: IDCODE shifted out correctly" "TAP IDCODE check")
check_contains("${out}" "ok bsdl:" "BSDL check")
check_contains("${out}" "ok board-faults:" "board faults check")
check_contains("${out}" "ok bscan-insertion:" "inserted-netlist replay check")
check_contains("${out}" "replayed 5 vectors" "inserted-netlist replay count")
check_contains("${out}" "functional bypass equivalence is not claimed" "bypass proof stays open")
check_contains("${out}" "verification: pass (faults 3/3)" "verification summary")
file(READ "${WORK_DIR}/verify.json" verify)
check_contains("${verify}" "\"schema\":\"gmax-bscan-verify-1\"" "verification schema")
check_contains("${verify}" "\"ok\":true" "verification ok")
check_contains("${verify}" "\"name\":\"bscan-insertion\"" "verification insertion check")

# 7. insert_bscan_netlist writes the inserted design, report and BSR map.
execute_process(
    COMMAND "${GMAX_BINARY}" insert_bscan_netlist "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package.json" "${WORK_DIR}/inserted.dfdb"
            "${WORK_DIR}/insert-report.json" --bsr "${WORK_DIR}/insert-bsr.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "insert_bscan_netlist" "${err}" "${out}")
check_contains("${out}" "boundary cells: 6" "insert_bscan_netlist cell count")
check_contains("${out}" "tap: inserted (IR length 4)" "insert_bscan_netlist TAP line")
check_contains("${out}" "design: ${WORK_DIR}/inserted.dfdb" "insert_bscan_netlist design line")
if(NOT EXISTS "${WORK_DIR}/inserted.dfdb")
    message(FATAL_ERROR "insert_bscan_netlist wrote no output design")
endif()
file(READ "${WORK_DIR}/insert-report.json" insert_report)
check_contains("${insert_report}" "\"schema\":\"gmax-bscan-insert-1\"" "insert report schema")
check_contains("${insert_report}" "\"ok\":true" "insert report ok")
check_contains("${insert_report}" "\"boundary_length\":6" "insert report boundary length")
check_contains("${insert_report}" "\"tap\":true" "insert report TAP flag")
check_contains("${insert_report}" "\"ir_length\":4" "insert report IR length")
check_contains("${insert_report}" "\"gate\":\"bcell_a\"" "insert report cell gate")
file(READ "${WORK_DIR}/insert-bsr.json" insert_bsr)
check_contains("${insert_bsr}" "\"boundary_length\":6" "insert BSR map length")

# 8. insert_bscan_netlist never overwrites its input and refuses an occupied design.
execute_process(
    COMMAND "${GMAX_BINARY}" insert_bscan_netlist "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package.json" "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/refused-report.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "insert_bscan_netlist overwrite" "${err}" "${out}")
execute_process(
    COMMAND "${GMAX_BINARY}" insert_bscan_netlist "${WORK_DIR}/inserted.dfdb"
            "${WORK_DIR}/package.json" "${WORK_DIR}/inserted2.dfdb"
            "${WORK_DIR}/insert2-report.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "insert_bscan_netlist occupied" "${err}" "${out}")
if(EXISTS "${WORK_DIR}/inserted2.dfdb")
    message(FATAL_ERROR "a refused insertion wrote an output design")
endif()
execute_process(
    COMMAND "${GMAX_BINARY}" insert_bscan_netlist "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/missing-package.json" "${WORK_DIR}/missing.dfdb"
            "${WORK_DIR}/missing-report.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "insert_bscan_netlist missing package" "${err}" "${out}")

# 9. Usage and input errors.
execute_process(
    COMMAND "${GMAX_BINARY}" write_bsdl "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/package.json" "${WORK_DIR}/bad.bsdl" --ir-length 2
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "write_bsdl bad IR length" "${err}" "${out}")
if(EXISTS "${WORK_DIR}/bad.bsdl")
    message(FATAL_ERROR "a refused write_bsdl run wrote an output file")
endif()
execute_process(
    COMMAND "${GMAX_BINARY}" insert_bsr "${WORK_DIR}/design.dfdb"
            "${WORK_DIR}/missing-package.json" "${WORK_DIR}/missing-report.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "insert_bsr missing package map" "${err}" "${out}")
