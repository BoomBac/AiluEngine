add_executable(AiluBuild AiluBuild.cpp)
target_link_libraries(AiluBuild PRIVATE Engine)
target_compile_definitions(AiluBuild PRIVATE
    UNICODE
    _UNICODE
    AILU_BUILD_ARTIFACT_ROOT="${AiluBuildPath}")
set_target_properties(AiluBuild PROPERTIES
    EXCLUDE_FROM_ALL TRUE
    FOLDER "Tools"
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${AiluBuildPath}/out/test/bin/x64/debug"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${AiluBuildPath}/out/test/bin/x64/release"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${AiluBuildPath}/out/test/bin/x64/relwithdebinfo"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${AiluBuildPath}/out/test/bin/x64/minsizerel")
if(MSVC)
    target_compile_options(AiluBuild PRIVATE /utf-8)
endif()

add_executable(AiluRuntimeSuite AiluRuntimeSuite.cpp)
target_link_libraries(AiluRuntimeSuite PRIVATE Engine)
target_compile_definitions(AiluRuntimeSuite PRIVATE UNICODE _UNICODE)
set_target_properties(AiluRuntimeSuite PROPERTIES EXCLUDE_FROM_ALL TRUE FOLDER "Tools"
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/tools/runtime-suite/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(AiluRuntimeSuite PRIVATE /utf-8)
endif()
set(runtime_suite_fbx_dll
    "$<$<CONFIG:Debug>:${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/debug/libfbxsdk.dll>"
    "$<$<NOT:$<CONFIG:Debug>>:${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/release/libfbxsdk.dll>")
list(JOIN runtime_suite_fbx_dll "" runtime_suite_fbx_dll)
add_custom_command(TARGET AiluRuntimeSuite POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AiluRuntimeSuite>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:AiluRuntimeSuite>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll" "$<TARGET_FILE_DIR:AiluRuntimeSuite>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/Engine/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:AiluRuntimeSuite>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${runtime_suite_fbx_dll}" "$<TARGET_FILE_DIR:AiluRuntimeSuite>"
    COMMENT "Preparing static runtime-suite tool dependencies"
    VERBATIM)
