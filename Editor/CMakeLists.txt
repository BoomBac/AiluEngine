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
# 自定义递归函数
function(add_source_files_recursive dir)
    file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS RELATIVE ${dir} ${dir}/*.cpp ${dir}/*.h)
    foreach(source ${SOURCES})
        if(IS_DIRECTORY ${dir}/${source})
            add_source_files_recursive(${dir}/${source})
        else()
            list(APPEND PROJECT_SOURCES ${dir}/${source})
        endif()
    endforeach()
    set(PROJECT_SOURCES ${PROJECT_SOURCES} PARENT_SCOPE)
endfunction()

add_source_files_recursive(${EDITOR_ROOT_PATH}/Src)
add_source_files_recursive(${EDITOR_ROOT_PATH}/Inc)
list(APPEND PROJECT_SOURCES ${AILU_EDITOR_GENERATED_SOURCES})
set_source_files_properties(${AILU_EDITOR_GENERATED_SOURCES}
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

set(EDITOR_RESOURCE ${EDITOR_ROOT_PATH}/Res/Editor.rc)

add_executable(Editor WIN32 ${PROJECT_SOURCES} ${EDITOR_RESOURCE})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${PROJECT_SOURCES})
set_target_properties(Editor PROPERTIES
    UNITY_BUILD ${AILU_ENABLE_UNITY_BUILD}
    UNITY_BUILD_MODE BATCH
    UNITY_BUILD_BATCH_SIZE ${AILU_UNITY_BUILD_BATCH_SIZE})

# 包含路径
target_include_directories(Editor PUBLIC ${EDITOR_ROOT_PATH}/)
target_include_directories(Editor PUBLIC ${EDITOR_ROOT_PATH}/Inc)
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Ext)
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH})
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Inc)
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Ext/tracy/public)
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Ext/imgui)
target_include_directories(Editor PUBLIC ${ENGINE_ROOT_PATH}/Ext/ImGuizmo)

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
