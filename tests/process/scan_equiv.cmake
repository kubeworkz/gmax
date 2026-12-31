# WP-101/WP-102: library-independent SE=0 equivalence proof for insert_scan.
# Runs the 64-flop fixture through mux-D insertion, ties the scan enable to 0
# in the inserted netlist, and proves all 64 output (and state) points equal
# the behavioral 64-flop gold model with Yosys equiv_make/equiv_simple. A
# deliberately corrupted copy must fail the same proof.

foreach(required GMAX_BINARY FIXTURE_BINARY GMAX_SOURCE_DIR WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

if(NOT DEFINED ENV{GMAX_YOSYS} OR NOT EXISTS "$ENV{GMAX_YOSYS}")
    message(STATUS "Skipping scan equivalence proof: GMAX_YOSYS is not set to an existing binary")
    return()
endif()

function(expect_exit result expected label err out)
    if(NOT "${result}" STREQUAL "${expected}")
        message(FATAL_ERROR
            "${label}: expected exit ${expected}, got ${result}: ${err}${out}")
    endif()
endfunction()

function(check_contains text needle label)
    string(FIND "${text}" "${needle}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "${label}: missing '${needle}' in:\n${text}")
    endif()
endfunction()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

set(fixture_dir "${GMAX_SOURCE_DIR}/tests/process")
set(library "${fixture_dir}/scan_fixture_liberty.lib")
set(mapping "${fixture_dir}/scan_fixture_mapping.json")
set(spec "${fixture_dir}/scan_fixture_spec.json")
set(sdc "${fixture_dir}/scan_fixture.sdc")
set(gold "${fixture_dir}/scan_equiv_gold.v")
set(design "${WORK_DIR}/design.dfdb")
set(scan_netlist "${WORK_DIR}/scan.v")
set(bad_netlist "${WORK_DIR}/scan_bad.v")
set(yosys "$ENV{GMAX_YOSYS}")

execute_process(
    COMMAND "${FIXTURE_BINARY}" "${design}" "${library}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "scan equivalence fixture" "${err}" "${out}")

execute_process(
    COMMAND "${GMAX_BINARY}" insert_scan "${design}" "${library}" "${mapping}" "${spec}"
            "${WORK_DIR}/scan_report.json"
            --design "${WORK_DIR}/scan.dfdb" --scan-map "${WORK_DIR}/scan_map.json"
            --netlist "${scan_netlist}" --def "${WORK_DIR}/scan.def" --sdc "${sdc}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "scan equivalence insert_scan" "${err}" "${out}")

# Build the Yosys equivalence script. The gold model uses only generic
# behavioral registers. In the inserted netlist the scan-only ports are
# removed from the module interface and scan enable is tied to 0, then the
# registers, clock and data net are compared with equiv_make/equiv_simple.
set(script_template [=[
read_verilog -sv "@GOLD@"
hierarchy -top scan_top
proc
opt_expr
opt_clean
rename scan_top gold
design -stash gold

read_verilog -sv "@NETLIST@"
hierarchy -top scan_top
proc
cd scan_top
delete -port w:\se w:\si_0 w:\si_1 w:\si_2 w:\si_3 w:\si_4 w:\si_5 w:\si_6 w:\si_7 w:\so_0 w:\so_1 w:\so_2 w:\so_3 w:\so_4 w:\so_5 w:\so_6 w:\so_7
connect -set \se 1'b0
opt_expr
opt_clean
cd ..
rename scan_top gate
design -stash gate

design -copy-from gold -as gold gold
design -copy-from gate -as gate gate
equiv_make gold gate equiv
prep -top equiv
equiv_simple -seq 2
equiv_status -assert
]=])

function(run_equiv_script template netlist script_path result_var out_var err_var)
    string(REPLACE "@GOLD@" "${gold}" script "${template}")
    string(REPLACE "@NETLIST@" "${netlist}" script "${script}")
    file(WRITE "${script_path}" "${script}")
    execute_process(
        COMMAND "${yosys}" -s "${script_path}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
    set(${result_var} "${result}" PARENT_SCOPE)
    set(${out_var} "${out}" PARENT_SCOPE)
    set(${err_var} "${err}" PARENT_SCOPE)
endfunction()

run_equiv_script("${script_template}" "${scan_netlist}" "${WORK_DIR}/scan_equiv.ys"
    result out err)
expect_exit("${result}" 0 "SE=0 equivalence proof" "${err}" "${out}")
check_contains("${out}" "Found 64 \$equiv cells in equiv:" "equivalence cell count")
check_contains("${out}" "Of those cells 64 are proven and 0 are unproven." "equivalence proof"
)
check_contains("${out}" "Equivalence successfully proven!" "equivalence verdict")

# Negative control: corrupt the functional D path of one scan mux and verify
# the proof rejects it. The check must not be a pass-through.
file(READ "${scan_netlist}" netlist_text)
string(REPLACE "assign scan_d_ff00 = se ? q08 : d;" "assign scan_d_ff00 = se ? q08 : ~d;"
    bad_text "${netlist_text}")
if(bad_text STREQUAL netlist_text)
    message(FATAL_ERROR "cannot build corrupted netlist for the equivalence control")
endif()
file(WRITE "${bad_netlist}" "${bad_text}")
run_equiv_script("${script_template}" "${bad_netlist}" "${WORK_DIR}/scan_equiv_bad.ys"
    bad_result bad_out bad_err)
if(bad_result STREQUAL "0")
    message(FATAL_ERROR "equivalence check accepted the corrupted netlist:\n${bad_out}${bad_err}")
endif()
check_contains("${bad_out}" "unproven \$equiv" "negative equivalence verdict")
