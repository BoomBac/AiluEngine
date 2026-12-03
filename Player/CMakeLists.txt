project (AiluPlayer)
set(PLAYER_ROOT_PATH ${CMAKE_SOURCE_DIR}/Player)
set(ENGINE_ROOT_PATH ${CMAKE_SOURCE_DIR}/Engine)
set(PLAYER_RUNTIME_OUTPUT_DIR ${AILU_PLAYER_ARTIFACT_ROOT}/out/player/bin/x64)
set(PLAYER_PACKAGE_DIR "${AILU_PLAYER_ARTIFACT_ROOT}/out/player/package/x64/$<LOWER_CASE:$<CONFIG>>")
set(PLAYER_RUNTIME_CONFIG_FILE "${CMAKE_CURRENT_BINARY_DIR}/generated/player.runtime.$<LOWER_CASE:$<CONFIG>>.json")
set(PLAYER_RUNTIME_PROJECT_DATABASE_FILE "${CMAKE_CURRENT_BINARY_DIR}/generated/player.project.assetdb.$<LOWER_CASE:$<CONFIG>>.json")
set(PLAYER_RUNTIME_SCENE_FILE "${CMAKE_SOURCE_DIR}/Player/RuntimeFixtures/minimal_scene.almap")
set(PLAYER_DXC_DLL_DIR ${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64)
set(PLAYER_PIX_DLL ${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll)
set(PLAYER_FBX_DLL "$<$<CONFIG:Debug>:${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/debug/libfbxsdk.dll>$<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>:${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/release/libfbxsdk.dll>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PLAYER_RUNTIME_OUTPUT_DIR})

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG ${PLAYER_RUNTIME_OUTPUT_DIR}/debug)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${PLAYER_RUNTIME_OUTPUT_DIR}/release)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${PLAYER_RUNTIME_OUTPUT_DIR}/relwithdebinfo)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${PLAYER_RUNTIME_OUTPUT_DIR}/minsizerel)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)


file(GLOB_RECURSE SRC_SOURCES CONFIGURE_DEPENDS "${PLAYER_ROOT_PATH}/Src/*.cpp" "${PLAYER_ROOT_PATH}/Src/*.h")
list(APPEND PROJECT_SOURCES ${SRC_SOURCES})
file(GLOB_RECURSE INC_SOURCES CONFIGURE_DEPENDS "${PLAYER_ROOT_PATH}/Inc/*.cpp" "${PLAYER_ROOT_PATH}/Inc/*.h")
list(APPEND PROJECT_SOURCES ${INC_SOURCES})

add_executable(Player WIN32 ${PROJECT_SOURCES})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${PROJECT_SOURCES})
set_target_properties(Player PROPERTIES EXCLUDE_FROM_ALL TRUE FOLDER "Player")

target_include_directories(Player PUBLIC ${PLAYER_ROOT_PATH}/)
target_include_directories(Player PUBLIC ${PLAYER_ROOT_PATH}/Inc)
target_include_directories(Player PUBLIC ${ENGINE_ROOT_PATH}/Ext)
target_include_directories(Player PUBLIC ${ENGINE_ROOT_PATH}/Ext/rapidjson/inc)
target_include_directories(Player PUBLIC ${ENGINE_ROOT_PATH})
target_include_directories(Player PUBLIC ${ENGINE_ROOT_PATH}/Inc)
target_include_directories(Player PUBLIC ${ENGINE_ROOT_PATH}/Ext/tracy/public)

target_compile_definitions(Player PUBLIC
    _WINDOWS
    UNICODE
    _UNICODE
    $<$<CONFIG:Debug>:_DEBUG>)

if (AILU_ENABLE_TRACY)
    target_compile_definitions(Player PUBLIC TRACY_ENABLE TRACY_IMPORTS)
    if (AILU_TRACY_ON_DEMAND)
        target_compile_definitions(Player PUBLIC TRACY_ON_DEMAND)
    endif()
endif()

if (MSVC)
    target_compile_options(Player PUBLIC /MP /wd4819 /utf-8)
endif()

add_dependencies(Player Engine AiluRuntimeSuite)
target_link_libraries(Player PRIVATE Engine)

file(GENERATE
    OUTPUT "${PLAYER_RUNTIME_CONFIG_FILE}"
    CONTENT "{
    \"version\": 1,
    \"assetMode\": \"manifest_v1\",
    \"manifest\": \"Data/Manifest.json\",
    \"engineRoot\": \"Data/Engine\",
    \"projectRoot\": \"Data/Project\",
    \"startupScene\": \"project://Scenes/minimal_scene.almap\",
    \"windowWidth\": 1600,
    \"windowHeight\": 900,
    \"developmentMode\": true
}
")

file(GENERATE
    OUTPUT "${PLAYER_RUNTIME_PROJECT_DATABASE_FILE}"
    CONTENT "{
    \"assets\": [{\n        \"guid\": \"c5b9c9e1-21a2-4c3e-9bb5-cb4d1be9a0c1\",\n        \"path\": \"project://Scenes/minimal_scene.almap\",\n        \"type\": \"Ailu::SceneManagement::Scene\"\n    }]
}
")

