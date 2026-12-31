# WP-101/WP-102: insert_scan replaces every flip-flop with a scan cell, stitches
# eight chains over the 64-flop fixture, writes the scan map, report, netlist
# and DEF, and leaves the design clean under run_drc. Usage and design errors
# write nothing.

foreach(required GMAX_BINARY FIXTURE_BINARY GMAX_SOURCE_DIR WORK_DIR)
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

set(fixture_dir "${GMAX_SOURCE_DIR}/tests/process")
set(library "${fixture_dir}/scan_fixture_liberty.lib")
set(mapping "${fixture_dir}/scan_fixture_mapping.json")
set(spec "${fixture_dir}/scan_fixture_spec.json")
set(sdc "${fixture_dir}/scan_fixture.sdc")
set(design "${WORK_DIR}/design.dfdb")

execute_process(
    COMMAND "${FIXTURE_BINARY}" "${design}" "${library}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "fixture" "${err}" "${out}")

file(SHA256 "${design}" input_hash_before)

set(out_dfdb "${WORK_DIR}/scan.dfdb")
set(out_map "${WORK_DIR}/scan_map.json")
set(out_report "${WORK_DIR}/scan_report.json")
set(out_netlist "${WORK_DIR}/scan.v")
set(out_def "${WORK_DIR}/scan.def")

execute_process(
    COMMAND "${GMAX_BINARY}" insert_scan "${design}" "${library}" "${mapping}" "${spec}"
            "${out_report}"
            --design "${out_dfdb}" --scan-map "${out_map}"
            --netlist "${out_netlist}" --def "${out_def}" --sdc "${sdc}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "insert_scan" "${err}" "${out}")
check_contains("${out}" "scan style: mux_d" "scan style line")
check_contains("${out}" "flops: 64" "flop count line")
check_contains("${out}" "scan cells: 64 (mux_d 64, dedicated 0)" "scan cell line")
check_contains("${out}" "chains: 8 (length 8..8, skew 0%" "chain plan line")
check_contains("${out}" "lockups: 0" "lockup line")
foreach(path "${out_dfdb}" "${out_map}" "${out_report}" "${out_netlist}" "${out_def}")
    if(NOT EXISTS "${path}")
        message(FATAL_ERROR "insert_scan did not write ${path}: ${err}${out}")
    endif()
endforeach()

file(SHA256 "${design}" input_hash_after)
if(NOT "${input_hash_before}" STREQUAL "${input_hash_after}")
    message(FATAL_ERROR "insert_scan changed its input database")
endif()

file(READ "${out_report}" report_text)
check_contains("${report_text}" "\"schema\":\"gmax.scan-report/1\"" "report schema")
check_contains("${report_text}" "\"flops\":64" "report flops")
check_contains("${report_text}" "\"scan_cells\":64" "report scan cells")
check_contains("${report_text}" "\"chains\":8" "report chain count")
check_contains("${report_text}" "\"chain_length_min\":8" "report min length")
check_contains("${report_text}" "\"chain_length_max\":8" "report max length")
check_contains("${report_text}" "\"tie_breaks\":[" "report tie-breaks")
check_contains("${report_text}" "\"cost_function\":" "report cost function")
check_contains("${report_text}" "\"equivalence_proof\":" "report equivalence proof")

file(READ "${out_map}" map_text)
check_contains("${map_text}" "\"scan_enable\":\"se\"" "map scan enable")
check_contains("${map_text}" "\"name\":\"chain0\"" "map chain0")
check_contains("${map_text}" "\"scan_in\":\"si_0\"" "map scan-in")
check_contains("${map_text}" "\"scan_out\":\"so_0\"" "map scan-out")

file(READ "${out_netlist}" netlist_text)
check_contains("${netlist_text}" "module scan_top" "netlist module")
check_contains("${netlist_text}" "scan_mux_ff00" "netlist scan mux")
check_contains("${netlist_text}" "assign so_0" "netlist scan-out buffer")
check_contains("${netlist_text}" "scan cell ff00" "netlist scan cell comment")

file(READ "${out_def}" def_text)
check_contains("${def_text}" "VERSION 5.8 ;" "DEF version")
check_contains("${def_text}" "DESIGN scan_top ;" "DEF design")
check_contains("${def_text}" "COMPONENTS 64 ;" "DEF components")
check_contains("${def_text}" "END DESIGN" "DEF end")

# Post-insertion DRC with the attached SDC and the written scan map must be
# clean: zero error findings and zero warnings over DFT001-DFT020.
set(drc_report "${WORK_DIR}/drc.json")
execute_process(
    COMMAND "${GMAX_BINARY}" run_drc "${out_dfdb}" "${drc_report}" --scan-map "${out_map}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "post-insertion run_drc" "${err}" "${out}")
check_contains("${out}" "errors: 0, warnings: 0, waived: 0, clean: yes" "DRC summary")
file(READ "${drc_report}" drc_text)
check_contains("${drc_text}" "\"clean\":true" "DRC clean flag")
check_contains("${drc_text}" "\"errors\":0" "DRC zero errors")
check_contains("${drc_text}" "\"findings\":0" "DRC zero findings")

# Hybrid style takes the dedicated scan-flop path from the mapping row and
# still produces a clean design.
file(READ "${spec}" hybrid_spec_text)
string(REPLACE "\"scan_style\": \"mux_d\"" "\"scan_style\": \"hybrid\"" hybrid_spec_text
    "${hybrid_spec_text}")
set(hybrid_spec "${WORK_DIR}/hybrid_spec.json")
file(WRITE "${hybrid_spec}" "${hybrid_spec_text}")
execute_process(
    COMMAND "${GMAX_BINARY}" insert_scan "${design}" "${library}" "${mapping}"
            "${hybrid_spec}" "${WORK_DIR}/hybrid_report.json"
            --design "${WORK_DIR}/hybrid.dfdb" --scan-map "${WORK_DIR}/hybrid_map.json"
            --netlist "${WORK_DIR}/hybrid.v" --def "${WORK_DIR}/hybrid.def" --sdc "${sdc}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "hybrid insert_scan" "${err}" "${out}")
check_contains("${out}" "scan cells: 64 (mux_d 0, dedicated 64)" "hybrid cell line")
execute_process(
    COMMAND "${GMAX_BINARY}" run_drc "${WORK_DIR}/hybrid.dfdb"
            "${WORK_DIR}/hybrid_drc.json" --scan-map "${WORK_DIR}/hybrid_map.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "hybrid run_drc" "${err}" "${out}")
check_contains("${out}" "errors: 0, warnings: 0, waived: 0, clean: yes" "hybrid DRC summary")

# Usage error: all four output options are required.
execute_process(
    COMMAND "${GMAX_BINARY}" insert_scan "${design}" "${library}" "${mapping}" "${spec}"
            "${WORK_DIR}/missing.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "missing output options" "${err}" "${out}")
check_contains("${err}" "insert_scan needs --design, --scan-map, --netlist and --def"
    "missing output error")

# Usage error: the input design cannot be overwritten.
execute_process(
    COMMAND "${GMAX_BINARY}" insert_scan "${design}" "${library}" "${mapping}" "${spec}"
            "${WORK_DIR}/same.json" --design "${design}" --scan-map "${WORK_DIR}/same_map.json"
            --netlist "${WORK_DIR}/same.v" --def "${WORK_DIR}/same.def"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 1 "same input and output" "${err}" "${out}")
check_contains("${err}" "insert_scan never overwrites its input design" "same path error")
if(EXISTS "${WORK_DIR}/same.json" OR EXISTS "${WORK_DIR}/same_map.json")
    message(FATAL_ERROR "a refused same-path insert_scan wrote output files")
endif()

# Design errors: a mapping without the netlist's cell, and a bad chain count.
file(WRITE "${WORK_DIR}/empty_mapping.json" "{\"rows\":[]}\n")
execute_process(
    COMMAND "${GMAX_BINARY}" insert_scan "${design}" "${library}"
            "${WORK_DIR}/empty_mapping.json" "${spec}" "${WORK_DIR}/bad_report.json"
            --design "${WORK_DIR}/bad.dfdb" --scan-map "${WORK_DIR}/bad_map.json"
            --netlist "${WORK_DIR}/bad.v" --def "${WORK_DIR}/bad.def"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "empty mapping" "${err}" "${out}")
check_contains("${err}" "has no rows" "empty mapping error")

file(READ "${spec}" bad_spec_text)
string(REPLACE "\"chain_count\": 8" "\"chain_count\": 0" bad_spec_text "${bad_spec_text}")
file(WRITE "${WORK_DIR}/bad_spec.json" "${bad_spec_text}")
execute_process(
    COMMAND "${GMAX_BINARY}" insert_scan "${design}" "${library}" "${mapping}"
            "${WORK_DIR}/bad_spec.json" "${WORK_DIR}/bad_report.json"
            --design "${WORK_DIR}/bad.dfdb" --scan-map "${WORK_DIR}/bad_map.json"
            --netlist "${WORK_DIR}/bad.v" --def "${WORK_DIR}/bad.def"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 2 "bad chain count" "${err}" "${out}")
check_contains("${err}" "scan_spec.chain_count must be an integer in 1..1024"
    "bad chain count error")
if(EXISTS "${WORK_DIR}/bad.dfdb" OR EXISTS "${WORK_DIR}/bad_map.json")
    message(FATAL_ERROR "a refused insert_scan wrote output files")
endif()

# Netlist input path: when the pinned Yosys is available, run the same flow on
# the gate-level Verilog fixture with --top and the Liberty set.
if(DEFINED ENV{GMAX_YOSYS} AND EXISTS "$ENV{GMAX_YOSYS}")
    execute_process(
        COMMAND "${GMAX_BINARY}" insert_scan "${fixture_dir}/scan_fixture.v"
                "${library}" "${mapping}" "${spec}" "${WORK_DIR}/netlist_report.json"
                --design "${WORK_DIR}/netlist.dfdb" --scan-map "${WORK_DIR}/netlist_map.json"
                --netlist "${WORK_DIR}/netlist_out.v" --def "${WORK_DIR}/netlist.def"
                --sdc "${sdc}" --top scan_top
        RESULT_VARIABLE result
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
    expect_exit("${result}" 0 "netlist insert_scan" "${err}" "${out}")
    check_contains("${out}" "flops: 64" "netlist flop count")
    check_contains("${out}" "chains: 8 (length 8..8, skew 0%)" "netlist chain plan")
    execute_process(
        COMMAND "${GMAX_BINARY}" run_drc "${WORK_DIR}/netlist.dfdb"
                "${WORK_DIR}/netlist_drc.json" --scan-map "${WORK_DIR}/netlist_map.json"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
    expect_exit("${result}" 0 "netlist run_drc" "${err}" "${out}")
    check_contains("${out}" "errors: 0, warnings: 0, waived: 0, clean: yes"
        "netlist DRC summary")
endif()
