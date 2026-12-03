include("${CMAKE_CURRENT_LIST_DIR}/ProductVersion.cmake")

function(ailu_add_build_identity target)
    set(identity_root "${CMAKE_CURRENT_BINARY_DIR}/identity/${target}/$<CONFIG>")
    get_target_property(runtime_library ${target} MSVC_RUNTIME_LIBRARY)
    if(NOT runtime_library)
        set(runtime_library "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    endif()
    # Freeze configure-time compiler/options, then sample source provenance immediately before compiling this target.
    set(build_options "")
    foreach(option IN ITEMS AILU_WITH_IMGUI AILU_ENABLE_LUA_SCRIPTING AILU_ENABLE_TRACY AILU_TRACY_ON_DEMAND AILU_ENABLE_ASSERTS
            AILU_ENABLE_EDITOR_TEST_HARNESSES AILU_ENABLE_ENGINE_PROFILER AILU_ENABLE_D3D_DEBUG_LAYER AILU_ENABLE_PIX_MARKERS AILU_WITH_STREAMLINE AILU_WITH_FSR AILU_WITH_OIDN_GPU)
        string(APPEND build_options "${option}=${${option}},")
    endforeach()
    set(identity_input "set(component [==[${target}]==])\nset(product_version [==[${AILU_PRODUCT_VERSION}]==])\n")
    string(APPEND identity_input "set(version_numbers ${AILU_VERSION_MAJOR},${AILU_VERSION_MINOR},${AILU_VERSION_PATCH},0)\n")
    string(APPEND identity_input "set(source_root [==[${CMAKE_SOURCE_DIR}]==])\nset(configuration [==[$<CONFIG>]==])\n")
    string(APPEND identity_input "set(architecture [==[${CMAKE_SYSTEM_PROCESSOR}/${CMAKE_VS_PLATFORM_NAME}/${CMAKE_SIZEOF_VOID_P}]==])\n")
    string(APPEND identity_input "set(compiler [==[${CMAKE_CXX_COMPILER_ID}/${CMAKE_CXX_COMPILER_VERSION}/${CMAKE_VS_PLATFORM_TOOLSET}]==])\n")
    string(APPEND identity_input "set(build_options [==[${build_options}CXX=${CMAKE_CXX_STANDARD},CRT=$<GENEX_EVAL:${runtime_library}>,"
        "flags=${CMAKE_CXX_FLAGS} $<$<CONFIG:Debug>:${CMAKE_CXX_FLAGS_DEBUG}>$<$<CONFIG:Release>:${CMAKE_CXX_FLAGS_RELEASE}>"
        "$<$<CONFIG:RelWithDebInfo>:${CMAKE_CXX_FLAGS_RELWITHDEBINFO}>$<$<CONFIG:MinSizeRel>:${CMAKE_CXX_FLAGS_MINSIZEREL}>]==])\n")
    if(target STREQUAL "Player")
        # Bind the Player that will be linked to the completed Engine bytes, not a neighbor selected during packaging.
        string(APPEND identity_input "set(required_engine_path [==[$<TARGET_FILE:Engine>]==])\n")
    endif()
    file(GENERATE OUTPUT "${identity_root}/input.cmake" CONTENT "${identity_input}")
    add_custom_target(${target}BuildIdentity
        COMMAND "${CMAKE_COMMAND}" "-Didentity_input=${identity_root}/input.cmake" "-Doutput_directory=${identity_root}"
            -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/GenerateBuildIdentity.cmake"
        BYPRODUCTS "${identity_root}/BuildIdentity.cpp" "${identity_root}/BuildIdentity.rc" "${identity_root}/identity.json"
        VERBATIM)
    set_target_properties(${target}BuildIdentity PROPERTIES FOLDER "Build identity")
    if(target STREQUAL "Player")
        add_dependencies(${target}BuildIdentity Engine)
    endif()
    add_dependencies(${target} ${target}BuildIdentity)
    target_sources(${target} PRIVATE "${identity_root}/BuildIdentity.cpp")
    set_source_files_properties("${identity_root}/BuildIdentity.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON SKIP_UNITY_BUILD_INCLUSION ON)
    if(WIN32)
        target_sources(${target} PRIVATE "${identity_root}/BuildIdentity.rc")
    endif()
endfunction()
