cmake_minimum_required(VERSION 3.20)
project(arm_recomp_core LANGUAGES CXX)

include("${CMAKE_CURRENT_LIST_DIR}/cmake/ArmRecompCore.cmake")

# Consumers own their runtime ABI and platform integration, so this repository
# is primarily a source package. The interface target exposes common headers for
# small tools/tests that only need the architectural types.
add_library(arm_recomp_core_headers INTERFACE)
target_include_directories(arm_recomp_core_headers INTERFACE
    "${CMAKE_CURRENT_LIST_DIR}/common" "${CMAKE_CURRENT_LIST_DIR}/include")

option(ARM_RECOMP_CORE_BUILD_TESTS "Build common-core storage contract tests" OFF)
if(ARM_RECOMP_CORE_BUILD_TESTS)
    enable_testing()
    add_executable(alu_contract_test tests/alu_contract_test.cpp)
    target_link_libraries(alu_contract_test PRIVATE arm_recomp_core_headers)
    set_target_properties(alu_contract_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_test(NAME alu_contract_test COMMAND alu_contract_test)
    arm_recomp_core_sources(common_test_sources armv4t)
    add_executable(packed_state_test tests/packed_state_test.cpp ${common_test_sources})
    target_link_libraries(packed_state_test PRIVATE arm_recomp_core_headers)
    target_compile_features(packed_state_test PRIVATE cxx_std_20)
    add_test(NAME packed_state_test COMMAND packed_state_test)
    add_test(NAME exception_return_structured_test COMMAND packed_state_test --exception-return-structured)
    add_test(NAME exception_return_packed_test COMMAND packed_state_test --exception-return-packed)
    arm_recomp_core_function_sources(function_test_sources)
    add_executable(function_discovery_test tests/function_discovery_test.cpp
        ${function_test_sources} ${common_test_sources})
    target_link_libraries(function_discovery_test PRIVATE arm_recomp_core_headers)
    target_include_directories(function_discovery_test PRIVATE function)
    target_compile_features(function_discovery_test PRIVATE cxx_std_20)
    add_test(NAME function_discovery_test COMMAND function_discovery_test)
endif()

# Emitted functions against the reference interpreter: random programs for each
# architecture, in the three shapes that a build can have, and with other costs.
if(ARM_RECOMP_CORE_BUILD_TESTS)
    enable_language(C)
    arm_recomp_core_function_emitter(emit_random_functions)
    foreach(arch armv4t armv5te)
        foreach(cost one two uneven)
            set(suffix -${cost})
            if(cost STREQUAL "one")
                set(suffix)
            endif()
            set(dir "${CMAKE_CURRENT_BINARY_DIR}/random-${arch}${suffix}")
            add_custom_command(OUTPUT "${dir}/fn_all.c" "${dir}/fn.programs"
                COMMAND emit_random_functions ${arch} 1 240 fn "${dir}" --cost ${cost}
                DEPENDS emit_random_functions VERBATIM)
            add_custom_target(random_functions_${arch}${suffix} DEPENDS "${dir}/fn_all.c")
        endforeach()
        foreach(shape logged plain portable two uneven)
            set(definitions)
            set(cost one)
            set(suffix)
            if(shape STREQUAL "plain")
                set(definitions FN_NO_STORE_LOG)
            elseif(shape STREQUAL "portable")
                set(definitions FN_PORTABLE_CALLS FN_PORTABLE_MEMORY)
            elseif(NOT shape STREQUAL "logged")
                set(cost ${shape})
                set(suffix -${shape})
            endif()
            set(dir "${CMAKE_CURRENT_BINARY_DIR}/random-${arch}${suffix}")
            set(test function_${arch}_${shape}_test)
            arm_recomp_core_function_harness(${test} BUNDLE fn_bundle DEFINITIONS ${definitions} SOURCES "${dir}/fn_all.c")
            add_dependencies(${test} random_functions_${arch}${suffix})
            add_test(NAME ${test} COMMAND ${test} "${dir}/fn.programs" --trials 40 --cost ${cost})
        endforeach()
    endforeach()

    arm_recomp_core_function_runner_sources(runner_test_sources)
    add_executable(function_runner_test tests/function_runner_test.cpp ${runner_test_sources} ${function_test_sources} ${common_test_sources})
    target_link_libraries(function_runner_test PRIVATE arm_recomp_core_headers)
    target_include_directories(function_runner_test PRIVATE function)
    target_compile_features(function_runner_test PRIVATE cxx_std_20)
    add_test(NAME function_runner_test COMMAND function_runner_test)

    add_executable(function_reference_test tests/function_reference_test.cpp ${common_test_sources})
    target_link_libraries(function_reference_test PRIVATE arm_recomp_core_headers)
    target_include_directories(function_reference_test PRIVATE function)
    target_compile_features(function_reference_test PRIVATE cxx_std_20)
    add_test(NAME function_reference_test COMMAND function_reference_test)

    add_executable(function_golden_test tests/function_golden_test.cpp ${function_test_sources} ${common_test_sources})
    target_link_libraries(function_golden_test PRIVATE arm_recomp_core_headers)
    target_include_directories(function_golden_test PRIVATE function)
    target_compile_features(function_golden_test PRIVATE cxx_std_20)
    add_test(NAME function_golden_test COMMAND function_golden_test "${CMAKE_CURRENT_LIST_DIR}/tests/golden")
endif()

# Compile the native generation profiles independently of a console runtime.
foreach(profile armv4t_gba armv5te_nds)
    arm_recomp_core_sources(profile_sources ${profile})
    list(FILTER profile_sources EXCLUDE REGEX "interpreter[.]cpp$")
    arm_recomp_core_include_dirs(profile_includes ${profile})
    add_library(arm_recomp_${profile} STATIC ${profile_sources})
    target_include_directories(arm_recomp_${profile} PUBLIC ${profile_includes})
    target_compile_features(arm_recomp_${profile} PUBLIC cxx_std_20)
endforeach()

if(ARM_RECOMP_CORE_BUILD_TESTS)
    add_executable(cost_policy_test tests/cost_policy_test.cpp)
    target_link_libraries(cost_policy_test PRIVATE arm_recomp_armv5te_nds)
    add_test(NAME cost_policy_test COMMAND cost_policy_test)

    # mul_wait_cycles has a definition in common and one in armv4t_gba.
    foreach(definition common profiles/armv4t_gba)
        string(REGEX REPLACE ".*/" "" suffix ${definition})
        add_executable(mul_wait_${suffix}_test tests/mul_wait_test.cpp
            ${definition}/arm_ir.cpp)
        target_include_directories(mul_wait_${suffix}_test PRIVATE ${definition})
        target_compile_features(mul_wait_${suffix}_test PRIVATE cxx_std_20)
        add_test(NAME mul_wait_${suffix}_test COMMAND mul_wait_${suffix}_test)
    endforeach()
endif()

if(ARM_RECOMP_CORE_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME score_function_map_test COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_LIST_DIR}/tests/score_function_map_test.py"
            --work "${CMAKE_CURRENT_BINARY_DIR}/score-work")
        add_test(NAME lint_function_c_test COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_LIST_DIR}/tests/lint_function_c_test.py"
            --work "${CMAKE_CURRENT_BINARY_DIR}/lint-work")
        add_test(NAME function_lint_test COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_LIST_DIR}/tools/lint_function_c.py" --sources "${CMAKE_CURRENT_LIST_DIR}/function"
            "${CMAKE_CURRENT_LIST_DIR}/tests/golden"
            "${CMAKE_CURRENT_BINARY_DIR}/random-armv4t" "${CMAKE_CURRENT_BINARY_DIR}/random-armv5te"
            "${CMAKE_CURRENT_BINARY_DIR}/random-armv5te-uneven")
        # The whole path of a consumer: emit, lint, build, compare, report.
        add_test(NAME emit_few_functions COMMAND emit_random_functions armv5te 7 20 few "${CMAKE_CURRENT_BINARY_DIR}/few")
        set_tests_properties(emit_few_functions PROPERTIES FIXTURES_SETUP few_functions)
        add_test(NAME check_functions_test COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_LIST_DIR}/tools/check_functions.py" "${CMAKE_CURRENT_BINARY_DIR}/few" --prefix few
            --build "${CMAKE_CURRENT_BINARY_DIR}/few-build" --report "${CMAKE_CURRENT_BINARY_DIR}/few.json"
            --cmake "${CMAKE_COMMAND}" "--configure=-G${CMAKE_GENERATOR}" --jobs 2
            "--configure=-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "--configure=-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "--configure=-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}")
        add_test(NAME function_repeat_test COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_LIST_DIR}/tests/function_repeat_test.py" "$<TARGET_FILE:function_armv4t_logged_test>"
            "${CMAKE_CURRENT_BINARY_DIR}/random-armv4t/fn.programs" "${CMAKE_CURRENT_BINARY_DIR}/repeat.json")
        # The same path with another cost, for which the functions are emitted again.
        add_test(NAME check_functions_cost_test COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_LIST_DIR}/tools/check_functions.py" "${CMAKE_CURRENT_BINARY_DIR}/few" --prefix few --cost uneven
            --build "${CMAKE_CURRENT_BINARY_DIR}/few-uneven-build" --report "${CMAKE_CURRENT_BINARY_DIR}/few-uneven.json"
            --cmake "${CMAKE_COMMAND}" "--configure=-G${CMAKE_GENERATOR}" --jobs 2
            "--configure=-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "--configure=-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "--configure=-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}")
        add_test(NAME function_again_test COMMAND "${CMAKE_COMMAND}" "-DEMITTER=$<TARGET_FILE:emit_random_functions>"
            "-DFROM=${CMAKE_CURRENT_BINARY_DIR}/few" -DPREFIX=few "-DTO=${CMAKE_CURRENT_BINARY_DIR}/few-again"
            -P "${CMAKE_CURRENT_LIST_DIR}/tests/function_again_test.cmake")
        foreach(arch armv4t armv5te)
            add_test(NAME function_${arch}_dispatch_test COMMAND "${Python3_EXECUTABLE}" -I
                "${CMAKE_CURRENT_LIST_DIR}/tests/function_dispatch_test.py" ${arch} "$<TARGET_FILE:function_${arch}_logged_test>"
                "${CMAKE_CURRENT_BINARY_DIR}/random-${arch}/fn.programs" "${CMAKE_CURRENT_BINARY_DIR}/dispatch-${arch}.json")
        endforeach()
        add_test(NAME function_mutation_test COMMAND "${Python3_EXECUTABLE}" -I
            "${CMAKE_CURRENT_LIST_DIR}/tests/function_mutation_test.py" "${CMAKE_CURRENT_BINARY_DIR}/few" --prefix few
            --work "${CMAKE_CURRENT_BINARY_DIR}/mutation-work"
            --cmake "${CMAKE_COMMAND}" "--configure=-G${CMAKE_GENERATOR}" --jobs 2
            "--configure=-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "--configure=-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "--configure=-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}")
        set_tests_properties(check_functions_test check_functions_cost_test function_again_test function_mutation_test PROPERTIES FIXTURES_REQUIRED few_functions)
    endif()
endif()
