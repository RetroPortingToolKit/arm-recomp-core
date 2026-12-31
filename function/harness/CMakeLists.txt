# SPDX-License-Identifier: MIT
# The harness for the functions of one directory, as write_emission left it:
#   cmake -S function/harness -B build -DFN_DIRECTORY=dir [-DFN_PREFIX=fn]
# It has two programs. `harness` compares, with a log of all stores. `harness_plain`
# holds the same functions as a consumer would build them.
# Without FN_DIRECTORY it has one program, emit_functions, which emits the functions
# of such a directory again with one of the costs in cost_policies.h.
cmake_minimum_required(VERSION 3.20)
project(arm_function_harness LANGUAGES C CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ArmRecompCore.cmake")

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(FN_DIRECTORY "" CACHE PATH "directory of emitted functions")
set(FN_PREFIX fn CACHE STRING "prefix of their files")
if(NOT FN_DIRECTORY)
    arm_recomp_core_function_emitter(emit_functions)
    return()
endif()
file(READ "${FN_DIRECTORY}/${FN_PREFIX}.json" about)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FN_DIRECTORY}/${FN_PREFIX}.json")
string(JSON bundle GET "${about}" bundle)
string(JSON count LENGTH "${about}" sources)
math(EXPR last "${count} - 1")
set(sources)
foreach(k RANGE ${last})
    string(JSON name GET "${about}" sources ${k})
    list(APPEND sources "${FN_DIRECTORY}/${name}")
endforeach()

# For tests/function_mutation_test.py: broken copies of some of the functions.
set(FN_SPOILED "" CACHE FILEPATH "a file with broken functions")
if(FN_SPOILED)
    arm_recomp_core_function_harness(harness_spoiled BUNDLE ${bundle} SOURCES ${sources} "${FN_SPOILED}"
        MAIN "${CMAKE_CURRENT_LIST_DIR}/../../tests/function_mutation_main.cpp")
    return()
endif()

# The interpreter side is the same in both.
arm_recomp_core_function_harness(harness BUNDLE ${bundle} SOURCES ${sources})
arm_recomp_core_function_harness(harness_plain BUNDLE ${bundle} DEFINITIONS FN_NO_STORE_LOG SOURCES ${sources})

# The host stack that each function takes, for tools/check_functions.py.
include(CheckCCompilerFlag)
check_c_compiler_flag(-fstack-usage FN_HAS_STACK_USAGE)
if(FN_HAS_STACK_USAGE)
    target_compile_options(harness_plain PRIVATE -fstack-usage)
endif()
