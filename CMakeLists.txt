cmake_minimum_required(VERSION 4.1)
project(Ailu)
# Let IDEs and CMake Tools display targets in logical folders.
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
# 设置项目名称
message("AiluEngine generator is set to ${CMAKE_GENERATOR}")

# 设置编译器标准为C++20
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)

set(AiluBuildPath "${CMAKE_SOURCE_DIR}/.artifacts" CACHE PATH "Root path for built binaries and staged outputs")
file(TO_CMAKE_PATH "${AiluBuildPath}" AiluBuildPath)
set(AILU_PLAYER_ARTIFACT_ROOT "${AiluBuildPath}/player" CACHE PATH "Root path for standalone Player outputs")
file(TO_CMAKE_PATH "${AILU_PLAYER_ARTIFACT_ROOT}" AILU_PLAYER_ARTIFACT_ROOT)
message(STATUS "AiluBuildPath is set to ${AiluBuildPath}")
set(AILU_ENGINE_IMPORT_LIB
	$<$<CONFIG:Debug>:${AiluBuildPath}/out/engine/lib/x64/Debug/Engine_d.lib>
	$<$<CONFIG:Release>:${AiluBuildPath}/out/engine/lib/x64/Release/Engine.lib>
	$<$<CONFIG:RelWithDebInfo>:${AiluBuildPath}/out/engine/lib/x64/RelWithDebInfo/Engine.lib>
	$<$<CONFIG:MinSizeRel>:${AiluBuildPath}/out/engine/lib/x64/MinSizeRel/Engine.lib>)
