# https://blog.csdn.net/weixin_43717839/article/details/128032486
cmake_minimum_required(VERSION 4.1)

project (AiluEditor)
set(EDITOR_ROOT_PATH ${CMAKE_SOURCE_DIR}/Editor)
set(ENGINE_ROOT_PATH ${CMAKE_SOURCE_DIR}/Engine)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${AiluBuildPath}/out/editor/bin/x64)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG ${AiluBuildPath}/out/editor/bin/x64/debug)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${AiluBuildPath}/out/editor/bin/x64/release)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${AiluBuildPath}/out/editor/bin/x64/relwithdebinfo)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${AiluBuildPath}/out/editor/bin/x64/minsizerel)
# 设置 C++ 标准
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
file(GLOB_RECURSE PROJECT_SOURCES CONFIGURE_DEPENDS
    "${EDITOR_ROOT_PATH}/Src/*.cpp" "${EDITOR_ROOT_PATH}/Src/*.h"
    "${EDITOR_ROOT_PATH}/Inc/*.cpp" "${EDITOR_ROOT_PATH}/Inc/*.h")
option(AILU_ENABLE_EDITOR_TEST_HARNESSES "Compile Editor acceptance harnesses in Debug only" ON)
set(EDITOR_TEST_HARNESSES
    "${EDITOR_ROOT_PATH}/Src/Automation/AutomationBatchRunner.cpp"
    "${EDITOR_ROOT_PATH}/Src/Automation/E2EGameAcceptance.cpp"
    "${CMAKE_SOURCE_DIR}/Test/VfxPreviewLifecycleSmoke.cpp"
    "${CMAKE_SOURCE_DIR}/Test/VfxEditorLifecycleSmoke.cpp"
    "${CMAKE_SOURCE_DIR}/Test/AnimationEditorLifecycleSmoke.cpp"
    "${CMAKE_SOURCE_DIR}/Test/WidgetEditorLifecycleSmoke.cpp")
list(REMOVE_ITEM PROJECT_SOURCES ${EDITOR_TEST_HARNESSES})
list(APPEND PROJECT_SOURCES ${AILU_EDITOR_GENERATED_SOURCES})
list(REMOVE_DUPLICATES PROJECT_SOURCES)
set_source_files_properties(${AILU_EDITOR_GENERATED_SOURCES}
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

set(EDITOR_RESOURCE ${EDITOR_ROOT_PATH}/Res/Editor.rc)

add_executable(Editor WIN32 ${PROJECT_SOURCES} ${EDITOR_RESOURCE})
set(EDITOR_TEST_CONFIG "$<AND:$<BOOL:${AILU_ENABLE_EDITOR_TEST_HARNESSES}>,$<CONFIG:Debug>>")
foreach(harness IN LISTS EDITOR_TEST_HARNESSES)
    target_sources(Editor PRIVATE "$<${EDITOR_TEST_CONFIG}:${harness}>")
endforeach()
target_sources(Editor PRIVATE "$<${EDITOR_TEST_CONFIG}:${CMAKE_SOURCE_DIR}/Test/EditorTestHarness.cpp>")
target_compile_definitions(Editor PRIVATE AILU_ENABLE_EDITOR_TEST_HARNESSES=$<BOOL:${EDITOR_TEST_CONFIG}>)
set(EDITOR_TREE_SOURCES)
set(EDITOR_EXTERNAL_SOURCES)
foreach(editor_source IN LISTS PROJECT_SOURCES)
    cmake_path(IS_PREFIX EDITOR_ROOT_PATH "${editor_source}" NORMALIZE in_editor_tree)
    if(in_editor_tree)
        list(APPEND EDITOR_TREE_SOURCES "${editor_source}")
    else()
        list(APPEND EDITOR_EXTERNAL_SOURCES "${editor_source}")
    endif()
endforeach()
source_group(TREE "${EDITOR_ROOT_PATH}" FILES ${EDITOR_TREE_SOURCES})
if(EDITOR_EXTERNAL_SOURCES)
    source_group("Generated" FILES ${EDITOR_EXTERNAL_SOURCES})
endif()
set_target_properties(Editor PROPERTIES
    CXX_SCAN_FOR_MODULES OFF
    UNITY_BUILD ${AILU_ENABLE_UNITY_BUILD}
    UNITY_BUILD_MODE BATCH
    UNITY_BUILD_BATCH_SIZE ${AILU_UNITY_BUILD_BATCH_SIZE})
target_precompile_headers(Editor PRIVATE Inc/EditorPch.h)

# 包含路径
target_include_directories(Editor PUBLIC ${EDITOR_ROOT_PATH}/)
target_include_directories(Editor PUBLIC ${EDITOR_ROOT_PATH}/Inc)
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Ext)
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH})
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Inc)
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Ext/tracy/public)
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Ext/imgui)

