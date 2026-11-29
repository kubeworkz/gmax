# WP-104 section 4: condition 2 is a membership test over the map, not a count of
# scan cells. The fixture design labels all eight clk_a elements scan cells, so the
# count predicate accepts the sequential procedure; a map that leaves two of them
# out of every chain is the mutation that separates the two predicates. It must
# refuse, and the fact line must say 6 of 8, and the same design and procedure must
# still grade with no map and with a complete one.
#
# A refusal owes what section 4 asks of every condition: exit 2, one header, no fault
# count, no report directory. The provisional `--scan-map` reader owes the same for a
# document the design cannot satisfy: an unknown cell and a duplicated cell refuse.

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
    COMMAND "${FIXTURE_BINARY}" full-scan "${WORK_DIR}/full.dfdb" "${WORK_DIR}/full.faults"
    RESULT_VARIABLE fixture_result
    OUTPUT_VARIABLE fixture_out
    ERROR_VARIABLE fixture_err)
if(NOT "${fixture_result}" STREQUAL "0")
    message(FATAL_ERROR "fixture full-scan failed (${fixture_result}): ${fixture_err}${fixture_out}")
endif()

# clk_a first, so clk_a is the domain section 2 asks about.
file(WRITE "${WORK_DIR}/sequential.json"
    "{\"capture\": {\"kind\": \"sequential\", \"cycles\": [\n"
    "  {\"groups\": [{\"clocks\": [\"clk_a\"], \"edge\": 0}]},\n"
    "  {\"groups\": [{\"clocks\": [\"clk_b\"], \"edge\": 0}]}]}}\n")

# Six of the eight clk_a cells are in the chain; clk_a0 and clk_a7 are in none. A
# cell is named by the net it drives, which is the only per-gate name the flattened
# netlist keeps.
file(WRITE "${WORK_DIR}/partial.json"
    "{\"scan_enable\": \"se\", \"chains\": [{\"name\": \"chain0\", \"scan_in\": \"si\",\n"
    "  \"scan_out\": \"so\", \"cells\": [\"n_a1\", \"n_a2\", \"n_a3\", \"n_a4\", \"n_a5\",\n"
    "  \"n_a6\"]}]}\n")

file(WRITE "${WORK_DIR}/complete.json"
    "{\"chains\": [{\"name\": \"chain0\", \"cells\": [\"n_a0\", \"n_a1\", \"n_a2\", \"n_a3\",\n"
    "  \"n_a4\", \"n_a5\", \"n_a6\", \"n_a7\"]}]}\n")

file(WRITE "${WORK_DIR}/unknown.json"
    "{\"chains\": [{\"cells\": [\"n_a0\", \"n_missing\"]}]}\n")

file(WRITE "${WORK_DIR}/duplicate.json"
    "{\"chains\": [{\"cells\": [\"n_a0\", \"n_a1\"]}, {\"cells\": [\"n_a0\"]}]}\n")

file(SHA256 "${WORK_DIR}/full.dfdb" hash_before)

# 1. The set predicate: 6 of 8 clk_a cells are in the map, so the domain is neither
#    fully scanned nor masked and the fact states how far it is from scanned.
execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/full.dfdb" "${WORK_DIR}/full.faults"
            100000 0 "${WORK_DIR}/partial-report" --profile "${WORK_DIR}/sequential.json"
            --scan-map "${WORK_DIR}/partial.json"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "2")
    message(FATAL_ERROR "an unstitched domain returned ${result}, expected 2: ${err}${out}")
endif()
check_contains("${err}" "gmax: cannot apply the capture procedure; refusing to grade" "header")
check_contains("${err}"
    "gmax:   intermediate-state: domain 'clk_a' in cycle 0 is neither fully scanned nor masked"
    "the finding names the cycle and the clock")
check_contains("${err}" "gmax:     6 of 8 flops on 'clk_a' are scan cells"
    "the fact counts the mapped cells, not the scan-labelled ones")

string(REGEX MATCHALL "refusing to grade" headers "${err}")
list(LENGTH headers header_count)
if(NOT header_count EQUAL 1)
    message(FATAL_ERROR "expected one header, found ${header_count}: ${err}")
endif()
if(out MATCHES "raw faults:")
    message(FATAL_ERROR "a refused run printed fault counts: ${out}")
endif()
if(EXISTS "${WORK_DIR}/partial-report")
    message(FATAL_ERROR "a refused run left a report directory")
endif()

# Determinism: the same inputs print the same block, byte for byte.
execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/full.dfdb" "${WORK_DIR}/full.faults"
            100000 0 "${WORK_DIR}/partial-report" --profile "${WORK_DIR}/sequential.json"
            --scan-map "${WORK_DIR}/partial.json"
    RESULT_VARIABLE repeat_result
    OUTPUT_VARIABLE repeat_out
    ERROR_VARIABLE repeat_err)
if(NOT "${repeat_result}" STREQUAL "2")
    message(FATAL_ERROR "the repeat run returned ${repeat_result}, expected 2: ${repeat_err}")
endif()
if(NOT "${repeat_err}" STREQUAL "${err}")
    message(FATAL_ERROR
        "the refusal block is not deterministic:\nfirst:\n${err}\nsecond:\n${repeat_err}")
endif()

file(SHA256 "${WORK_DIR}/full.dfdb" hash_after)
if(NOT hash_before STREQUAL hash_after)
    message(FATAL_ERROR "a refused run rewrote the database")
endif()

