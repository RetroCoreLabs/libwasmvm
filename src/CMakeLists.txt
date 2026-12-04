# snxwasm - WebAssembly engine library for sintranx.
#
# SPDX-License-Identifier: MIT
# Copyright (C) 2026 RetroCore Labs
#
# Build:  cmake -S src -B build && cmake --build build -j8
# Test:   cd build && ctest --output-on-failure </dev/null
# Sanitizers: add -DSNXW_SANITIZE=ON (address + undefined behaviour).

cmake_minimum_required(VERSION 3.16)
project(snxwasm VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

option(SNXW_SANITIZE "Build with address and undefined-behaviour sanitizers" OFF)
# Tests and the spec runner: on when snxwasm is built by itself, off when another project
# (sintranx) adds it as a subdirectory to get the library only.
option(SNXW_BUILD_TESTS "Build the unit tests and the spec test runner" ${PROJECT_IS_TOP_LEVEL})
option(SNXW_WERROR "Treat warnings as errors (CI only)" OFF)

# Tier A warnings of the house C standard.
set(SNXW_WARNINGS
    -Wall -Wextra
    -Wformat=2 -Wimplicit-fallthrough
    -Wstrict-prototypes -Wmissing-prototypes -Wold-style-definition
    -Wshadow -Wpointer-arith -Wundef -Wvla -Wwrite-strings
    -Werror=implicit-function-declaration
    -Werror=incompatible-pointer-types
    -Werror=int-conversion
    -Werror=format-security)
if(SNXW_WERROR)
    list(APPEND SNXW_WARNINGS -Werror)
endif()

if(SNXW_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

add_library(snxwasm STATIC
    lib/snxw_leb.c
    lib/snxw_module.c
    lib/snxw_sections.c
    lib/snxw_segments.c
    lib/snxw_types.c
    lib/snxw_validate.c
    lib/snxw_vbody.c
    lib/snxw_instance.c
    lib/snxw_exec.c
    lib/snxw_numeric.c
    lib/snxw_simd.c
    lib/snxw_snx.c)
target_include_directories(snxwasm PUBLIC include)
# libm: sqrt, ceil, floor, trunc, nearbyint for the float instructions (spec 4.3.3).
target_link_libraries(snxwasm PUBLIC m)
target_compile_options(snxwasm PRIVATE ${SNXW_WARNINGS})

if(SNXW_BUILD_TESTS)
enable_testing()

add_executable(snxw_unit_tests
    tests/test_main.c
    tests/test_leb.c
    tests/test_decode.c
    tests/test_modules.c
    tests/test_fuzz.c
    tests/test_build.c
    tests/test_validate.c
    tests/test_exec.c
    tests/test_link.c
    tests/test_simd.c
    tests/test_snx.c)
target_link_libraries(snxw_unit_tests PRIVATE snxwasm)
target_compile_options(snxw_unit_tests PRIVATE ${SNXW_WARNINGS})

add_test(NAME leb COMMAND snxw_unit_tests leb_)
add_test(NAME decode COMMAND snxw_unit_tests decode_)
add_test(NAME fuzz COMMAND snxw_unit_tests fuzz_)
add_test(NAME validate COMMAND snxw_unit_tests validate_)
add_test(NAME exec COMMAND snxw_unit_tests exec_)
add_test(NAME link COMMAND snxw_unit_tests link_)
add_test(NAME simd COMMAND snxw_unit_tests simd_)
add_test(NAME snx COMMAND snxw_unit_tests snx_)
# The --results mode the CI test report reads: one "PASS name" line per test.
add_test(NAME unit_results COMMAND snxw_unit_tests --results leb_)
set_tests_properties(unit_results PROPERTIES PASS_REGULAR_EXPRESSION "PASS leb_")

# The CI test report generator (src/tools/test_report.py) and its tests.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME test_report
             COMMAND ${Python3_EXECUTABLE} -m unittest -v test_test_report
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tools)
    # The docs site generator (src/docs-site/gen_site.py) and its tests.
    add_test(NAME gen_site
             COMMAND ${Python3_EXECUTABLE} -m unittest -v test_gen_site
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/docs-site)
endif()

# Spec test suite runner (src/tools/snxw_wast.c): not part of the library.
add_executable(snxw_wast tools/snxw_wast.c tools/snxw_json.c)
target_link_libraries(snxw_wast PRIVATE snxwasm)
target_compile_options(snxw_wast PRIVATE ${SNXW_WARNINGS})

# The official spec test suite (submodule external/testsuite), converted by
# the wast2json tool of wabt (a build-machine tool, not part of this
# repository) and run by snxw_wast. Without wast2json the test reports
# NOT RUN and fails.
find_program(SNXW_WAST2JSON wast2json)
add_test(NAME spec
         COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools/run-spec.sh
                 ${SNXW_WAST2JSON}
                 ${CMAKE_CURRENT_SOURCE_DIR}/external/testsuite
                 $<TARGET_FILE:snxw_wast>
                 ${CMAKE_CURRENT_BINARY_DIR}/spec)
endif()
