# WP-101/WP-102: library-independent SE=0 equivalence proof for insert_scan.
# Runs the 64-flop fixture through mux-D, hybrid, dedicated and hybrid-fallback
# insertion, ties the scan enable to 0 in the inserted netlist, and proves all
# 64 output (and state) points equal the behavioral 64-flop gold model with
# Yosys equiv_make/equiv_simple. Dedicated scan cells use the fixture library
# test_cell semantics (SE selects SI, SE=0 selects D). A deliberately
# corrupted copy of each netlist must fail the same proof.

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
set(cells "${fixture_dir}/scan_equiv_cell_models.v")
set(design "${WORK_DIR}/design.dfdb")
set(yosys "$ENV{GMAX_YOSYS}")

execute_process(
    COMMAND "${FIXTURE_BINARY}" "${design}" "${library}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
expect_exit("${result}" 0 "scan equivalence fixture" "${err}" "${out}")

# A mapping row without scan_equivalent_cell makes hybrid fall back to mux-D.
file(READ "${mapping}" mapping_text)
string(REPLACE "\"scan_equivalent_cell\": \"SDFF_X1\","
    "\"scan_equivalent_cell\": \"\"," fallback_mapping_text "${mapping_text}")
if(fallback_mapping_text STREQUAL mapping_text)
    message(FATAL_ERROR "cannot build the hybrid-fallback mapping")
endif()
set(fallback_mapping "${WORK_DIR}/fallback_mapping.json")
file(WRITE "${fallback_mapping}" "${fallback_mapping_text}")

# Build the Yosys equivalence script. The gold model uses only generic
# behavioral registers. Dedicated scan cells use the fixture library test_cell
# semantics from scan_equiv_cell_models.v. In the inserted netlist the scan-only
# ports are removed from the module interface and scan enable is tied to 0,
# then the registers, clock and data net are compared with equiv_make and
# equiv_simple.
set(script_template [=[
read_verilog -sv "@GOLD@"
hierarchy -top scan_top
proc
opt_expr
opt_clean
rename scan_top gold
design -stash gold

read_verilog -sv "@CELLS@"
read_verilog -sv "@NETLIST@"
hierarchy -top scan_top
proc
flatten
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
    string(REPLACE "@CELLS@" "${cells}" script "${script}")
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

function(run_style style tag expected_cells mapping_file)
    file(READ "${spec}" spec_text)
    string(REPLACE "\"scan_style\": \"mux_d\"" "\"scan_style\": \"${style}\""
        style_spec_text "${spec_text}")
    set(style_spec "${WORK_DIR}/${tag}_spec.json")
    file(WRITE "${style_spec}" "${style_spec_text}")

    set(netlist "${WORK_DIR}/${tag}.v")
    execute_process(
        COMMAND "${GMAX_BINARY}" insert_scan "${design}" "${library}" "${mapping_file}"
                "${style_spec}" "${WORK_DIR}/${tag}_report.json"
                --design "${WORK_DIR}/${tag}.dfdb"
                --scan-map "${WORK_DIR}/${tag}_map.json"
                --netlist "${netlist}" --def "${WORK_DIR}/${tag}.def" --sdc "${sdc}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
    expect_exit("${result}" 0 "${tag} insert_scan" "${err}" "${out}")
    check_contains("${out}" "${expected_cells}" "${tag} cell style line")

    run_equiv_script("${script_template}" "${netlist}" "${WORK_DIR}/${tag}_equiv.ys"
        result out err)
    expect_exit("${result}" 0 "${tag} SE=0 equivalence proof" "${err}" "${out}")
    check_contains("${out}" "Found 64 \$equiv cells in equiv:" "${tag} equivalence cell count")
    check_contains("${out}" "Of those cells 64 are proven and 0 are unproven."
        "${tag} equivalence proof")
    check_contains("${out}" "Equivalence successfully proven!" "${tag} equivalence verdict")

    # Negative control: corrupt the functional D path of one scan cell and
    # verify the proof rejects it. The check must not be a pass-through.
    file(READ "${netlist}" netlist_text)
    if(netlist_text MATCHES "SDFF_X1 ff00")
        string(REPLACE "SDFF_X1 ff00 (.D(d)," "SDFF_X1 ff00 (.D(~d),"
            bad_text "${netlist_text}")
    else()
        string(REPLACE "assign scan_d_ff00 = se ? q08 : d;"
            "assign scan_d_ff00 = se ? q08 : ~d;" bad_text "${netlist_text}")
    endif()
    if(bad_text STREQUAL netlist_text)
        message(FATAL_ERROR "cannot build corrupted ${tag} netlist for the equivalence control")
    endif()
    set(bad_netlist "${WORK_DIR}/${tag}_bad.v")
    file(WRITE "${bad_netlist}" "${bad_text}")
    run_equiv_script("${script_template}" "${bad_netlist}" "${WORK_DIR}/${tag}_equiv_bad.ys"
        bad_result bad_out bad_err)
    if(bad_result STREQUAL "0")
        message(FATAL_ERROR "equivalence check accepted the corrupted ${tag} netlist:\n${bad_out}${bad_err}")
    endif()
    check_contains("${bad_out}" "unproven \$equiv" "${tag} negative equivalence verdict")
endfunction()

run_style("mux_d" "mux_d" "scan cells: 64 (mux_d 64, dedicated 0)" "${mapping}")
run_style("hybrid" "hybrid" "scan cells: 64 (mux_d 0, dedicated 64)" "${mapping}")
run_style("dedicated" "dedicated" "scan cells: 64 (mux_d 0, dedicated 64)" "${mapping}")
run_style("hybrid" "hybrid_fallback" "scan cells: 64 (mux_d 64, dedicated 0)"
    "${fallback_mapping}")
