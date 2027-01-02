# WP-106: fuzz targets for the Verilog (Yosys JSON netlist), Liberty and STIL/SPF
# readers, with seed corpora. The libFuzzer targets need clang's fuzzer runtime
# and are built only with -DGMAX_BUILD_FUZZERS=ON; the seed smoke test builds with
# every compiler and runs every corpus input through its reader, so a crash in a
# seed is a normal ctest failure.

option(GMAX_BUILD_FUZZERS "Build libFuzzer targets for the Verilog, Liberty and STIL readers" OFF)

if(GMAX_BUILD_FUZZERS)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "GMAX_BUILD_FUZZERS requires clang (libFuzzer)")
  endif()
  # libFuzzer writes new seeds into the corpus directory it is given, so the
  # tests run on a copy in the build directory and never dirty the source tree.
  set(GMAX_FUZZ_CORPUS_BUILD_DIR ${CMAKE_CURRENT_BINARY_DIR}/corpus)
  add_custom_target(fuzz_corpus
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_CURRENT_SOURCE_DIR}/corpus ${GMAX_FUZZ_CORPUS_BUILD_DIR}
    COMMENT "Copy fuzz seed corpus to the build directory")
  foreach(target fuzz_stil fuzz_liberty fuzz_yosys)
    add_executable(${target} ${target}.cpp)
    target_link_libraries(${target} PRIVATE gmax_core)
    target_compile_options(${target} PRIVATE -fsanitize=fuzzer,address,undefined
      -fno-omit-frame-pointer)
    target_link_options(${target} PRIVATE -fsanitize=fuzzer,address,undefined)
    add_dependencies(${target} fuzz_corpus)
  endforeach()
  add_test(NAME fuzz.stil
    COMMAND fuzz_stil -runs=500 ${GMAX_FUZZ_CORPUS_BUILD_DIR}/stil)
  add_test(NAME fuzz.liberty
    COMMAND fuzz_liberty -runs=500 ${GMAX_FUZZ_CORPUS_BUILD_DIR}/liberty)
  add_test(NAME fuzz.yosys
    COMMAND fuzz_yosys -runs=500 ${GMAX_FUZZ_CORPUS_BUILD_DIR}/yosys)
endif()

add_executable(fuzz_seed_smoke fuzz_seed_smoke.cpp)
target_link_libraries(fuzz_seed_smoke PRIVATE gmax_core)
target_compile_definitions(fuzz_seed_smoke PRIVATE
  GMAX_FUZZ_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus")
gmax_set_warnings(fuzz_seed_smoke)
gmax_set_sanitizers(fuzz_seed_smoke)

add_test(NAME fuzz.seeds COMMAND fuzz_seed_smoke)
