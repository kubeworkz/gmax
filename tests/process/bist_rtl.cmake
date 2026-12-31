# WP-513: compile the generated MATS+ and March C- controllers with Icarus
# Verilog and simulate them over a 4x4 memory. The clean run must match the
# March engine's signature; a stuck-at-1 cell must raise fail and move the
# signature. The test is only registered when iverilog and vvp are present.

foreach(required GMAX_IVERILOG GMAX_VVP FIXTURE_BINARY TESTBENCH WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

execute_process(
    COMMAND "${FIXTURE_BINARY}" "${WORK_DIR}"
    RESULT_VARIABLE fixture_result
    OUTPUT_VARIABLE fixture_out
    ERROR_VARIABLE fixture_err)
if(NOT "${fixture_result}" STREQUAL "0")
    message(FATAL_ERROR "fixture failed (${fixture_result}): ${fixture_err}${fixture_out}")
endif()

foreach(sequence mats_plus march_c_minus)
    string(REGEX MATCH "${sequence}=([0-9a-f]+)" match "${fixture_out}")
    if(NOT match)
        message(FATAL_ERROR "fixture printed no signature for ${sequence}: ${fixture_out}")
    endif()
    set(signature "${CMAKE_MATCH_1}")

    execute_process(
        COMMAND "${GMAX_IVERILOG}" -g2005 -s bist_controller_tb -o "${WORK_DIR}/${sequence}.vvp"
                "${TESTBENCH}" "${WORK_DIR}/${sequence}.v"
        RESULT_VARIABLE compile_result
        OUTPUT_VARIABLE compile_out
        ERROR_VARIABLE compile_err)
    if(NOT "${compile_result}" STREQUAL "0")
        message(FATAL_ERROR "iverilog failed for ${sequence} (${compile_result}): ${compile_err}${compile_out}")
    endif()

    foreach(stuck 0 1)
        execute_process(
            COMMAND "${GMAX_VVP}" "${WORK_DIR}/${sequence}.vvp"
                    "+EXPECTED=${signature}" "+STUCK=${stuck}"
            RESULT_VARIABLE sim_result
            OUTPUT_VARIABLE sim_out
            ERROR_VARIABLE sim_err)
        if(NOT "${sim_result}" STREQUAL "0")
            message(FATAL_ERROR "vvp failed for ${sequence} (stuck=${stuck}, ${sim_result}): ${sim_err}${sim_out}")
        endif()
        string(FIND "${sim_out}" "PASS" pass_position)
        string(FIND "${sim_out}" "FAIL" fail_position)
        if(pass_position EQUAL -1 OR NOT fail_position EQUAL -1)
            message(FATAL_ERROR "${sequence} stuck=${stuck} did not pass:\n${sim_out}${sim_err}")
        endif()
    endforeach()
endforeach()