set(AILU_EXT_PACKAGES_DIR "${CMAKE_SOURCE_DIR}/Engine/Ext/Packages" CACHE PATH "AiluEngine external package directory")
set(AILU_FBXSDK_LINK_LIB
	$<$<CONFIG:Debug>:${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/debug/libfbxsdk.lib>
	$<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>:${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/release/libfbxsdk.lib>)

option(AILU_ENABLE_TRACY "Enable Tracy profiler instrumentation" ON)
option(AILU_ENABLE_PROFILING_SYMBOLS "Generate matching Release Engine/Editor PDBs for native CPU profiling without changing optimization" OFF)
option(AILU_BUILD_PLAYER "Build the optional Player target" OFF)
option(AILU_BUILD_EDITOR "Build Editor and its plugins" ON)
option(AILU_WITH_IMGUI "Compile ImGui tooling into Engine" ON)
if(AILU_BUILD_EDITOR AND NOT AILU_WITH_IMGUI)
    message(FATAL_ERROR "Editor requires AILU_WITH_IMGUI=ON; disable AILU_BUILD_EDITOR for a runtime-only build")
endif()
option(AILU_WITH_OIDN_GPU "Enable optional OIDN 2.5.1 CUDA/DX12 dynamic runtime loading" OFF)
set(AILU_OIDN_RUNTIME_DIRECTORY
    "${AILU_EXT_PACKAGES_DIR}/oidn-2.5.1/package/oidn-2.5.1.x64.windows/bin"
    CACHE PATH "Absolute directory containing OIDN 2.5.1 CUDA runtime DLLs")
option(AILU_TRACY_ON_DEMAND "Tracy connects only when profiler is attached" ON)
option(AILU_TRACY_PROFILE_CALLSITE_SOURCE_LOCATION "Use call-site source locations for CPU profile blocks" OFF)
option(AILU_ENABLE_ASSERTS "Enable engine assertions" ON)
option(AILU_ENABLE_ENGINE_PROFILER "Enable built-in profiler" OFF)
option(AILU_ENABLE_D3D_DEBUG_LAYER "Enable D3D12 debug layer" OFF)
option(AILU_ENABLE_PIX_MARKERS "Enable PIX event markers" OFF)
option(AILU_ENABLE_UNITY_BUILD "Enable UnityBuild for Engine and Editor" OFF)
set(AILU_UNITY_BUILD_BATCH_SIZE 8 CACHE STRING "Maximum number of sources per UnityBuild batch")

set(AILU_AHT_CONFIG_FILE "${CMAKE_SOURCE_DIR}/AiluHeadTool/aht.ini")
set(AILU_ENGINE_GENERATED_SOURCES)
set(AILU_EDITOR_GENERATED_SOURCES)
set(AILU_REFLECTION_INPUT_HEADERS)
set(AILU_REFLECTION_OUTPUTS)
set(AILU_MISSING_REFLECTION_OUTPUTS)

if(WIN32)
    add_compile_definitions(
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
endif()

add_compile_definitions(AILU_TRACY_PROFILE_CALLSITE_SOURCE_LOCATION=$<BOOL:${AILU_TRACY_PROFILE_CALLSITE_SOURCE_LOCATION}>)
add_compile_definitions(AILU_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")

function(ailu_collect_reflection_outputs root_dir output_var)
	file(GLOB_RECURSE candidate_headers CONFIGURE_DEPENDS "${root_dir}/*.h" "${root_dir}/*.hpp")
	set(local_outputs)
	set(local_inputs)
	set(local_existing_outputs)
	set(local_missing_outputs)
	foreach(header_file IN LISTS candidate_headers)
		file(STRINGS "${header_file}" generated_include_lines
			REGEX "^[ \\t]*#include[ \\t]*\"generated/.+\\.gen\\.h\"")
		if(generated_include_lines)
			get_filename_component(header_dir "${header_file}" DIRECTORY)
			get_filename_component(header_name_we "${header_file}" NAME_WE)
			list(APPEND local_inputs "${header_file}")
			set(generated_header "${header_dir}/generated/${header_name_we}.gen.h")
			set(generated_source "${header_dir}/generated/${header_name_we}.gen.cpp")
			foreach(generated_file IN ITEMS "${generated_header}" "${generated_source}")
				if(EXISTS "${generated_file}")
					list(APPEND local_existing_outputs "${generated_file}")
				else()
					list(APPEND local_missing_outputs "${generated_file}")
				endif()
			endforeach()
			if(EXISTS "${generated_header}")
				list(APPEND local_outputs "${generated_header}")
			endif()
			if(EXISTS "${generated_source}")
				list(APPEND local_outputs "${generated_source}")
			else()
				# Bootstrap new reflected headers without source-tree stubs or GENERATED clean ownership.
				# Engine/Editor depend on codegen before compiling this build-tree forwarding source.
				file(RELATIVE_PATH header_relative "${CMAKE_SOURCE_DIR}" "${header_file}")
				set(bootstrap_source "${CMAKE_BINARY_DIR}/reflection-bootstrap/${header_relative}.cpp")
				file(GENERATE OUTPUT "${bootstrap_source}" CONTENT "#include \"${generated_source}\"\n")
				list(APPEND local_outputs "${bootstrap_source}")
			endif()
		endif()
	endforeach()
	set(${output_var} ${local_outputs} PARENT_SCOPE)
	set(AILU_REFLECTION_INPUT_HEADERS ${AILU_REFLECTION_INPUT_HEADERS} ${local_inputs} PARENT_SCOPE)
	set(AILU_REFLECTION_OUTPUTS ${AILU_REFLECTION_OUTPUTS} ${local_existing_outputs} PARENT_SCOPE)
	set(AILU_MISSING_REFLECTION_OUTPUTS ${AILU_MISSING_REFLECTION_OUTPUTS} ${local_missing_outputs} PARENT_SCOPE)
endfunction()

ailu_collect_reflection_outputs("${CMAKE_SOURCE_DIR}/Engine/Inc" AILU_ENGINE_GENERATED_SOURCES)
ailu_collect_reflection_outputs("${CMAKE_SOURCE_DIR}/Editor/Inc" AILU_EDITOR_GENERATED_SOURCES)
list(REMOVE_DUPLICATES AILU_REFLECTION_INPUT_HEADERS)
list(REMOVE_DUPLICATES AILU_REFLECTION_OUTPUTS)

add_subdirectory("AiluHeadTool")

# Remove stale Visual Studio clean manifests produced by the old OUTPUT rule.
# Only manifests that explicitly contain reflection files are affected.
if (CMAKE_GENERATOR MATCHES "Visual Studio")
	file(GLOB_RECURSE AILU_LEGACY_CLEAN_LOGS "${CMAKE_BINARY_DIR}/*Build.CppClean.log")
	foreach(clean_log IN LISTS AILU_LEGACY_CLEAN_LOGS)
		file(STRINGS "${clean_log}" reflection_clean_entries
			REGEX "generated[/\\\\].+\\.gen\\.(h|cpp)")
		if(reflection_clean_entries)
			file(REMOVE "${clean_log}")
		endif()
	endforeach()
endif()

set(AILU_REFLECTION_STAMP "${CMAKE_CURRENT_BINARY_DIR}/ailu_reflection_codegen.stamp")
set(AILU_AHT_GENERATION_ARGS)
if(AILU_MISSING_REFLECTION_OUTPUTS)
	# Missing outputs have no independent producer rule; rerun the normal stamp-owned generator.
	file(REMOVE "${AILU_REFLECTION_STAMP}")
	# Input hashes alone cannot repair a deleted output after its source was cached.
	list(APPEND AILU_AHT_GENERATION_ARGS -force)
endif()

# The generated files live in the source tree and are checked in.  Use a build
# tree stamp as the custom-command output so CMake clean never removes them.
add_custom_command(
	OUTPUT "${AILU_REFLECTION_STAMP}"
	COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:AiluHeadTool>/AHT"
	COMMAND ${CMAKE_COMMAND} -E copy_if_different "${AILU_AHT_CONFIG_FILE}" "$<TARGET_FILE_DIR:AiluHeadTool>/AHT/aht.ini"
	COMMAND ${CMAKE_COMMAND} -E touch "$<TARGET_FILE_DIR:AiluHeadTool>/AHT/cache.txt"
	COMMAND ${CMAKE_COMMAND} -E touch "$<TARGET_FILE_DIR:AiluHeadTool>/AHT/class_ns_map.txt"
	COMMAND $<TARGET_FILE:AiluHeadTool> ${AILU_AHT_GENERATION_ARGS}
	COMMAND ${CMAKE_COMMAND} -E touch "${AILU_REFLECTION_STAMP}"
	DEPENDS AiluHeadTool ${AILU_REFLECTION_INPUT_HEADERS} ${AILU_REFLECTION_OUTPUTS} "${AILU_AHT_CONFIG_FILE}"
	WORKING_DIRECTORY "$<TARGET_FILE_DIR:AiluHeadTool>"
	COMMENT "Generating reflection code with AiluHeadTool"
	VERBATIM)

add_custom_target(ailu_reflection_codegen DEPENDS "${AILU_REFLECTION_STAMP}")

# 直接运行已编译好的 AiluHeadTool.exe（不触发 AiluHeadTool 的编译）
set(AILU_AHT_EXE_DIR "${CMAKE_SOURCE_DIR}/AiluHeadTool/bin/x64" CACHE PATH "Directory containing pre-built AiluHeadTool.exe")
add_custom_target(ailu_reflection_run
	COMMAND ${CMAKE_COMMAND} -E make_directory "${AILU_AHT_EXE_DIR}/$<CONFIG>/AHT"
	COMMAND ${CMAKE_COMMAND} -E copy_if_different "${AILU_AHT_CONFIG_FILE}" "${AILU_AHT_EXE_DIR}/$<CONFIG>/AHT/aht.ini"
	COMMAND ${CMAKE_COMMAND} -E touch "${AILU_AHT_EXE_DIR}/$<CONFIG>/AHT/cache.txt"
	COMMAND ${CMAKE_COMMAND} -E touch "${AILU_AHT_EXE_DIR}/$<CONFIG>/AHT/class_ns_map.txt"
	COMMAND "${AILU_AHT_EXE_DIR}/$<CONFIG>/AiluHeadTool.exe"
	WORKING_DIRECTORY "${AILU_AHT_EXE_DIR}/$<CONFIG>"
	COMMENT "Running AiluHeadTool (pre-built) to generate reflection code"
	VERBATIM)

# 添加engine子目录
add_subdirectory(AiluMath)
add_subdirectory(Engine)
add_subdirectory(Tools)

# Editor plugins are discovered from <AiluRoot>/Plugins.
if(AILU_BUILD_EDITOR)
    add_subdirectory(Plugins/BlenderLiveLink)
    add_subdirectory(Plugins/AiluAgentPlugin)

    # Editor shares the ImGui-enabled Engine build.
    add_subdirectory(Editor)
endif()
if(AILU_BUILD_PLAYER)
	add_subdirectory(Player)
endif()
add_subdirectory(Test)

# Component metadata belongs to the target that is actually rebuilt, never a shared timestamp header.
include("${CMAKE_SOURCE_DIR}/Scripts/cmake/BuildIdentity.cmake")
foreach(component IN ITEMS Engine Editor EditorTestHarness Player AiluBuild)
    if(TARGET ${component})
        ailu_add_build_identity(${component})
    endif()
endforeach()