target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Ext/fbxsdk)
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Ext/fbxsdk/include)
# 宏定义
target_compile_definitions(Editor PUBLIC
    Editor_EXPORTS
    _WINDOWS
    UNICODE
    _UNICODE
    AILU_PROJECT_SOURCE_ROOT="${CMAKE_SOURCE_DIR}"
    AILU_BUILD_ARTIFACT_ROOT="${AiluBuildPath}"
    _REVERSED_Z
    $<$<CONFIG:Debug>:_DEBUG>)

if (AILU_ENABLE_TRACY)
    target_compile_definitions(Editor PUBLIC TRACY_ENABLE TRACY_IMPORTS)
    if (AILU_TRACY_ON_DEMAND)
        target_compile_definitions(Editor PUBLIC TRACY_ON_DEMAND)
    endif()
endif()
set_target_properties (Editor PROPERTIES OUTPUT_NAME "Editor")
# 编译器参数

if(MSVC)
    target_compile_options(Editor PRIVATE
        /MP
        /wd4819
        /utf-8
        $<$<CONFIG:RelWithDebInfo>:/O1>
        $<$<CONFIG:RelWithDebInfo>:/Ob1>
        $<$<CONFIG:RelWithDebInfo>:/Zi>
        $<$<CONFIG:RelWithDebInfo>:/Zo>)

    target_link_options(Editor PRIVATE
        $<$<CONFIG:RelWithDebInfo>:/DEBUG:FULL>)
    if(AILU_ENABLE_PROFILING_SYMBOLS)
        target_compile_options(Editor PRIVATE $<$<CONFIG:Release>:/Zi>)
        target_link_options(Editor PRIVATE $<$<CONFIG:Release>:/DEBUG:FULL> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
    endif()
endif()

# 链接库
# 设置不同配置的库路径
#target_link_directories(Editor PRIVATE
#        $<$<CONFIG:Debug>:${ENGINE_LIB_ROOT}/Debug>
#        $<$<CONFIG:Release>:${ENGINE_LIB_ROOT}/Release>
#        )
add_dependencies(Editor Engine)
add_dependencies(Editor ailu_reflection_codegen)
target_link_libraries(Editor PRIVATE
    Engine
    dxgi psapi shell32 ole32
    ${AILU_FBXSDK_LINK_LIB}) # msvcrtd.lib

add_custom_command(TARGET Editor POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:Editor>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    COMMENT "Copying missing Editor runtime dependencies"
    VERBATIM)

# Explicit test executable preserves optimized acceptance/benchmarking without linking harnesses into production Editor configurations.
add_executable(EditorTestHarness WIN32 EXCLUDE_FROM_ALL ${PROJECT_SOURCES} ${EDITOR_RESOURCE} ${EDITOR_TEST_HARNESSES}
    "${CMAKE_SOURCE_DIR}/Test/EditorTestHarness.cpp" "${CMAKE_SOURCE_DIR}/Test/EditorHarnessIdentity.cpp")
foreach(property IN ITEMS INCLUDE_DIRECTORIES COMPILE_OPTIONS LINK_OPTIONS LINK_LIBRARIES UNITY_BUILD UNITY_BUILD_MODE UNITY_BUILD_BATCH_SIZE)
    get_target_property(property_value Editor ${property})
    if(property_value)
        set_property(TARGET EditorTestHarness PROPERTY ${property} "${property_value}")
    endif()
endforeach()
get_target_property(harness_definitions Editor COMPILE_DEFINITIONS)
list(FILTER harness_definitions EXCLUDE REGEX "^AILU_ENABLE_EDITOR_TEST_HARNESSES=")
target_compile_definitions(EditorTestHarness PRIVATE ${harness_definitions} AILU_ENABLE_EDITOR_TEST_HARNESSES=1)
set_target_properties(EditorTestHarness PROPERTIES FOLDER "Tests" OUTPUT_NAME "EditorTestHarness" CXX_SCAN_FOR_MODULES OFF)
# Harness definitions differ from Editor; compile its own PCH from the same stable header.
target_precompile_headers(EditorTestHarness PRIVATE Inc/EditorPch.h)
add_dependencies(EditorTestHarness Engine ailu_reflection_codegen)
add_custom_command(TARGET EditorTestHarness POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:EditorTestHarness>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    COMMENT "Copying missing test harness runtime dependencies"
    VERBATIM)