add_custom_command(TARGET Player POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:Player>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PLAYER_RUNTIME_CONFIG_FILE}" "$<TARGET_FILE_DIR:Player>/player.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/Editor/EngineConfig.json" "$<TARGET_FILE_DIR:Player>/EngineConfig.json"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Player>/Data/Engine"
    COMMAND ${CMAKE_COMMAND} "-Dsource=${CMAKE_SOURCE_DIR}/Engine/Res" "-Ddestination=$<TARGET_FILE_DIR:Player>/Data/Engine"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyPlayerEngineResources.cmake"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Player>/Data/Project"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PLAYER_RUNTIME_PROJECT_DATABASE_FILE}" "$<TARGET_FILE_DIR:Player>/Data/Project/AssetDatabase.json"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Player>/Data/Project/Scenes"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PLAYER_RUNTIME_SCENE_FILE}" "$<TARGET_FILE_DIR:Player>/Data/Project/Scenes/minimal_scene.almap"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Player>/Data/Inc/Render"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ENGINE_ROOT_PATH}/Inc/Render/ShaderInterop.h" "$<TARGET_FILE_DIR:Player>/Data/Inc/Render/ShaderInterop.h"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ENGINE_ROOT_PATH}/Inc/Render/ShaderInteropTypes.h" "$<TARGET_FILE_DIR:Player>/Data/Inc/Render/ShaderInteropTypes.h"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ENGINE_ROOT_PATH}/Inc/Render/ShaderFeatureInterop.h" "$<TARGET_FILE_DIR:Player>/Data/Inc/Render/ShaderFeatureInterop.h"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PLAYER_DXC_DLL_DIR}/dxcompiler.dll" "$<TARGET_FILE_DIR:Player>/dxcompiler.dll"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PLAYER_DXC_DLL_DIR}/dxil.dll" "$<TARGET_FILE_DIR:Player>/dxil.dll"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PLAYER_PIX_DLL}" "$<TARGET_FILE_DIR:Player>/WinPixEventRuntime.dll"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PLAYER_FBX_DLL}" "$<TARGET_FILE_DIR:Player>/libfbxsdk.dll"
    COMMAND "$<TARGET_FILE:AiluRuntimeSuite>" document-manifest "$<TARGET_FILE_DIR:Player>/Data" "project://Scenes/minimal_scene.almap"
    COMMENT "Preparing Player runtime config"
    VERBATIM)

# Only this target publishes a RuntimeSuite.json-bound directory. Developer bin deployment remains a separate, mutable convenience.
set(PLAYER_SUITE_INPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/player.suite.$<LOWER_CASE:$<CONFIG>>.cmake")
set(player_suite_input "set(package_parent [==[${AILU_PLAYER_ARTIFACT_ROOT}/out/player/package/x64]==])\n")
string(APPEND player_suite_input "set(package_directory [==[${PLAYER_PACKAGE_DIR}]==])\nset(configuration [==[$<CONFIG>]==])\n")
string(APPEND player_suite_input "set(player_file [==[$<TARGET_FILE:Player>]==])\nset(player_name [==[$<TARGET_FILE_NAME:Player>]==])\n")
string(APPEND player_suite_input "set(engine_file [==[$<TARGET_FILE:Engine>]==])\nset(engine_name [==[$<TARGET_FILE_NAME:Engine>]==])\n")
string(APPEND player_suite_input "set(dxc_directory [==[${PLAYER_DXC_DLL_DIR}]==])\nset(pix_file [==[${PLAYER_PIX_DLL}]==])\n")
string(APPEND player_suite_input "set(fbx_file [==[${PLAYER_FBX_DLL}]==])\nset(player_config [==[${PLAYER_ROOT_PATH}/player.package.json]==])\n")
string(APPEND player_suite_input "set(engine_config [==[${CMAKE_SOURCE_DIR}/Editor/EngineConfig.json]==])\n")
string(APPEND player_suite_input "set(project_database [==[${PLAYER_RUNTIME_PROJECT_DATABASE_FILE}]==])\n")
string(APPEND player_suite_input "set(scene_file [==[${PLAYER_RUNTIME_SCENE_FILE}]==])\n")
string(APPEND player_suite_input "set(interop_directory [==[${ENGINE_ROOT_PATH}/Inc/Render]==])\n")
string(APPEND player_suite_input "set(engine_resources [==[${ENGINE_ROOT_PATH}/Res]==])\nset(suite_tool [==[$<TARGET_FILE:AiluRuntimeSuite>]==])\n")
file(GENERATE OUTPUT "${PLAYER_SUITE_INPUT}" CONTENT "${player_suite_input}")
add_custom_target(package_player
    COMMAND ${CMAKE_COMMAND} "-Dsuite_input=${PLAYER_SUITE_INPUT}" -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/StagePlayerSuite.cmake"
    DEPENDS Player Engine AiluRuntimeSuite
    COMMENT "Producing and statically validating the paired Player runtime suite"
    VERBATIM)
