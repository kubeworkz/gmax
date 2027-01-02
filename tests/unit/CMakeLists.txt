add_executable(version_test
  version_test.cpp)

target_link_libraries(version_test PRIVATE gmax_core)

gmax_set_warnings(version_test)
gmax_set_sanitizers(version_test)

add_test(NAME version COMMAND version_test)

add_executable(db_test
  db_test.cpp)

target_link_libraries(db_test PRIVATE gmax_core)

gmax_set_warnings(db_test)
gmax_set_sanitizers(db_test)

add_test(NAME db COMMAND db_test)

add_executable(lib_test
  lib_test.cpp)

target_link_libraries(lib_test PRIVATE gmax_core)

gmax_set_warnings(lib_test)
gmax_set_sanitizers(lib_test)

add_test(NAME lib COMMAND lib_test)

add_executable(sim_test
  sim_test.cpp)

target_link_libraries(sim_test PRIVATE gmax_core)

gmax_set_warnings(sim_test)
gmax_set_sanitizers(sim_test)

add_test(NAME sim COMMAND sim_test)

add_executable(fault_test
  fault_test.cpp)

target_link_libraries(fault_test PRIVATE gmax_core)

gmax_set_warnings(fault_test)
gmax_set_sanitizers(fault_test)

add_test(NAME fault COMMAND fault_test)

add_executable(cli_test
  cli_test.cpp)

target_link_libraries(cli_test PRIVATE gmax_shell)

gmax_set_warnings(cli_test)
gmax_set_sanitizers(cli_test)

add_test(NAME cli COMMAND cli_test)

add_executable(atpg_cli_fixture
  atpg_cli_fixture.cpp)

target_link_libraries(atpg_cli_fixture PRIVATE gmax_core)

gmax_set_warnings(atpg_cli_fixture)
gmax_set_sanitizers(atpg_cli_fixture)

add_executable(capture_refusal_fixture
  capture_refusal_fixture.cpp)

target_link_libraries(capture_refusal_fixture PRIVATE gmax_core)

gmax_set_warnings(capture_refusal_fixture)
gmax_set_sanitizers(capture_refusal_fixture)

add_executable(cross_domain_fixture
  cross_domain_fixture.cpp)

target_link_libraries(cross_domain_fixture PRIVATE gmax_core)

gmax_set_warnings(cross_domain_fixture)
gmax_set_sanitizers(cross_domain_fixture)

add_executable(fault_cli_test
  fault_cli_test.cpp)

target_link_libraries(fault_cli_test PRIVATE gmax_shell)

gmax_set_warnings(fault_cli_test)
gmax_set_sanitizers(fault_cli_test)

add_test(NAME fault_cli COMMAND fault_cli_test)

add_executable(macro_cli_fixture
  macro_cli_fixture.cpp)

target_link_libraries(macro_cli_fixture PRIVATE gmax_core)

gmax_set_warnings(macro_cli_fixture)
gmax_set_sanitizers(macro_cli_fixture)

add_executable(fault_cli_fixture
  fault_cli_fixture.cpp)

target_link_libraries(fault_cli_fixture PRIVATE gmax_core)

gmax_set_warnings(fault_cli_fixture)
gmax_set_sanitizers(fault_cli_fixture)

# No test of its own: the sdc_clocks process test runs this fixture so its
# sequential design does not have to pass through Yosys.
add_executable(clock_domain_fixture
  clock_domain_fixture.cpp)

target_link_libraries(clock_domain_fixture PRIVATE gmax_core)

gmax_set_warnings(clock_domain_fixture)
gmax_set_sanitizers(clock_domain_fixture)

add_executable(fault_list_test
  fault_list_test.cpp)

target_link_libraries(fault_list_test PRIVATE gmax_core)

gmax_set_warnings(fault_list_test)
gmax_set_sanitizers(fault_list_test)

add_test(NAME fault_list COMMAND fault_list_test)

add_executable(fault_file_test
  fault_file_test.cpp)

target_link_libraries(fault_file_test PRIVATE gmax_core)

gmax_set_warnings(fault_file_test)
gmax_set_sanitizers(fault_file_test)

add_test(NAME fault_file COMMAND fault_file_test)

add_executable(implication_test
  implication_test.cpp)

target_link_libraries(implication_test PRIVATE gmax_core)

gmax_set_warnings(implication_test)
gmax_set_sanitizers(implication_test)

add_test(NAME implication COMMAND implication_test)

add_executable(podem_test
  podem_test.cpp)

target_link_libraries(podem_test PRIVATE gmax_core)

