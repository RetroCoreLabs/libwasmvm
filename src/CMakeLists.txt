# libwasmvm - a small WebAssembly engine library in C, resumable and isolated,
# with the .snx add-on library (libwasmvm_snx) beside it.
#
# SPDX-License-Identifier: MIT
# Copyright (C) 2026 RetroCore Labs
#
# Build:  cmake -S src -B build && cmake --build build -j8
# Test:   cd build && ctest --output-on-failure </dev/null
# Sanitizers: add -DWASMVM_SANITIZE=ON (address + undefined behaviour).

cmake_minimum_required(VERSION 3.16)
project(libwasmvm VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

option(WASMVM_SANITIZE "Build with address and undefined-behaviour sanitizers" OFF)
# Tests and the spec runner: on when libwasmvm is built by itself, off when another project
# (sintranx) adds it as a subdirectory to get the library only.
option(WASMVM_BUILD_TESTS "Build the unit tests and the spec test runner" ${PROJECT_IS_TOP_LEVEL})
option(WASMVM_WERROR "Treat warnings as errors (CI only)" OFF)

# Tier A warnings of the house C standard.
set(WASMVM_WARNINGS
    -Wall -Wextra
    -Wformat=2 -Wimplicit-fallthrough
    -Wstrict-prototypes -Wmissing-prototypes -Wold-style-definition
    -Wshadow -Wpointer-arith -Wundef -Wvla -Wwrite-strings
    -Werror=implicit-function-declaration
    -Werror=incompatible-pointer-types
    -Werror=int-conversion
    -Werror=format-security)
if(WASMVM_WERROR)
    list(APPEND WASMVM_WARNINGS -Werror)
endif()

if(WASMVM_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

# The engine: target wasmvm, file libwasmvm.a. It knows nothing of any add-on.
add_library(wasmvm STATIC
    lib/wasmvm_leb.c
    lib/wasmvm_module.c
    lib/wasmvm_sections.c
    lib/wasmvm_segments.c
    lib/wasmvm_types.c
    lib/wasmvm_validate.c
    lib/wasmvm_vbody.c
    lib/wasmvm_instance.c
    lib/wasmvm_exec.c
    lib/wasmvm_numeric.c
    lib/wasmvm_simd.c)
target_include_directories(wasmvm PUBLIC include)
# libm: sqrt, ceil, floor, trunc, nearbyint for the float instructions (spec 4.3.3).
target_link_libraries(wasmvm PUBLIC m)
target_compile_options(wasmvm PRIVATE ${WASMVM_WARNINGS})

# Add-on: the .snx custom sections reader (src/addons/snx, docs/snx-format.md Part B).
# Target wasmvm_snx, file libwasmvm_snx.a; built on the engine. It uses the engine's
# private name reader, so it sees src/lib privately.
add_library(wasmvm_snx STATIC addons/snx/wasmvm_snx.c)
target_include_directories(wasmvm_snx PUBLIC addons/snx/include PRIVATE lib)
target_link_libraries(wasmvm_snx PUBLIC wasmvm)
target_compile_options(wasmvm_snx PRIVATE ${WASMVM_WARNINGS})

if(WASMVM_BUILD_TESTS)
enable_testing()

add_executable(wasmvm_unit_tests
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
target_link_libraries(wasmvm_unit_tests PRIVATE wasmvm wasmvm_snx)
target_compile_options(wasmvm_unit_tests PRIVATE ${WASMVM_WARNINGS})

add_test(NAME leb COMMAND wasmvm_unit_tests leb_)
add_test(NAME decode COMMAND wasmvm_unit_tests decode_)
add_test(NAME fuzz COMMAND wasmvm_unit_tests fuzz_)
add_test(NAME validate COMMAND wasmvm_unit_tests validate_)
add_test(NAME exec COMMAND wasmvm_unit_tests exec_)
add_test(NAME link COMMAND wasmvm_unit_tests link_)
add_test(NAME simd COMMAND wasmvm_unit_tests simd_)
add_test(NAME snx COMMAND wasmvm_unit_tests snx_)
# The --results mode the CI test report reads: one "PASS name" line per test.
add_test(NAME unit_results COMMAND wasmvm_unit_tests --results leb_)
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

# Spec test suite runner (src/tools/wasmvm_wast.c): not part of the library.
add_executable(wasmvm_wast tools/wasmvm_wast.c tools/wasmvm_json.c)
target_link_libraries(wasmvm_wast PRIVATE wasmvm)
target_compile_options(wasmvm_wast PRIVATE ${WASMVM_WARNINGS})

# The official spec test suite (submodule external/testsuite), converted by
# the wast2json tool of wabt (a build-machine tool, not part of this
# repository) and run by wasmvm_wast. Without wast2json the test reports
# NOT RUN and fails.
find_program(WASMVM_WAST2JSON wast2json)
add_test(NAME spec
         COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools/run-spec.sh
                 ${WASMVM_WAST2JSON}
                 ${CMAKE_CURRENT_SOURCE_DIR}/external/testsuite
                 $<TARGET_FILE:wasmvm_wast>
                 ${CMAKE_CURRENT_BINARY_DIR}/spec)
endif()
