set(ARM_RECOMP_CORE_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

function(arm_recomp_core_sources out_var profile)
    set(common_sources
        "${ARM_RECOMP_CORE_ROOT}/common/arm_decode.cpp"
        "${ARM_RECOMP_CORE_ROOT}/common/thumb_decode.cpp"
        "${ARM_RECOMP_CORE_ROOT}/common/arm_ir.cpp"
        "${ARM_RECOMP_CORE_ROOT}/common/interpreter.cpp")

    if(profile STREQUAL "armv4t")
        set(sources ${common_sources})
    elseif(profile STREQUAL "armv4t_gba")
        set(sources
            "${ARM_RECOMP_CORE_ROOT}/profiles/armv4t_gba/arm_decode.cpp"
            "${ARM_RECOMP_CORE_ROOT}/profiles/armv4t_gba/thumb_decode.cpp"
            "${ARM_RECOMP_CORE_ROOT}/profiles/armv4t_gba/arm_ir.cpp"
            "${ARM_RECOMP_CORE_ROOT}/profiles/armv4t_gba/interpreter.cpp"
            "${ARM_RECOMP_CORE_ROOT}/profiles/armv4t_gba/arm_codegen.cpp")
    elseif(profile STREQUAL "armv5te_nds")
        set(sources
            ${common_sources}
            "${ARM_RECOMP_CORE_ROOT}/profiles/armv5te_nds/arm_codegen.cpp")
    elseif(profile STREQUAL "armv8a_aarch64")
        set(sources)
    else()
        message(FATAL_ERROR
            "Unknown arm-recomp-core profile '${profile}'; expected armv4t, armv4t_gba, armv5te_nds, or armv8a_aarch64")
    endif()

    set(${out_var} "${sources}" PARENT_SCOPE)
endfunction()

# Function discovery for whole programs, and the emitter for the functions that
# it finds. Uses the common decoders and IR, which the consumer's profile already
# compiles; no console, cost or runtime code.
function(arm_recomp_core_function_sources out_var)
    set(${out_var}
        "${ARM_RECOMP_CORE_ROOT}/function/body.cpp"
        "${ARM_RECOMP_CORE_ROOT}/function/discovery.cpp"
        "${ARM_RECOMP_CORE_ROOT}/function/emitter.cpp"
        "${ARM_RECOMP_CORE_ROOT}/function/flow.cpp"
        "${ARM_RECOMP_CORE_ROOT}/function/function_map.cpp"
        "${ARM_RECOMP_CORE_ROOT}/function/programs.cpp"
        PARENT_SCOPE)
endfunction()

# What runs emitted functions. Needs the common decoders and interpreter.
function(arm_recomp_core_function_runner_sources out_var)
    set(${out_var} "${ARM_RECOMP_CORE_ROOT}/function/runner.cpp" PARENT_SCOPE)
endfunction()

# add_executable for a program that emits functions again from an emission, with
# another cost, or emits random ones: function/harness/emit_main.cpp.
function(arm_recomp_core_function_emitter target)
    arm_recomp_core_sources(common armv4t)
    arm_recomp_core_function_sources(emitter)
    add_executable(${target} "${ARM_RECOMP_CORE_ROOT}/function/harness/emit_main.cpp"
        "${ARM_RECOMP_CORE_ROOT}/function/harness/random_program.cpp" ${common} ${emitter})
    target_include_directories(${target} PRIVATE "${ARM_RECOMP_CORE_ROOT}/common" "${ARM_RECOMP_CORE_ROOT}/include"
        "${ARM_RECOMP_CORE_ROOT}/function" "${ARM_RECOMP_CORE_ROOT}/function/harness")
    target_compile_features(${target} PRIVATE cxx_std_20)
endfunction()

# What a compiler needs to know about generated files. The bodies are one long
# text of loads, stores and branches; grouping scalars into vectors makes them
# slower and larger.
function(arm_recomp_core_function_options out_var)
    set(options)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        set(options -fno-tree-vectorize -fno-tree-slp-vectorize)
    endif()
    set(${out_var} ${options} PARENT_SCOPE)
endfunction()

# add_executable for the differential harness over one emitted bundle:
#   arm_recomp_core_function_harness(target BUNDLE symbol [MAIN main.cpp] [DEFINITIONS ...] SOURCES generated.c ...)
# The bodies are built with store_log.h unless DEFINITIONS holds FN_NO_STORE_LOG.
function(arm_recomp_core_function_harness target)
    cmake_parse_arguments(arg "" "BUNDLE;MAIN" "DEFINITIONS;SOURCES" ${ARGN})
    if(NOT arg_MAIN)
        set(arg_MAIN "${ARM_RECOMP_CORE_ROOT}/function/harness/harness_main.cpp")
    endif()
    arm_recomp_core_sources(common armv4t)
    arm_recomp_core_function_runner_sources(runner)
    arm_recomp_core_function_options(options)
    set_source_files_properties(${arg_SOURCES} PROPERTIES COMPILE_OPTIONS "${options}")
    add_executable(${target} ${arg_SOURCES} ${common} ${runner}
        "${ARM_RECOMP_CORE_ROOT}/function/harness/harness.cpp"
        "${arg_MAIN}"
        "${ARM_RECOMP_CORE_ROOT}/function/programs.cpp")
    target_include_directories(${target} PRIVATE "${ARM_RECOMP_CORE_ROOT}/common" "${ARM_RECOMP_CORE_ROOT}/include"
        "${ARM_RECOMP_CORE_ROOT}/function" "${ARM_RECOMP_CORE_ROOT}/function/harness")
    target_compile_features(${target} PRIVATE cxx_std_20 c_std_11)
    target_compile_definitions(${target} PRIVATE FN_BUNDLE=${arg_BUNDLE} ${arg_DEFINITIONS})
    if(NOT "FN_NO_STORE_LOG" IN_LIST arg_DEFINITIONS)
        target_compile_definitions(${target} PRIVATE "FN_CONSUMER_HEADER=\"store_log.h\"")
    endif()
    find_package(Threads REQUIRED)
    target_link_libraries(${target} PRIVATE Threads::Threads)
endfunction()

function(arm_recomp_core_include_dirs out_var profile)
    if(profile STREQUAL "armv4t")
        set(include_dirs "${ARM_RECOMP_CORE_ROOT}/common")
    elseif(profile STREQUAL "armv4t_gba")
        set(include_dirs "${ARM_RECOMP_CORE_ROOT}/profiles/armv4t_gba")
    elseif(profile STREQUAL "armv5te_nds")
        set(include_dirs
            "${ARM_RECOMP_CORE_ROOT}/common"
            "${ARM_RECOMP_CORE_ROOT}/profiles/armv5te_nds")
    elseif(profile STREQUAL "armv8a_aarch64")
        set(include_dirs "${ARM_RECOMP_CORE_ROOT}/profiles/armv8a_aarch64")
    else()
        message(FATAL_ERROR
            "Unknown arm-recomp-core profile '${profile}'; expected armv4t, armv4t_gba, armv5te_nds, or armv8a_aarch64")
    endif()

    list(APPEND include_dirs "${ARM_RECOMP_CORE_ROOT}/include")
    set(${out_var} "${include_dirs}" PARENT_SCOPE)
endfunction()