gmax_set_warnings(podem_test)
gmax_set_sanitizers(podem_test)

add_test(NAME podem COMMAND podem_test)

add_executable(sat_test
  sat_test.cpp)

target_link_libraries(sat_test PRIVATE gmax_core)

gmax_set_warnings(sat_test)
gmax_set_sanitizers(sat_test)

add_test(NAME sat COMMAND sat_test)

add_executable(yosys_test
  yosys_test.cpp)

target_link_libraries(yosys_test PRIVATE gmax_core)

target_compile_definitions(yosys_test PRIVATE GMAX_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

gmax_set_warnings(yosys_test)
gmax_set_sanitizers(yosys_test)

add_test(NAME yosys COMMAND yosys_test)

add_executable(sdc_test
  sdc_test.cpp)

target_link_libraries(sdc_test PRIVATE gmax_core)

gmax_set_warnings(sdc_test)
gmax_set_sanitizers(sdc_test)

add_test(NAME sdc COMMAND sdc_test)

add_executable(sdc_cli_test
  sdc_cli_test.cpp)

target_link_libraries(sdc_cli_test PRIVATE gmax_shell)

gmax_set_warnings(sdc_cli_test)
gmax_set_sanitizers(sdc_cli_test)

add_test(NAME sdc_cli COMMAND sdc_cli_test)

add_executable(constraints_test
  constraints_test.cpp)

target_link_libraries(constraints_test PRIVATE gmax_core)

gmax_set_warnings(constraints_test)
gmax_set_sanitizers(constraints_test)

add_test(NAME constraints COMMAND constraints_test)

add_executable(capture_test
  capture_test.cpp)

target_link_libraries(capture_test PRIVATE gmax_core)

gmax_set_warnings(capture_test)
gmax_set_sanitizers(capture_test)

add_test(NAME capture COMMAND capture_test)

add_executable(capture_profile_test
  capture_profile_test.cpp)

target_link_libraries(capture_profile_test PRIVATE gmax_core)

gmax_set_warnings(capture_profile_test)
gmax_set_sanitizers(capture_profile_test)

add_test(NAME capture_profile COMMAND capture_profile_test)

add_executable(capture_refusal_test
  capture_refusal_test.cpp)

target_link_libraries(capture_refusal_test PRIVATE gmax_core)

gmax_set_warnings(capture_refusal_test)
gmax_set_sanitizers(capture_refusal_test)

add_test(NAME capture_refusal COMMAND capture_refusal_test)

add_executable(capture_mask_test
  capture_mask_test.cpp)

target_link_libraries(capture_mask_test PRIVATE gmax_core)

gmax_set_warnings(capture_mask_test)
gmax_set_sanitizers(capture_mask_test)

add_test(NAME capture_mask COMMAND capture_mask_test)

add_executable(pattern_test
  pattern_test.cpp)

target_link_libraries(pattern_test PRIVATE gmax_core)

gmax_set_warnings(pattern_test)
gmax_set_sanitizers(pattern_test)

add_test(NAME pattern COMMAND pattern_test)

add_executable(pattern_replay_fixture
  pattern_replay_fixture.cpp)

target_link_libraries(pattern_replay_fixture PRIVATE gmax_core)

gmax_set_warnings(pattern_replay_fixture)
gmax_set_sanitizers(pattern_replay_fixture)

add_executable(scan_map_test
  scan_map_test.cpp)

target_link_libraries(scan_map_test PRIVATE gmax_core)

gmax_set_warnings(scan_map_test)
gmax_set_sanitizers(scan_map_test)

add_executable(scan_insert_test
  scan_insert_test.cpp)
target_link_libraries(scan_insert_test PRIVATE gmax_core)
gmax_set_warnings(scan_insert_test)
gmax_set_sanitizers(scan_insert_test)
add_test(NAME scan_insert COMMAND scan_insert_test)

add_test(NAME scan_map COMMAND scan_map_test)

add_executable(scan_frame_test
  scan_frame_test.cpp)

target_link_libraries(scan_frame_test PRIVATE gmax_core)

gmax_set_warnings(scan_frame_test)
gmax_set_sanitizers(scan_frame_test)

add_test(NAME scan_frame COMMAND scan_frame_test)

add_executable(stil_test
  stil_test.cpp)

target_link_libraries(stil_test PRIVATE gmax_core)

gmax_set_warnings(stil_test)
gmax_set_sanitizers(stil_test)

add_test(NAME stil COMMAND stil_test)

add_executable(drc_test
  drc_test.cpp)
target_link_libraries(drc_test PRIVATE gmax_core)
gmax_set_warnings(drc_test)
gmax_set_sanitizers(drc_test)

add_test(NAME drc COMMAND drc_test)

add_executable(bist_test
  bist_test.cpp)
target_link_libraries(bist_test PRIVATE gmax_core)
gmax_set_warnings(bist_test)
gmax_set_sanitizers(bist_test)

add_test(NAME bist COMMAND bist_test)

add_executable(collar_test
  collar_test.cpp)
target_link_libraries(collar_test PRIVATE gmax_core)
gmax_set_warnings(collar_test)
gmax_set_sanitizers(collar_test)

add_test(NAME collar COMMAND collar_test)

add_executable(sram_test
  sram_test.cpp)
target_link_libraries(sram_test PRIVATE gmax_core)
gmax_set_warnings(sram_test)
gmax_set_sanitizers(sram_test)

add_test(NAME sram COMMAND sram_test)

add_executable(scan_fixture
  scan_fixture.cpp)
target_link_libraries(scan_fixture PRIVATE gmax_core)
gmax_set_warnings(scan_fixture)
gmax_set_sanitizers(scan_fixture)

add_executable(compact_test
  compact_test.cpp)
target_link_libraries(compact_test PRIVATE gmax_core)
gmax_set_warnings(compact_test)
gmax_set_sanitizers(compact_test)
add_test(NAME compact COMMAND compact_test)

add_executable(compact_fixture
  compact_fixture.cpp)
target_link_libraries(compact_fixture PRIVATE gmax_core)
gmax_set_warnings(compact_fixture)
gmax_set_sanitizers(compact_fixture)

add_executable(bist_rtl_fixture
  bist_rtl_fixture.cpp)
target_link_libraries(bist_rtl_fixture PRIVATE gmax_core)
gmax_set_warnings(bist_rtl_fixture)
gmax_set_sanitizers(bist_rtl_fixture)

add_executable(bscan_test
  bscan_test.cpp)
target_link_libraries(bscan_test PRIVATE gmax_core)
gmax_set_warnings(bscan_test)
gmax_set_sanitizers(bscan_test)
add_test(NAME bscan COMMAND bscan_test)

add_executable(bscan_fixture
  bscan_fixture.cpp)
target_link_libraries(bscan_fixture PRIVATE gmax_core)
gmax_set_warnings(bscan_fixture)
gmax_set_sanitizers(bscan_fixture)

add_executable(bscan_insert_test
  bscan_insert_test.cpp)
target_link_libraries(bscan_insert_test PRIVATE gmax_core)
gmax_set_warnings(bscan_insert_test)
gmax_set_sanitizers(bscan_insert_test)
add_test(NAME bscan_insert COMMAND bscan_insert_test)

add_executable(transition_test
  transition_test.cpp)
target_link_libraries(transition_test PRIVATE gmax_core)
gmax_set_warnings(transition_test)
gmax_set_sanitizers(transition_test)
add_test(NAME transition COMMAND transition_test)

add_executable(compress_test
  compress_test.cpp)
target_link_libraries(compress_test PRIVATE gmax_core)
gmax_set_warnings(compress_test)
gmax_set_sanitizers(compress_test)
add_test(NAME compress COMMAND compress_test)

add_executable(pattern_writer_test
  pattern_writer_test.cpp)
target_link_libraries(pattern_writer_test PRIVATE gmax_core)
gmax_set_warnings(pattern_writer_test)
gmax_set_sanitizers(pattern_writer_test)
add_test(NAME pattern_writer COMMAND pattern_writer_test)

add_executable(fault_report_test
  fault_report_test.cpp)
target_link_libraries(fault_report_test PRIVATE gmax_core)
gmax_set_warnings(fault_report_test)
gmax_set_sanitizers(fault_report_test)
add_test(NAME fault_report COMMAND fault_report_test)

add_executable(full_design_fixture
  full_design_fixture.cpp)
target_link_libraries(full_design_fixture PRIVATE gmax_core)
gmax_set_warnings(full_design_fixture)
gmax_set_sanitizers(full_design_fixture)

add_executable(bist_extensions_test
  bist_extensions_test.cpp)
target_link_libraries(bist_extensions_test PRIVATE gmax_core)
gmax_set_warnings(bist_extensions_test)
gmax_set_sanitizers(bist_extensions_test)
add_test(NAME bist_extensions COMMAND bist_extensions_test)

add_executable(bist_design_fixture
  bist_design_fixture.cpp)
target_link_libraries(bist_design_fixture PRIVATE gmax_core)
gmax_set_warnings(bist_design_fixture)
gmax_set_sanitizers(bist_design_fixture)
