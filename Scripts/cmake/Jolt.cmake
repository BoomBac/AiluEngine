# Offline, revision-locked SDK. See the M0 validation report for the acquisition command.
include_guard(GLOBAL)
set(AILU_JOLT_SOURCE_DIR "${AILU_EXT_PACKAGES_DIR}/JoltPhysics-5.6.0" CACHE PATH "Jolt v5.6.0 git checkout (e77f175595e64cb44218cc9d9d56fc365ad0e36a)")

function(ailu_add_jolt)
    set(jolt_revision "e77f175595e64cb44218cc9d9d56fc365ad0e36a")
    # Task-private, explicitly authorized stair-classification experiment. Original SDK remains a valid readonly provider.
    set(jolt_stair_revision "dfcf8237225cd337d3a685dca20da1ec8c93ca27")
    set(jolt_allowed_revisions "${jolt_revision}" "${jolt_stair_revision}")
    if(NOT EXISTS "${AILU_JOLT_SOURCE_DIR}/Build/CMakeLists.txt" OR NOT EXISTS "${AILU_JOLT_SOURCE_DIR}/LICENSE")
        message(FATAL_ERROR "Jolt SDK missing at '${AILU_JOLT_SOURCE_DIR}'. Clone https://github.com/jrouwe/JoltPhysics.git at v5.6.0 (${jolt_revision}) there, or set AILU_JOLT_SOURCE_DIR. No automatic download or legacy fallback is performed.")
    endif()
    find_package(Git REQUIRED QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${AILU_JOLT_SOURCE_DIR}" rev-parse HEAD
        RESULT_VARIABLE revision_result OUTPUT_VARIABLE actual_revision OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${AILU_JOLT_SOURCE_DIR}" diff --quiet HEAD --
        RESULT_VARIABLE dirty_result ERROR_QUIET)
    if(NOT revision_result EQUAL 0 OR NOT actual_revision IN_LIST jolt_allowed_revisions OR NOT dirty_result EQUAL 0)
        message(FATAL_ERROR "Jolt SDK at '${AILU_JOLT_SOURCE_DIR}' must be a clean approved revision (${jolt_allowed_revisions}); found '${actual_revision}'. Restore the pinned SDK or set AILU_JOLT_SOURCE_DIR to a verified checkout.")
    endif()
    set(jolt_revision "${actual_revision}")
    if(TARGET Jolt)
        get_target_property(existing_revision Jolt AILU_JOLT_REVISION)
        if(NOT existing_revision STREQUAL jolt_revision)
            message(FATAL_ERROR "An unverified Jolt target already exists; expected ${jolt_revision} from '${AILU_JOLT_SOURCE_DIR}'.")
        endif()
        return()
    endif()
    if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT CMAKE_VS_PLATFORM_NAME STREQUAL "x64")
        message(FATAL_ERROR "The current Ailu Jolt integration is validated for Windows MSVC x64 only.")
    endif()

    # Normal variables stay inside this function and the SDK directory; no global flag/cache overrides.
    set(JPH_BUILD_SHARED_LIBS OFF)
    # SDK cmake_dependent_option writes this cache entry even when a normal variable shadows it.
    get_property(previous_runtime_type CACHE USE_STATIC_MSVC_RUNTIME_LIBRARY PROPERTY TYPE)
    get_property(previous_runtime_help CACHE USE_STATIC_MSVC_RUNTIME_LIBRARY PROPERTY HELPSTRING)
    get_property(previous_runtime_value CACHE USE_STATIC_MSVC_RUNTIME_LIBRARY PROPERTY VALUE)
    set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    set(CPP_EXCEPTIONS_ENABLED ON)
    set(CPP_RTTI_ENABLED ON)
    set(USE_ASSERTS ON)
    set(OBJECT_LAYER_BITS 16)
    set(GENERATE_DEBUG_SYMBOLS ON)
    foreach(option_name IN ITEMS
        DOUBLE_PRECISION OVERRIDE_CXX_FLAGS INTERPROCEDURAL_OPTIMIZATION FLOATING_POINT_EXCEPTIONS_ENABLED CROSS_PLATFORM_DETERMINISTIC
        CROSS_COMPILE_ARM USE_SSE4_1 USE_SSE4_2 USE_AVX USE_AVX2 USE_AVX512 USE_LZCNT USE_TZCNT USE_F16C USE_FMADD USE_WASM_SIMD JPH_USE_WASM64
        ENABLE_ALL_WARNINGS TRACK_BROADPHASE_STATS TRACK_NARROWPHASE_STATS JPH_TRACK_SIMULATION_STATS
        DEBUG_RENDERER_IN_DEBUG_AND_RELEASE DEBUG_RENDERER_IN_DISTRIBUTION PROFILER_IN_DEBUG_AND_RELEASE PROFILER_IN_DISTRIBUTION
        JPH_USE_EXTERNAL_PROFILE DISABLE_CUSTOM_ALLOCATOR USE_STD_VECTOR ENABLE_OBJECT_STREAM ENABLE_INSTALL
        JPH_USE_DX12 JPH_USE_VK JPH_USE_MTL JPH_USE_CPU_COMPUTE)
        set(${option_name} OFF)
    endforeach()
    set(jolt_binary_dir "${CMAKE_BINARY_DIR}/_deps/ailu_jolt-build")
    if(jolt_revision STREQUAL jolt_stair_revision)
        string(SUBSTRING "${jolt_revision}" 0 12 jolt_revision_prefix)
        set(jolt_binary_dir "${CMAKE_BINARY_DIR}/_deps/ailu_jolt-stair-${jolt_revision_prefix}-build")
    endif()
    add_subdirectory("${AILU_JOLT_SOURCE_DIR}/Build" "${jolt_binary_dir}" EXCLUDE_FROM_ALL)
    if(previous_runtime_type)
        set(USE_STATIC_MSVC_RUNTIME_LIBRARY "${previous_runtime_value}" CACHE "${previous_runtime_type}" "${previous_runtime_help}" FORCE)
    else()
        unset(USE_STATIC_MSVC_RUNTIME_LIBRARY CACHE)
    endif()
    set_target_properties(Jolt PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL" AILU_JOLT_REVISION "${jolt_revision}" FOLDER "Dependencies")
    message(STATUS "Ailu Jolt: ${actual_revision}, ${AILU_JOLT_SOURCE_DIR}, static /MD[d], C++20, single precision, SSE2")
endfunction()
ailu_add_jolt()