# 2. The mutation, stated: the same design and procedure with no map at all grade,
#    because every clk_a element is a scan cell. A count predicate passes here, so
#    the refusal above is the map's verdict and not the netlist's.
execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/full.dfdb" "${WORK_DIR}/full.faults"
            100000 0 "${WORK_DIR}/derived-report" --profile "${WORK_DIR}/sequential.json"
    RESULT_VARIABLE derived_result
    OUTPUT_VARIABLE derived_out
    ERROR_VARIABLE derived_err)
if(NOT "${derived_result}" STREQUAL "0")
    message(FATAL_ERROR
        "the derived-map run must grade, returned ${derived_result}: ${derived_err}${derived_out}")
endif()
check_absent("${derived_err}" "intermediate-state" "the count predicate accepts the design")
file(READ "${WORK_DIR}/derived-report/manifest.json" derived_manifest)
check_contains("${derived_manifest}" "\"scan_map\":{\"hash\":\"" "the derived run names its map")
string(FIND "${derived_manifest}" "\"scan_map\":" scan_map_position)
string(SUBSTRING "${derived_manifest}" ${scan_map_position} 70 derived_scan_map)
check_contains("${derived_scan_map}" "\"derived\":true" "the derived run reports a derived map")

# 3. The other boundary: a complete map describes the same cells the fallback map
#    derives, so it grades, and the run records that the map came from a file.
execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/full.dfdb" "${WORK_DIR}/full.faults"
            100000 0 "${WORK_DIR}/complete-report" --profile "${WORK_DIR}/sequential.json"
            --scan-map "${WORK_DIR}/complete.json"
    RESULT_VARIABLE complete_result
    OUTPUT_VARIABLE complete_out
    ERROR_VARIABLE complete_err)
if(NOT "${complete_result}" STREQUAL "0")
    message(FATAL_ERROR
        "a complete map must grade, returned ${complete_result}: ${complete_err}${complete_out}")
endif()
if(NOT complete_out MATCHES "raw faults:")
    message(FATAL_ERROR "the complete-map run printed no fault count: ${complete_out}")
endif()
file(READ "${WORK_DIR}/complete-report/manifest.json" complete_manifest)
string(FIND "${complete_manifest}" "\"scan_map\":" complete_position)
string(SUBSTRING "${complete_manifest}" ${complete_position} 70 complete_scan_map)
check_contains("${complete_scan_map}" "\"derived\":false"
    "a map read from a file is not a derived map")

# 4. The reader refuses a cell the design does not have, rather than dropping it: a
#    partial map must not pass as a whole one.
execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/full.dfdb" "${WORK_DIR}/full.faults"
            100000 0 "${WORK_DIR}/unknown-report" --profile "${WORK_DIR}/sequential.json"
            --scan-map "${WORK_DIR}/unknown.json"
    RESULT_VARIABLE unknown_result
    OUTPUT_VARIABLE unknown_out
    ERROR_VARIABLE unknown_err)
if(NOT "${unknown_result}" STREQUAL "2")
    message(FATAL_ERROR
        "an unknown cell returned ${unknown_result}, expected 2: ${unknown_err}${unknown_out}")
endif()
check_contains("${unknown_err}" "gmax: scan-map-invalid: net 'n_missing' is not in the design"
    "the finding names the cell and the document position")
check_contains("${unknown_err}" "chains[0].cells[1]" "the finding names the document position")
check_absent("${unknown_err}" "cannot apply the capture procedure"
    "a bad document is not a capture refusal")
if(EXISTS "${WORK_DIR}/unknown-report")
    message(FATAL_ERROR "an invalid map left a report directory")
endif()

# 5. A cell named twice is refused with the position of the second mention.
execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/full.dfdb" "${WORK_DIR}/full.faults"
            100000 0 "${WORK_DIR}/duplicate-report" --profile "${WORK_DIR}/sequential.json"
            --scan-map "${WORK_DIR}/duplicate.json"
    RESULT_VARIABLE duplicate_result
    OUTPUT_VARIABLE duplicate_out
    ERROR_VARIABLE duplicate_err)
if(NOT "${duplicate_result}" STREQUAL "2")
    message(FATAL_ERROR
        "a duplicated cell returned ${duplicate_result}, expected 2: "
        "${duplicate_err}${duplicate_out}")
endif()
check_contains("${duplicate_err}" "gmax: scan-map-invalid: cell 'n_a0' is named a second time"
    "a duplicated cell is refused")
check_contains("${duplicate_err}" "chains[1].cells[0]" "the finding names the second position")
if(EXISTS "${WORK_DIR}/duplicate-report")
    message(FATAL_ERROR "a duplicated map left a report directory")
endif()

# 6. An empty path is a usage error rather than a silent fall back to the derived
#    map: the flag was given, so the run must not ignore it. Usage is exit 1, the
#    same status `--profile` gives an empty path.
execute_process(
    COMMAND "${GMAX_BINARY}" run_atpg "${WORK_DIR}/full.dfdb" "${WORK_DIR}/full.faults"
            100000 0 "${WORK_DIR}/empty-report" --scan-map ""
    RESULT_VARIABLE empty_result
    OUTPUT_VARIABLE empty_out
    ERROR_VARIABLE empty_err)
if(NOT "${empty_result}" STREQUAL "1")
    message(FATAL_ERROR "an empty scan-map path returned ${empty_result}, expected 1")
endif()
check_contains("${empty_err}" "scan-map path must not be empty" "the usage error names the option")
