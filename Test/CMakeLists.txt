project (Test)
add_executable(BlenderMeshPayloadSmoke EXCLUDE_FROM_ALL BlenderMeshPayloadSmoke.cpp)
target_compile_features(BlenderMeshPayloadSmoke PRIVATE cxx_std_20)
target_include_directories(BlenderMeshPayloadSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Plugins/BlenderLiveLink/Inc")
set_target_properties(BlenderMeshPayloadSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME BlenderMeshPayloadSmoke COMMAND BlenderMeshPayloadSmoke)
add_executable(BVHBuilderEquivalenceSmoke EXCLUDE_FROM_ALL BVHBuilderEquivalenceSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/Framework/Math/BVHBuilder.cpp")
target_compile_features(BVHBuilderEquivalenceSmoke PRIVATE cxx_std_20)
target_include_directories(BVHBuilderEquivalenceSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(BVHBuilderEquivalenceSmoke PRIVATE AILU_BUILD_DLL)
target_link_libraries(BVHBuilderEquivalenceSmoke PRIVATE Ailu::Math)
set_target_properties(BVHBuilderEquivalenceSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME BVHBuilderEquivalenceSmoke COMMAND BVHBuilderEquivalenceSmoke)
# These standalone targets use the production out-of-line string utilities without linking the Engine DLL.
# Utils.cpp also owns the compatibility UTF conversion calls, whose implementation is StringEncoding.cpp.
set(AILU_STANDALONE_UTILS_SOURCES
    "${CMAKE_SOURCE_DIR}/Engine/Src/Framework/Common/Utils.cpp"
    "${CMAKE_SOURCE_DIR}/Engine/Src/Framework/Core/StringEncoding.cpp")
add_executable(ResourceLifetimeCompilerSmoke EXCLUDE_FROM_ALL ResourceLifetimeCompilerSmoke.cpp)
target_include_directories(ResourceLifetimeCompilerSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_link_libraries(ResourceLifetimeCompilerSmoke PRIVATE Engine)
if(MSVC)
    target_compile_options(ResourceLifetimeCompilerSmoke PRIVATE /utf-8)
endif()
set_target_properties(ResourceLifetimeCompilerSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET ResourceLifetimeCompilerSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ResourceLifetimeCompilerSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:ResourceLifetimeCompilerSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:ResourceLifetimeCompilerSmoke>"
    VERBATIM)
add_test(NAME ResourceLifetimeCompilerSmoke COMMAND ResourceLifetimeCompilerSmoke)
add_executable(GraphicsAnalyzerLayoutSmoke EXCLUDE_FROM_ALL GraphicsAnalyzerLayoutSmoke.cpp)
target_compile_features(GraphicsAnalyzerLayoutSmoke PRIVATE cxx_std_20)
target_include_directories(GraphicsAnalyzerLayoutSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Inc" "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(GraphicsAnalyzerLayoutSmoke PRIVATE UNICODE _UNICODE)
target_link_libraries(GraphicsAnalyzerLayoutSmoke PRIVATE Engine)
if(MSVC)
    target_compile_options(GraphicsAnalyzerLayoutSmoke PRIVATE /utf-8)
endif()
set_target_properties(GraphicsAnalyzerLayoutSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME GraphicsAnalyzerLayoutSmoke COMMAND GraphicsAnalyzerLayoutSmoke)
add_custom_command(TARGET GraphicsAnalyzerLayoutSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GraphicsAnalyzerLayoutSmoke>"
    VERBATIM)

add_executable(GraphicsAnalyzerModelSmoke EXCLUDE_FROM_ALL GraphicsAnalyzerModelSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Widgets/GraphicsAnalyzerModel.cpp"
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/FrameDebugger/FrameCaptureSession.cpp"
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/FrameDebugger/FrameCaptureWriter.cpp"
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/FrameDebugger/FrameCaptureFinalizer.cpp")
target_compile_features(GraphicsAnalyzerModelSmoke PRIVATE cxx_std_20)
target_include_directories(GraphicsAnalyzerModelSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Inc" "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(GraphicsAnalyzerModelSmoke PRIVATE AILU_BUILD_DLL UNICODE _UNICODE)
if(MSVC)
    target_compile_options(GraphicsAnalyzerModelSmoke PRIVATE /utf-8)
endif()
set_target_properties(GraphicsAnalyzerModelSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME GraphicsAnalyzerModelSmoke COMMAND GraphicsAnalyzerModelSmoke)

add_executable(FrameCaptureOwnershipSmoke EXCLUDE_FROM_ALL FrameCaptureOwnershipSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/FrameDebugger/FrameCaptureSession.cpp"
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/FrameDebugger/FrameCaptureWriter.cpp"
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/FrameDebugger/FrameCaptureFinalizer.cpp")
target_compile_features(FrameCaptureOwnershipSmoke PRIVATE cxx_std_20)
target_include_directories(FrameCaptureOwnershipSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(FrameCaptureOwnershipSmoke PRIVATE AILU_BUILD_DLL UNICODE _UNICODE)
if(MSVC)
    target_compile_options(FrameCaptureOwnershipSmoke PRIVATE /utf-8)
endif()
set_target_properties(FrameCaptureOwnershipSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME FrameCaptureOwnershipSmoke COMMAND FrameCaptureOwnershipSmoke)



add_executable(ResourceLifetimeModelSmoke EXCLUDE_FROM_ALL ResourceLifetimeModelSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Widgets/ResourceLifetimeModel.cpp")
target_link_libraries(ResourceLifetimeModelSmoke PRIVATE Engine)
add_custom_command(TARGET ResourceLifetimeModelSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ResourceLifetimeModelSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:ResourceLifetimeModelSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:ResourceLifetimeModelSmoke>"
    VERBATIM)
target_compile_features(ResourceLifetimeModelSmoke PRIVATE cxx_std_20)
target_include_directories(ResourceLifetimeModelSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Inc" "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(ResourceLifetimeModelSmoke PRIVATE AILU_BUILD_DLL UNICODE _UNICODE)
if(MSVC)
    target_compile_options(ResourceLifetimeModelSmoke PRIVATE /utf-8)
endif()
set_target_properties(ResourceLifetimeModelSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME ResourceLifetimeModelSmoke COMMAND ResourceLifetimeModelSmoke)

add_executable(RenderGraphCanvasModelSmoke EXCLUDE_FROM_ALL RenderGraphCanvasModelSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Widgets/RenderGraphCanvasModel.cpp" ${AILU_STANDALONE_UTILS_SOURCES})
target_compile_features(RenderGraphCanvasModelSmoke PRIVATE cxx_std_20)
target_include_directories(RenderGraphCanvasModelSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Inc" "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(RenderGraphCanvasModelSmoke PRIVATE AILU_BUILD_DLL UNICODE _UNICODE)
if(MSVC)
    target_compile_options(RenderGraphCanvasModelSmoke PRIVATE /utf-8)
endif()
set_target_properties(RenderGraphCanvasModelSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME RenderGraphCanvasModelSmoke COMMAND RenderGraphCanvasModelSmoke)

add_executable(CapturedTextureImageSmoke EXCLUDE_FROM_ALL CapturedTextureImageSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/FrameDebugger/CapturedTextureImage.cpp")
target_compile_features(CapturedTextureImageSmoke PRIVATE cxx_std_20)
target_link_libraries(CapturedTextureImageSmoke PRIVATE DirectXTex)
target_include_directories(CapturedTextureImageSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(CapturedTextureImageSmoke PRIVATE AILU_BUILD_DLL UNICODE _UNICODE)
if(MSVC)
    target_compile_options(CapturedTextureImageSmoke PRIVATE /utf-8)
endif()
set_target_properties(CapturedTextureImageSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME CapturedTextureImageSmoke COMMAND CapturedTextureImageSmoke)

add_executable(VectorFormatSmoke VectorFormatSmoke.cpp)
target_link_libraries(VectorFormatSmoke PRIVATE Ailu::Math)
set_target_properties(VectorFormatSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME VectorFormatSmoke COMMAND VectorFormatSmoke)
add_executable(VectorFormatEngineSmoke VectorFormatSmoke.cpp)
target_compile_features(VectorFormatEngineSmoke PRIVATE cxx_std_20)
target_include_directories(VectorFormatEngineSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_link_libraries(VectorFormatEngineSmoke PRIVATE "$<TARGET_LINKER_FILE:Engine>")
add_dependencies(VectorFormatEngineSmoke Engine)
if(MSVC)
    target_compile_options(VectorFormatEngineSmoke PRIVATE /utf-8)
endif()
set_target_properties(VectorFormatEngineSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET VectorFormatEngineSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:VectorFormatEngineSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll"
        "${CMAKE_SOURCE_DIR}/Engine/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:VectorFormatEngineSmoke>"
    VERBATIM)
add_test(NAME VectorFormatEngineSmoke COMMAND VectorFormatEngineSmoke)

# CPU placement algorithm is validated independently of the Engine DLL and GPU initialization.
add_executable(SurfelPlacementSmoke SurfelPlacementSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/Features/Surfel/SurfelPlacement.cpp")
target_compile_features(SurfelPlacementSmoke PRIVATE cxx_std_20)
target_include_directories(SurfelPlacementSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(SurfelPlacementSmoke PRIVATE AILU_BUILD_DLL)
target_link_libraries(SurfelPlacementSmoke PRIVATE Ailu::Math)
set_target_properties(SurfelPlacementSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME SurfelPlacementSmoke COMMAND SurfelPlacementSmoke)

add_executable(SurfelRejectionSmoke SurfelRejectionSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/Features/Surfel/SurfelPlacement.cpp")
target_compile_features(SurfelRejectionSmoke PRIVATE cxx_std_20)
target_include_directories(SurfelRejectionSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(SurfelRejectionSmoke PRIVATE AILU_BUILD_DLL)
target_link_libraries(SurfelRejectionSmoke PRIVATE Ailu::Math)
set_target_properties(SurfelRejectionSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME SurfelRejectionSmoke COMMAND SurfelRejectionSmoke)

add_executable(SurfelSceneGeometrySmoke SurfelSceneGeometrySmoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/Scene/TransformSystem.cpp"
    "${CMAKE_SOURCE_DIR}/Engine/Src/Framework/Math/Transform.cpp")
target_compile_features(SurfelSceneGeometrySmoke PRIVATE cxx_std_20)
target_link_libraries(SurfelSceneGeometrySmoke PRIVATE Engine)
# This target compiles TransformSystem, whose CPUProfileBlock layout must match the Engine DLL.
if(AILU_ENABLE_TRACY)
    target_compile_definitions(SurfelSceneGeometrySmoke PRIVATE TRACY_ENABLE TRACY_IMPORTS)
    if(AILU_TRACY_ON_DEMAND)
        target_compile_definitions(SurfelSceneGeometrySmoke PRIVATE TRACY_ON_DEMAND)
    endif()
endif()
set_target_properties(SurfelSceneGeometrySmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET SurfelSceneGeometrySmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:SurfelSceneGeometrySmoke>"
    VERBATIM)
add_test(NAME SurfelSceneGeometrySmoke COMMAND SurfelSceneGeometrySmoke)
if(MSVC)
    target_compile_options(SurfelPlacementSmoke PRIVATE /utf-8)
    target_compile_options(SurfelRejectionSmoke PRIVATE /utf-8)
    target_compile_options(SurfelSceneGeometrySmoke PRIVATE /utf-8)
endif()

add_executable(JoltSdkSmoke EXCLUDE_FROM_ALL JoltSdkSmoke.cpp)
target_compile_features(JoltSdkSmoke PRIVATE cxx_std_20)
target_link_libraries(JoltSdkSmoke PRIVATE Jolt)
set_target_properties(JoltSdkSmoke PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL"
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(JoltSdkSmoke PRIVATE /utf-8 /W4)
endif()
add_test(NAME JoltSdkSmoke COMMAND JoltSdkSmoke)
add_executable(Physics3DWorldSmoke EXCLUDE_FROM_ALL Physics3DWorldSmoke.cpp)
target_compile_features(Physics3DWorldSmoke PRIVATE cxx_std_20)
target_link_libraries(Physics3DWorldSmoke PRIVATE Engine)
set_target_properties(Physics3DWorldSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET Physics3DWorldSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:Physics3DWorldSmoke>"
    VERBATIM)
add_test(NAME Physics3DWorldSmoke COMMAND Physics3DWorldSmoke)
# Fault injection is confined to this CPU-only executable; it compiles the production implementation.
add_executable(Physics3DFaultSmoke EXCLUDE_FROM_ALL Physics3DWorldSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/Physics/3D/Physics3DRuntime.cpp"
    "${CMAKE_SOURCE_DIR}/Engine/Src/Physics/3D/Physics3DWorld.cpp")
target_compile_features(Physics3DFaultSmoke PRIVATE cxx_std_20)
target_include_directories(Physics3DFaultSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(Physics3DFaultSmoke PRIVATE AILU_BUILD_DLL AILU_PHYSICS3D_TEST_FAULTS)
target_link_libraries(Physics3DFaultSmoke PRIVATE Jolt Ailu::Math)
set_target_properties(Physics3DFaultSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>"
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
if(MSVC)
    target_compile_options(Physics3DWorldSmoke PRIVATE /utf-8)
    target_compile_options(Physics3DFaultSmoke PRIVATE /utf-8)
endif()
add_test(NAME Physics3DFaultSmoke COMMAND Physics3DFaultSmoke)
add_executable(GpuTimestampValidation EXCLUDE_FROM_ALL GpuTimestampValidation.cpp)
target_compile_features(GpuTimestampValidation PRIVATE cxx_std_20)
target_link_libraries(GpuTimestampValidation PRIVATE d3d12 dxgi)
set_target_properties(GpuTimestampValidation PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(GpuTimestampValidation PRIVATE /utf-8 /W4)
endif()
add_executable(RhiDeviceCapsSmoke RhiDeviceCapsSmoke.cpp)
target_include_directories(RhiDeviceCapsSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_features(RhiDeviceCapsSmoke PRIVATE cxx_std_20)
set_target_properties(RhiDeviceCapsSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME RhiDeviceCapsSmoke COMMAND RhiDeviceCapsSmoke)
if(MSVC)
    target_compile_options(RhiDeviceCapsSmoke PRIVATE /utf-8)
endif()
add_executable(NativeStateChurnControl EXCLUDE_FROM_ALL NativeStateChurnControl.cpp)
target_link_libraries(NativeStateChurnControl PRIVATE d3d12 dxgi)
set_target_properties(NativeStateChurnControl PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_executable(D3DDebugMessageCaptureSmoke D3DDebugMessageCaptureSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/RHI/DX12/D3DDebugMessageCapture.cpp")
target_include_directories(D3DDebugMessageCaptureSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(D3DDebugMessageCaptureSmoke PRIVATE AILU_BUILD_DLL)
target_link_libraries(D3DDebugMessageCaptureSmoke PRIVATE d3d12 dxgi)
set_target_properties(D3DDebugMessageCaptureSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(D3DDebugMessageCaptureSmoke PRIVATE /utf-8)
endif()
add_executable(DescriptorLifetimeModelSmoke DescriptorLifetimeModelSmoke.cpp)
target_include_directories(DescriptorLifetimeModelSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
set_target_properties(DescriptorLifetimeModelSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_executable(RhiResourcePoolSmoke RhiResourcePoolSmoke.cpp)
target_include_directories(RhiResourcePoolSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_link_libraries(RhiResourcePoolSmoke PRIVATE Engine)
set_target_properties(RhiResourcePoolSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET RhiResourcePoolSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:RhiResourcePoolSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:RhiResourcePoolSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:RhiResourcePoolSmoke>"
    VERBATIM)
if(MSVC)
    target_compile_options(RhiResourcePoolSmoke PRIVATE /utf-8)
endif()
add_test(NAME RhiResourcePoolBufferHash COMMAND RhiResourcePoolSmoke buffer-hash)
add_test(NAME RhiResourcePoolBufferPool COMMAND RhiResourcePoolSmoke buffer-pool)
add_test(NAME RhiResourcePoolTexturePool COMMAND RhiResourcePoolSmoke texture-pool)
# CPU-only font lifecycle coverage uses exactly the production raster service implementation.
add_executable(FontRasterCacheSmoke FontRasterCacheSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/FontRasterCache.cpp"
    "${CMAKE_SOURCE_DIR}/Engine/Src/Render/FontRasterLayout.cpp")
target_include_directories(FontRasterCacheSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(FontRasterCacheSmoke PRIVATE AILU_BUILD_DLL)
target_link_libraries(FontRasterCacheSmoke PRIVATE freetype Ailu::Math)
set_target_properties(FontRasterCacheSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(FontRasterCacheSmoke PRIVATE /utf-8)
endif()

set(TEST_ROOT_PATH ${CMAKE_SOURCE_DIR}/Test)
set(ENGINE_ROOT_PATH ${CMAKE_SOURCE_DIR}/Engine)
set(EDITOR_ROOT_PATH ${CMAKE_SOURCE_DIR}/Editor)

# Standalone M2 executable: no Engine DLL, CUDA SDK headers or OIDN import library.
add_executable(OidnGpuInteropSpike OidnGpuInteropSpike.cpp
    "${ENGINE_ROOT_PATH}/Src/RHI/DX12/OidnGpuInteropD3D12.cpp")
target_include_directories(OidnGpuInteropSpike PRIVATE "${ENGINE_ROOT_PATH}/Src")
target_compile_definitions(OidnGpuInteropSpike PRIVATE AILU_WITH_OIDN_GPU=$<BOOL:${AILU_WITH_OIDN_GPU}>)
target_link_libraries(OidnGpuInteropSpike PRIVATE d3d12 dxgi d3dcompiler)
if(MSVC)
    target_compile_options(OidnGpuInteropSpike PRIVATE /utf-8)
endif()
set_target_properties(OidnGpuInteropSpike PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${AiluBuildPath}/out/test/bin/x64/debug"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${AiluBuildPath}/out/test/bin/x64/release")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${AiluBuildPath}/out/test/bin/x64)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG ${AiluBuildPath}/out/test/bin/x64/debug)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${AiluBuildPath}/out/test/bin/x64/release)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${AiluBuildPath}/out/test/bin/x64/relwithdebinfo)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${AiluBuildPath}/out/test/bin/x64/minsizerel)
# 设置 C++ 标准
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# 自定义递归函数

file(GLOB_RECURSE SRC_SOURCES CONFIGURE_DEPENDS "${TEST_ROOT_PATH}/Src/*.cpp" "${TEST_ROOT_PATH}/Src/*.h")
list(APPEND PROJECT_SOURCES ${SRC_SOURCES})
#aux_source_directory (${CMAKE_SOURCE_DIR}/Ext/imgui IMGUI_ROOT)
#set(IMGUI_BACKENDS ${CMAKE_SOURCE_DIR}/Ext/imgui/backends/imgui_impl_dx12.cpp;${CMAKE_SOURCE_DIR}/Ext/imgui/backends/imgui_impl_win32.cpp)
# aux_source_directory (Src Editor_src_dir)
# 为目标添加 include 目录

function(ailu_configure_test_target target_name)
    target_include_directories(${target_name} PUBLIC ${TEST_ROOT_PATH}/)
    target_include_directories(${target_name} PUBLIC ${TEST_ROOT_PATH}/Inc)
    target_include_directories(${target_name} PUBLIC ${EDITOR_ROOT_PATH}/Inc)
    target_include_directories(${target_name} PUBLIC ${ENGINE_ROOT_PATH}/Ext)
    target_include_directories(${target_name} PUBLIC ${ENGINE_ROOT_PATH})
    target_include_directories(${target_name} PUBLIC ${ENGINE_ROOT_PATH}/Inc)
    target_include_directories(${target_name} PUBLIC ${ENGINE_ROOT_PATH}/Ext/tracy/public)
    target_include_directories(${target_name} PUBLIC ${ENGINE_ROOT_PATH}/Ext/imgui)
    target_include_directories(${target_name} PUBLIC ${ENGINE_ROOT_PATH}/Ext/fbxsdk)
    target_include_directories(${target_name} PUBLIC ${ENGINE_ROOT_PATH}/Ext/fbxsdk/include)
    if (AILU_ENABLE_LUA_SCRIPTING)
        target_include_directories(${target_name} PUBLIC ${AILU_SOL2_INCLUDE_DIR})
        target_include_directories(${target_name} PUBLIC ${AILU_LUA_INCLUDE_DIR})
        if (AILU_LUA_SOURCE_DIR)
            target_include_directories(${target_name} PUBLIC ${AILU_LUA_SOURCE_DIR})
        endif()
    endif()

    target_compile_definitions(${target_name} PUBLIC
        Editor_EXPORTS
        FBXSDK_SHARED
        _WINDOWS
        UNICODE
        _UNICODE
        AILU_ENABLE_LUA_SCRIPTING=$<BOOL:${AILU_ENABLE_LUA_SCRIPTING}>
        $<$<CONFIG:Debug>:_DEBUG>)

    if (AILU_ENABLE_TRACY)
        target_compile_definitions(${target_name} PUBLIC TRACY_ENABLE TRACY_IMPORTS)
        if (AILU_TRACY_ON_DEMAND)
            target_compile_definitions(${target_name} PUBLIC TRACY_ON_DEMAND)
        endif()
    endif()

    if (MSVC)
        target_compile_options(${target_name} PUBLIC /MP /utf-8 /wd4819)
    endif()

    if (TARGET Engine)
        target_link_libraries(${target_name} PRIVATE Engine)
    else()
        target_link_libraries(${target_name} PRIVATE ${AILU_ENGINE_IMPORT_LIB})
    endif()

    target_link_libraries(${target_name} PRIVATE ${AILU_FBXSDK_LINK_LIB})
endfunction()

foreach(streaming_smoke IN ITEMS GpuResourceRegistryConcurrencySmoke RenderingStatesConcurrencySmoke)
    add_executable(${streaming_smoke} EXCLUDE_FROM_ALL ${streaming_smoke}.cpp)
    ailu_configure_test_target(${streaming_smoke})
    set_target_properties(${streaming_smoke} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
    add_test(NAME ${streaming_smoke} COMMAND ${streaming_smoke})
    add_custom_command(TARGET ${streaming_smoke} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${streaming_smoke}>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
            "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll"
            "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:${streaming_smoke}>"
        VERBATIM)
endforeach()
add_executable(RenderPathContractSmoke RenderPathContractSmoke.cpp)
ailu_configure_test_target(RenderPathContractSmoke)
add_test(NAME RenderPathContractSmoke COMMAND RenderPathContractSmoke)
add_executable(AutomationSessionSmoke EXCLUDE_FROM_ALL AutomationSessionSmoke.cpp
    "${EDITOR_ROOT_PATH}/Src/Automation/AutomationTypes.cpp"
    "${EDITOR_ROOT_PATH}/Src/Automation/AutomationJson.cpp"
    "${EDITOR_ROOT_PATH}/Src/Automation/AutomationSession.cpp")
ailu_configure_test_target(AutomationSessionSmoke)
set_target_properties(AutomationSessionSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET AutomationSessionSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AutomationSessionSmoke>"
    VERBATIM)
add_executable(ProjectVersionSmoke EXCLUDE_FROM_ALL ProjectVersionSmoke.cpp)
ailu_configure_test_target(ProjectVersionSmoke)
set_target_properties(ProjectVersionSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET ProjectVersionSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ProjectVersionSmoke>"
    VERBATIM)
add_executable(LauncherProjectBrowserSmoke EXCLUDE_FROM_ALL LauncherProjectBrowserSmoke.cpp
    "${EDITOR_ROOT_PATH}/Src/Launcher/ProjectBrowser.cpp")
ailu_configure_test_target(LauncherProjectBrowserSmoke)
target_link_libraries(LauncherProjectBrowserSmoke PRIVATE shell32 ole32)
set_target_properties(LauncherProjectBrowserSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET LauncherProjectBrowserSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LauncherProjectBrowserSmoke>"
    VERBATIM)
add_executable(LauncherProjectTemplateSmoke EXCLUDE_FROM_ALL LauncherProjectTemplateSmoke.cpp
    "${EDITOR_ROOT_PATH}/Src/Launcher/ProjectBrowser.cpp")
ailu_configure_test_target(LauncherProjectTemplateSmoke)
target_link_libraries(LauncherProjectTemplateSmoke PRIVATE shell32 ole32)
set_target_properties(LauncherProjectTemplateSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET LauncherProjectTemplateSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LauncherProjectTemplateSmoke>"
    VERBATIM)
add_executable(LauncherStartupSmokeRunner EXCLUDE_FROM_ALL LauncherStartupSmokeRunner.cpp)
target_compile_features(LauncherStartupSmokeRunner PRIVATE cxx_std_20)
target_link_libraries(LauncherStartupSmokeRunner PRIVATE user32)
set_target_properties(LauncherStartupSmokeRunner PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(LauncherStartupSmokeRunner PRIVATE /utf-8)
endif()
add_executable(GpuWorkloadBenchmark EXCLUDE_FROM_ALL GpuWorkloadBenchmark.cpp)
add_executable(Physics3DSceneSmoke EXCLUDE_FROM_ALL Physics3DSceneSmoke.cpp)
ailu_configure_test_target(Physics3DSceneSmoke)
# Session boundary coverage; requires an explicit fresh artifact path and a wrapper GPU lock.
add_executable(GameplayPhysicsObservationSmoke EXCLUDE_FROM_ALL GameplayPhysicsObservationSmoke.cpp)
ailu_configure_test_target(GameplayPhysicsObservationSmoke)
set_target_properties(GameplayPhysicsObservationSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET GameplayPhysicsObservationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GameplayPhysicsObservationSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll"
        "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:GameplayPhysicsObservationSmoke>"
    VERBATIM)
add_executable(Physics3DSerializationSmoke EXCLUDE_FROM_ALL Physics3DSerializationSmoke.cpp)
ailu_configure_test_target(Physics3DSerializationSmoke)
add_executable(Physics3DDeliverySmoke EXCLUDE_FROM_ALL Physics3DDeliverySmoke.cpp)
ailu_configure_test_target(Physics3DDeliverySmoke)
add_executable(Physics3DGameplaySmoke EXCLUDE_FROM_ALL Physics3DGameplaySmoke.cpp)
ailu_configure_test_target(Physics3DGameplaySmoke)
add_executable(Physics3DScriptSmoke EXCLUDE_FROM_ALL Physics3DScriptSmoke.cpp)
ailu_configure_test_target(Physics3DScriptSmoke)
# Compile the actual disabled branches without Engine's enabled-Lua PCH, definitions, sol2 or Lua include paths.
add_library(Physics3DNoLuaCompile OBJECT EXCLUDE_FROM_ALL Physics3DNoLuaCompile.cpp
    "${ENGINE_ROOT_PATH}/Src/Framework/Script/ScriptSystem.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Script/ScriptPhysics3D.cpp"
    "${ENGINE_ROOT_PATH}/Src/Physics/3D/Physics3D.cpp"
    "${ENGINE_ROOT_PATH}/Src/Physics/3D/Physics3DSystem.cpp")
get_target_property(physics_no_lua_includes Engine INCLUDE_DIRECTORIES)
list(FILTER physics_no_lua_includes EXCLUDE REGEX "([Ss][Oo][Ll]2|[Ll][Uu][Aa])")
target_include_directories(Physics3DNoLuaCompile PRIVATE ${physics_no_lua_includes})
target_compile_features(Physics3DNoLuaCompile PRIVATE cxx_std_20)
target_link_libraries(Physics3DNoLuaCompile PRIVATE Ailu::Math)
target_compile_definitions(Physics3DNoLuaCompile PRIVATE AILU_ENABLE_LUA_SCRIPTING=0 AILU_BUILD_DLL FBXSDK_SHARED UNICODE _UNICODE
    AILU_ENABLE_ENGINE_PROFILER=$<BOOL:${AILU_ENABLE_ENGINE_PROFILER}>)
add_dependencies(Physics3DNoLuaCompile ailu_reflection_codegen)
if(MSVC)
    target_compile_options(Physics3DNoLuaCompile PRIVATE /utf-8 /W3 /bigobj)
endif()
add_executable(Physics3DRetirementSmoke EXCLUDE_FROM_ALL Physics3DRetirementSmoke.cpp)
ailu_configure_test_target(Physics3DRetirementSmoke)
target_link_libraries(Physics3DRetirementSmoke PRIVATE d3d12 dxgi)
foreach(physics_target IN ITEMS Physics3DSceneSmoke Physics3DRetirementSmoke Physics3DSerializationSmoke Physics3DGameplaySmoke Physics3DScriptSmoke Physics3DDeliverySmoke)
    set_target_properties(${physics_target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
    add_custom_command(TARGET ${physics_target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${physics_target}>" VERBATIM)
endforeach()
# Scene/GPU smoke runners require a caller-selected working directory under F:/AiluEngine/TestArtifacts.
ailu_configure_test_target(GpuWorkloadBenchmark)
target_compile_features(GpuWorkloadBenchmark PRIVATE cxx_std_20)
target_link_libraries(GpuWorkloadBenchmark PRIVATE d3d12 dxgi)
set_target_properties(GpuWorkloadBenchmark PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET GpuWorkloadBenchmark POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GpuWorkloadBenchmark>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:GpuWorkloadBenchmark>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll"
        "$<TARGET_FILE_DIR:GpuWorkloadBenchmark>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:GpuWorkloadBenchmark>"
    VERBATIM)
add_executable(CpuWorkloadBenchmark CpuWorkloadBenchmark.cpp "${ENGINE_ROOT_PATH}/Src/Scene/TransformSystem.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/Transform.cpp")
ailu_configure_test_target(CpuWorkloadBenchmark)
target_compile_features(CpuWorkloadBenchmark PRIVATE cxx_std_20)
target_link_libraries(CpuWorkloadBenchmark PRIVATE psapi)
set_target_properties(CpuWorkloadBenchmark PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET CpuWorkloadBenchmark POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:CpuWorkloadBenchmark>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:CpuWorkloadBenchmark>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:CpuWorkloadBenchmark>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll" "$<TARGET_FILE_DIR:CpuWorkloadBenchmark>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:CpuWorkloadBenchmark>"
    VERBATIM)
add_executable(Test
    "Test.cpp"
    "Test.h"
    "Src/TestAnimation.cpp"
    "Src/TestAutomationCore.cpp"
    "Src/TestAutomationReadModel.cpp"
    "Src/TestAutomationAdapter.cpp"
    "Src/TestAutomationTransport.cpp"
    "Src/TestAutomationCommand.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/Undo.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationTypes.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationService.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationReadModel.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationAdapter.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationJson.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationSession.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationPipeServer.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationCommand.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Terrain/TerrainEditSession.cpp"
)
set_target_properties(Test PROPERTIES OUTPUT_NAME "Test")
ailu_configure_test_target(Test)

add_executable(CameraTemporalHistorySmoke "CameraTemporalHistorySmoke.cpp")
ailu_configure_test_target(CameraTemporalHistorySmoke)
add_custom_command(TARGET CameraTemporalHistorySmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:CameraTemporalHistorySmoke>"
    VERBATIM)

add_executable(ObjectIdentitySmoke ObjectIdentitySmoke.cpp)
ailu_configure_test_target(ObjectIdentitySmoke)
add_custom_command(TARGET ObjectIdentitySmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ObjectIdentitySmoke>"
    VERBATIM)

add_executable(ObjectRegistryShutdownSmoke ObjectRegistryShutdownSmoke.cpp)
ailu_configure_test_target(ObjectRegistryShutdownSmoke)
add_custom_command(TARGET ObjectRegistryShutdownSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ObjectRegistryShutdownSmoke>"
    VERBATIM)

if (AILU_ENABLE_LUA_SCRIPTING)
    add_executable(ScriptSmoke "ScriptSmoke.cpp")
    set_target_properties(ScriptSmoke PROPERTIES OUTPUT_NAME "ScriptSmoke")
    target_compile_definitions(ScriptSmoke PRIVATE AILU_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
    ailu_configure_test_target(ScriptSmoke)

    add_executable(ScriptRegression "ScriptRegression.cpp")
    set_target_properties(ScriptRegression PROPERTIES OUTPUT_NAME "ScriptRegression")
    target_compile_definitions(ScriptRegression PRIVATE AILU_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
    ailu_configure_test_target(ScriptRegression)
endif()

# Standalone platform tests have no Editor dependency or runtime initialization.
add_library(AiluDynamicLibraryProbe SHARED Plugins/DynamicLibraryProbe/Probe.cpp)
add_executable(DynamicLibrarySmoke DynamicLibrarySmoke.cpp)
target_link_libraries(DynamicLibrarySmoke PRIVATE Engine)
target_compile_definitions(DynamicLibrarySmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(DynamicLibrarySmoke PRIVATE /utf-8)
endif()
add_dependencies(DynamicLibrarySmoke AiluDynamicLibraryProbe)
add_custom_command(TARGET DynamicLibrarySmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:DynamicLibrarySmoke>"
    VERBATIM)

add_executable(LogSmoke LogSmoke.cpp)
target_link_libraries(LogSmoke PRIVATE Engine)
target_compile_definitions(LogSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(LogSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET LogSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LogSmoke>"
    VERBATIM)

add_executable(ProfilerCapacitySmoke ProfilerCapacitySmoke.cpp)
ailu_configure_test_target(ProfilerCapacitySmoke)
add_custom_command(TARGET ProfilerCapacitySmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ProfilerCapacitySmoke>"
    VERBATIM)
add_test(NAME ProfilerCapacitySmoke COMMAND ProfilerCapacitySmoke)

add_executable(StringEncodingSmoke StringEncodingSmoke.cpp)
target_link_libraries(StringEncodingSmoke PRIVATE Engine)
target_compile_definitions(StringEncodingSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(StringEncodingSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET StringEncodingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:StringEncodingSmoke>"
    VERBATIM)

add_executable(UnicodeTextSmoke UnicodeTextSmoke.cpp)
target_link_libraries(UnicodeTextSmoke PRIVATE Engine)
target_compile_definitions(UnicodeTextSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(UnicodeTextSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET UnicodeTextSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:UnicodeTextSmoke>"
    VERBATIM)

add_executable(AssetMigrationSmoke AssetMigrationSmoke.cpp)
target_link_libraries(AssetMigrationSmoke PRIVATE Engine)
target_compile_definitions(AssetMigrationSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(AssetMigrationSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET AssetMigrationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetMigrationSmoke>"
    VERBATIM)

add_executable(AssetPathSmoke AssetPathSmoke.cpp)
target_link_libraries(AssetPathSmoke PRIVATE Engine)
target_compile_definitions(AssetPathSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(AssetPathSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET AssetPathSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetPathSmoke>"
    VERBATIM)

add_executable(EngineRuntimeBaseSmoke EngineRuntimeBaseSmoke.cpp)
target_link_libraries(EngineRuntimeBaseSmoke PRIVATE Engine)
target_compile_definitions(EngineRuntimeBaseSmoke PRIVATE UNICODE _UNICODE)
add_custom_command(TARGET EngineRuntimeBaseSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:EngineRuntimeBaseSmoke>"
    VERBATIM)

add_executable(MemoryTelemetrySmoke MemoryTelemetrySmoke.cpp)
target_link_libraries(MemoryTelemetrySmoke PRIVATE Engine)
target_compile_definitions(MemoryTelemetrySmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(MemoryTelemetrySmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET MemoryTelemetrySmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:MemoryTelemetrySmoke>"
    VERBATIM)

# CPU-only allocator targets compile the production sources directly, with only logging/assertion plumbing stubbed.
set(AILU_LINEAR_ALLOCATOR_TEST_SOURCES
    LinearAllocatorTestSupport.cpp
    "${ENGINE_ROOT_PATH}/Src/Framework/Common/Allocator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Common/LinearAllocator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Common/LinearMemoryResource.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Common/ScratchAllocator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/FrameAllocator.cpp")
add_executable(LinearAllocatorSmoke LinearAllocatorSmoke.cpp ${AILU_LINEAR_ALLOCATOR_TEST_SOURCES})
target_include_directories(LinearAllocatorSmoke PRIVATE "${ENGINE_ROOT_PATH}" "${ENGINE_ROOT_PATH}/Inc" "${ENGINE_ROOT_PATH}/Ext"
    "${ENGINE_ROOT_PATH}/Ext/tracy/public")
target_compile_definitions(LinearAllocatorSmoke PRIVATE AILU_BUILD_DLL ENGINE_EXPORTS UNICODE _UNICODE)
if(MSVC)
    target_compile_options(LinearAllocatorSmoke PRIVATE /utf-8 /wd4819)
endif()
add_test(NAME LinearAllocatorSmoke COMMAND LinearAllocatorSmoke)

add_executable(LinearAllocatorBenchmark EXCLUDE_FROM_ALL LinearAllocatorBenchmark.cpp ${AILU_LINEAR_ALLOCATOR_TEST_SOURCES})
target_include_directories(LinearAllocatorBenchmark PRIVATE "${ENGINE_ROOT_PATH}" "${ENGINE_ROOT_PATH}/Inc" "${ENGINE_ROOT_PATH}/Ext"
    "${ENGINE_ROOT_PATH}/Ext/tracy/public")
target_compile_definitions(LinearAllocatorBenchmark PRIVATE AILU_BUILD_DLL ENGINE_EXPORTS UNICODE _UNICODE)
if(MSVC)
    target_compile_options(LinearAllocatorBenchmark PRIVATE /utf-8 /wd4819)
endif()

# Container/PMR adapters share the CPU-only production-source fixture above.
set(AILU_ALLOCATOR_ADAPTER_TEST_SOURCES
    ${AILU_LINEAR_ALLOCATOR_TEST_SOURCES}
    "${ENGINE_ROOT_PATH}/Src/Framework/Common/HeapAllocator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/FrameMemoryResource.cpp")
add_executable(AllocatorAdaptersSmoke EXCLUDE_FROM_ALL AllocatorAdaptersSmoke.cpp ${AILU_ALLOCATOR_ADAPTER_TEST_SOURCES})
add_executable(MemoryOwnerAllocatorSmoke MemoryOwnerAllocatorSmoke.cpp ${AILU_ALLOCATOR_ADAPTER_TEST_SOURCES})
add_executable(AllocatorAdaptersBenchmark EXCLUDE_FROM_ALL AllocatorAdaptersBenchmark.cpp ${AILU_ALLOCATOR_ADAPTER_TEST_SOURCES})
foreach(target_name IN ITEMS AllocatorAdaptersSmoke AllocatorAdaptersBenchmark MemoryOwnerAllocatorSmoke)
    target_include_directories(${target_name} PRIVATE "${ENGINE_ROOT_PATH}" "${ENGINE_ROOT_PATH}/Inc" "${ENGINE_ROOT_PATH}/Ext"
        "${ENGINE_ROOT_PATH}/Ext/tracy/public")
    target_compile_definitions(${target_name} PRIVATE AILU_BUILD_DLL ENGINE_EXPORTS UNICODE _UNICODE)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /utf-8 /wd4819)
    endif()
endforeach()
add_test(NAME AllocatorAdaptersSmoke COMMAND AllocatorAdaptersSmoke)
add_test(NAME MemoryOwnerAllocatorSmoke COMMAND MemoryOwnerAllocatorSmoke)
add_executable(AllocatorAdaptersDllSmoke EXCLUDE_FROM_ALL AllocatorAdaptersSmoke.cpp)
target_link_libraries(AllocatorAdaptersDllSmoke PRIVATE Engine)
target_compile_definitions(AllocatorAdaptersDllSmoke PRIVATE AILU_ADAPTER_DLL_TEST UNICODE _UNICODE)
if(MSVC)
    target_compile_options(AllocatorAdaptersDllSmoke PRIVATE /utf-8 /wd4819)
endif()
add_custom_command(TARGET AllocatorAdaptersDllSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AllocatorAdaptersDllSmoke>"
    VERBATIM)
add_test(NAME AllocatorAdaptersDllSmoke COMMAND AllocatorAdaptersDllSmoke)

add_executable(RenderScratchSlicesSmoke EXCLUDE_FROM_ALL RenderScratchSlicesSmoke.cpp)
ailu_configure_test_target(RenderScratchSlicesSmoke)
target_include_directories(RenderScratchSlicesSmoke PRIVATE "${ENGINE_ROOT_PATH}/Src")
add_custom_command(TARGET RenderScratchSlicesSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:RenderScratchSlicesSmoke>"
    VERBATIM)
add_test(NAME RenderScratchSlicesSmoke COMMAND RenderScratchSlicesSmoke)

add_executable(AssetHeapContainersSmoke EXCLUDE_FROM_ALL AssetHeapContainersSmoke.cpp)
ailu_configure_test_target(AssetHeapContainersSmoke)
add_custom_command(TARGET AssetHeapContainersSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetHeapContainersSmoke>"
    VERBATIM)
add_test(NAME AssetHeapContainersSmoke COMMAND AssetHeapContainersSmoke)

add_executable(MeshMemoryAccountingSmoke EXCLUDE_FROM_ALL MeshMemoryAccountingSmoke.cpp)
ailu_configure_test_target(MeshMemoryAccountingSmoke)
add_custom_command(TARGET MeshMemoryAccountingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:MeshMemoryAccountingSmoke>"
    VERBATIM)
add_test(NAME MeshMemoryAccountingSmoke COMMAND MeshMemoryAccountingSmoke)

add_executable(GpuOwnerAccountingSmoke EXCLUDE_FROM_ALL GpuOwnerAccountingSmoke.cpp)
ailu_configure_test_target(GpuOwnerAccountingSmoke)
target_link_libraries(GpuOwnerAccountingSmoke PRIVATE d3d12 dxgi)
add_custom_command(TARGET GpuOwnerAccountingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GpuOwnerAccountingSmoke>"
    VERBATIM)
add_test(NAME GpuOwnerAccountingSmoke COMMAND GpuOwnerAccountingSmoke)

add_executable(MemoryAccountingIntegrationSmoke EXCLUDE_FROM_ALL MemoryAccountingIntegrationSmoke.cpp)
ailu_configure_test_target(MemoryAccountingIntegrationSmoke)
add_custom_command(TARGET MemoryAccountingIntegrationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:MemoryAccountingIntegrationSmoke>"
    VERBATIM)
add_test(NAME MemoryAccountingIntegrationSmoke COMMAND MemoryAccountingIntegrationSmoke)

add_executable(TextWrappingSmoke EXCLUDE_FROM_ALL TextWrappingSmoke.cpp)
ailu_configure_test_target(TextWrappingSmoke)
add_custom_command(TARGET TextWrappingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:TextWrappingSmoke>"
    VERBATIM)
add_test(NAME TextWrappingSmoke COMMAND TextWrappingSmoke)

add_executable(MemoryDiagnosticFixture EXCLUDE_FROM_ALL MemoryDiagnosticFixture.cpp)
target_link_libraries(MemoryDiagnosticFixture PRIVATE Engine)
target_compile_definitions(MemoryDiagnosticFixture PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(MemoryDiagnosticFixture PRIVATE /utf-8)
endif()
add_custom_command(TARGET MemoryDiagnosticFixture POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:MemoryDiagnosticFixture>"
    VERBATIM)

add_executable(AssetImportEncodingSmoke AssetImportEncodingSmoke.cpp)
ailu_configure_test_target(AssetImportEncodingSmoke)
target_link_libraries(AssetImportEncodingSmoke PRIVATE Engine ole32)
target_compile_options(AssetImportEncodingSmoke PRIVATE /utf-8)
add_custom_command(TARGET AssetImportEncodingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetImportEncodingSmoke>"
    VERBATIM)

add_executable(FbxSubmeshBoundsSmoke FbxSubmeshBoundsSmoke.cpp)
ailu_configure_test_target(FbxSubmeshBoundsSmoke)
target_link_libraries(FbxSubmeshBoundsSmoke PRIVATE Engine)
add_custom_command(TARGET FbxSubmeshBoundsSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:FbxSubmeshBoundsSmoke>"
    VERBATIM)

add_executable(PathEncodingSmoke PathEncodingSmoke.cpp)
target_link_libraries(PathEncodingSmoke PRIVATE Engine)
target_compile_definitions(PathEncodingSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(PathEncodingSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET PathEncodingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:PathEncodingSmoke>"
    VERBATIM)

add_executable(ShaderDependencyPathSmoke ShaderDependencyPathSmoke.cpp)
target_link_libraries(ShaderDependencyPathSmoke PRIVATE Engine)
target_compile_definitions(ShaderDependencyPathSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(ShaderDependencyPathSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET ShaderDependencyPathSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ShaderDependencyPathSmoke>"
    VERBATIM)

add_executable(GltfPathSmoke GltfPathSmoke.cpp)
target_link_libraries(GltfPathSmoke PRIVATE Engine)
target_compile_definitions(GltfPathSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(GltfPathSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET GltfPathSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GltfPathSmoke>"
    VERBATIM)

add_executable(EditorLogServiceSmoke EditorLogServiceSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/EditorLogService.cpp")
target_include_directories(EditorLogServiceSmoke PRIVATE "${EDITOR_ROOT_PATH}/Inc" "${ENGINE_ROOT_PATH}/Inc")
target_link_libraries(EditorLogServiceSmoke PRIVATE Engine)
target_compile_definitions(EditorLogServiceSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(EditorLogServiceSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET EditorLogServiceSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:EditorLogServiceSmoke>"
    VERBATIM)

add_executable(ConsoleCommandRegistrySmoke ConsoleCommandRegistrySmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/ConsoleCommandRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/TerminalTranscript.cpp" ${AILU_STANDALONE_UTILS_SOURCES})
target_include_directories(ConsoleCommandRegistrySmoke PRIVATE "${EDITOR_ROOT_PATH}/Inc" "${ENGINE_ROOT_PATH}/Inc")
target_compile_features(ConsoleCommandRegistrySmoke PRIVATE cxx_std_20)
target_compile_definitions(ConsoleCommandRegistrySmoke PRIVATE AILU_BUILD_DLL)
if(MSVC)
    target_compile_options(ConsoleCommandRegistrySmoke PRIVATE /utf-8)
endif()

add_executable(AutomationConsoleBridgeSmoke AutomationConsoleBridgeSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationConsoleBridge.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationJson.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationTypes.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/ConsoleCommandRegistry.cpp" ${AILU_STANDALONE_UTILS_SOURCES})
target_include_directories(AutomationConsoleBridgeSmoke PRIVATE "${EDITOR_ROOT_PATH}/Inc" "${ENGINE_ROOT_PATH}/Inc")
target_compile_features(AutomationConsoleBridgeSmoke PRIVATE cxx_std_20)
target_compile_definitions(AutomationConsoleBridgeSmoke PRIVATE AILU_BUILD_DLL)
if(MSVC)
    target_compile_options(AutomationConsoleBridgeSmoke PRIVATE /utf-8)
endif()

add_executable(ProcessPipeChild ProcessPipeChild.cpp)
target_compile_definitions(ProcessPipeChild PRIVATE UNICODE _UNICODE)
if(MSVC)
    target_compile_options(ProcessPipeChild PRIVATE /utf-8)
endif()

add_executable(ProcessPipeSmoke ProcessPipeSmoke.cpp)
ailu_configure_test_target(ProcessPipeSmoke)
add_dependencies(ProcessPipeSmoke ProcessPipeChild)
add_custom_command(TARGET ProcessPipeSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ProcessPipeSmoke>"
    VERBATIM)

add_executable(EditorTaskServiceSmoke EditorTaskServiceSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/EditorTaskService.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/TerminalTranscript.cpp")
ailu_configure_test_target(EditorTaskServiceSmoke)
add_dependencies(EditorTaskServiceSmoke ProcessPipeChild)
add_custom_command(TARGET EditorTaskServiceSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:EditorTaskServiceSmoke>"
    VERBATIM)

add_library(AiluPluginSmoke SHARED Plugins/SmokePlugin/SmokePlugin.cpp)
target_include_directories(AiluPluginSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_definitions(AiluPluginSmoke PRIVATE AILU_BUILD_PLUGIN)
set_target_properties(AiluPluginSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>/Plugins/SmokePlugin")
foreach(plugin_config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    string(TOLOWER "${plugin_config}" plugin_config_directory)
    set_target_properties(AiluPluginSmoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_${plugin_config}
        "${AiluBuildPath}/out/test/bin/x64/${plugin_config_directory}/Plugins/SmokePlugin")
endforeach()
add_executable(PluginSmoke PluginSmoke.cpp Src/TestPluginSystem.cpp)
target_link_libraries(PluginSmoke PRIVATE Engine)
target_compile_definitions(PluginSmoke PRIVATE UNICODE _UNICODE)
add_dependencies(PluginSmoke AiluPluginSmoke)
if (MSVC)
    target_compile_options(AiluPluginSmoke PRIVATE /utf-8)
    target_compile_options(PluginSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET PluginSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:PluginSmoke>"
    VERBATIM)

add_library(AiluPluginBadVersion SHARED Plugins/BadVersionPlugin/BadVersionPlugin.cpp)
target_include_directories(AiluPluginBadVersion PRIVATE "${ENGINE_ROOT_PATH}/Inc")
foreach(plugin_config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    string(TOLOWER "${plugin_config}" plugin_config_directory)
    set_target_properties(AiluPluginBadVersion PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${plugin_config}
        "${AiluBuildPath}/out/test/bin/x64/${plugin_config_directory}/Plugins/BadVersionPlugin")
endforeach()
add_dependencies(PluginSmoke AiluPluginBadVersion)

function(ailu_add_lifecycle_probe target_name mode plugin_id)
    add_library(${target_name} SHARED Plugins/LifecycleProbe/LifecycleProbe.cpp)
    target_include_directories(${target_name} PRIVATE "${ENGINE_ROOT_PATH}/Inc")
    target_compile_definitions(${target_name} PRIVATE TEST_PLUGIN_MODE=${mode} TEST_PLUGIN_ID="${plugin_id}")
    foreach(plugin_config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        string(TOLOWER "${plugin_config}" plugin_config_directory)
        set_target_properties(${target_name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${plugin_config}
            "${AiluBuildPath}/out/test/bin/x64/${plugin_config_directory}/Plugins/LifecycleProbe")
    endforeach()
endfunction()
ailu_add_lifecycle_probe(AiluPluginLifecycle 0 com.ailu.test.lifecycle)
ailu_add_lifecycle_probe(AiluPluginSecond 0 com.ailu.test.second)
ailu_add_lifecycle_probe(AiluPluginInvalid 1 com.ailu.test.invalid)
ailu_add_lifecycle_probe(AiluPluginNullCreate 2 com.ailu.test.nullcreate)
ailu_add_lifecycle_probe(AiluPluginLoadFail 3 com.ailu.test.loadfail)
ailu_add_lifecycle_probe(AiluPluginMissingDescriptor 4 com.ailu.test.missingdescriptor)
ailu_add_lifecycle_probe(AiluPluginMissingCreate 5 com.ailu.test.missingcreate)
ailu_add_lifecycle_probe(AiluPluginMissingDestroy 6 com.ailu.test.missingdestroy)
add_executable(PluginManagerSmoke PluginManagerSmoke.cpp)
target_link_libraries(PluginManagerSmoke PRIVATE Engine)
target_compile_definitions(PluginManagerSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(PluginManagerSmoke PRIVATE /utf-8)
endif()
add_dependencies(PluginManagerSmoke AiluDynamicLibraryProbe AiluPluginLifecycle AiluPluginSecond
    AiluPluginInvalid AiluPluginNullCreate AiluPluginLoadFail AiluPluginMissingDescriptor
    AiluPluginMissingCreate AiluPluginMissingDestroy)

add_executable(PluginManifestSmoke PluginManifestSmoke.cpp)
target_link_libraries(PluginManifestSmoke PRIVATE Engine)
target_compile_definitions(PluginManifestSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(PluginManifestSmoke PRIVATE /utf-8)
endif()
add_dependencies(PluginManifestSmoke AiluPluginSmoke AiluPluginSecond AiluPluginBadVersion)

add_executable(PluginRegistrationSmoke PluginRegistrationSmoke.cpp)
target_link_libraries(PluginRegistrationSmoke PRIVATE Engine)
target_compile_definitions(PluginRegistrationSmoke PRIVATE UNICODE _UNICODE)
if (MSVC)
    target_compile_options(PluginRegistrationSmoke PRIVATE /utf-8)
endif()
add_dependencies(PluginRegistrationSmoke AiluPluginLifecycle AiluPluginSecond)

# M1: additive v1 automation side interface + Editor-owned registry lifetime.
add_library(AiluPluginAgentProbe SHARED Plugins/AgentProbePlugin/AgentProbePlugin.cpp)
target_include_directories(AiluPluginAgentProbe PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_definitions(AiluPluginAgentProbe PRIVATE AILU_BUILD_PLUGIN)
foreach(plugin_config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    string(TOLOWER "${plugin_config}" plugin_config_directory)
    set_target_properties(AiluPluginAgentProbe PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${plugin_config}
        "${AiluBuildPath}/out/test/bin/x64/${plugin_config_directory}/Plugins/AgentProbePlugin")
endforeach()
if (MSVC)
    target_compile_options(AiluPluginAgentProbe PRIVATE /utf-8)
endif()

add_executable(PluginAutomationSmoke PluginAutomationSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationTypes.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationJson.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/PluginAutomationHost.cpp")
ailu_configure_test_target(PluginAutomationSmoke)
add_dependencies(PluginAutomationSmoke AiluPluginAgentProbe)
set_target_properties(PluginAutomationSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET PluginAutomationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:PluginAutomationSmoke>"
    VERBATIM)
if (MSVC)
    target_compile_options(PluginAutomationSmoke PRIVATE /utf-8)
endif()
add_test(NAME PluginAutomationSmoke COMMAND PluginAutomationSmoke)

# Standalone reproduction of JobGroup completion/destruction races.
add_executable(JobGroupLifetimeSmoke JobGroupLifetimeSmoke.cpp)
ailu_configure_test_target(JobGroupLifetimeSmoke)
target_link_libraries(JobGroupLifetimeSmoke PRIVATE dbghelp)
add_custom_command(TARGET JobGroupLifetimeSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:JobGroupLifetimeSmoke>"
    VERBATIM)

add_executable(VolumetricFogSmoke VolumetricFogSmoke.cpp)
add_executable(InspectorMultiEditSmoke InspectorMultiEditSmoke.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditorHelpers.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditCommand.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/TransformPropertyCommand.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditorRegistry.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/MultiComponentEditor.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentInspectorFields.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/Physics3DInspectorFields.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ReflectedInspectorFields.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ScriptInspectorFields.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/Collider2DInspectorFields.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/MeshInspectorFields.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditors/TransformComponentEditor.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditors/CameraComponentEditor.cpp)
target_sources(InspectorMultiEditSmoke PRIVATE
    ${CMAKE_SOURCE_DIR}/Editor/Src/Common/Undo.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Common/DeleteEntitiesWithUndo.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditors/LightComponentEditor.cpp
    ${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditors/StaticMeshComponentEditor.cpp
    ${ENGINE_ROOT_PATH}/Src/Scene/TransformSystem.cpp
    ${ENGINE_ROOT_PATH}/Src/Framework/Math/Transform.cpp)
ailu_configure_test_target(InspectorMultiEditSmoke)
add_custom_command(TARGET InspectorMultiEditSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:InspectorMultiEditSmoke>")
ailu_configure_test_target(VolumetricFogSmoke)
add_custom_command(TARGET VolumetricFogSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:VolumetricFogSmoke>"
    VERBATIM)

target_sources(VolumetricFogSmoke PRIVATE ${ENGINE_ROOT_PATH}/Src/Render/ImageCapture/DdsCaptureEncoder.cpp)
target_link_libraries(VolumetricFogSmoke PRIVATE DirectXTex)

add_executable(MotionVectorGpuAcceptance MotionVectorGpuAcceptance.cpp)
add_executable(DescriptorPageGrowthSmoke DescriptorPageGrowthSmoke.cpp
    ${ENGINE_ROOT_PATH}/Src/RHI/DX12/DescriptorManager.cpp)
ailu_configure_test_target(DescriptorPageGrowthSmoke)
target_link_libraries(DescriptorPageGrowthSmoke PRIVATE d3d12)
add_custom_command(TARGET DescriptorPageGrowthSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:DescriptorPageGrowthSmoke>"
    VERBATIM)
ailu_configure_test_target(MotionVectorGpuAcceptance)
target_link_libraries(MotionVectorGpuAcceptance PRIVATE d3d12)
add_custom_command(TARGET MotionVectorGpuAcceptance POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:MotionVectorGpuAcceptance>"
    VERBATIM)

add_executable(TaaGpuAcceptance TaaGpuAcceptance.cpp
    ${ENGINE_ROOT_PATH}/Src/Render/Features/TemporalAA.cpp)
ailu_configure_test_target(TaaGpuAcceptance)
target_link_libraries(TaaGpuAcceptance PRIVATE d3d12)
add_custom_command(TARGET TaaGpuAcceptance POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:TaaGpuAcceptance>"
    VERBATIM)

# Animation logic runs without a graphics runtime; --runtime also checks automatic lifecycle hooks.
add_executable(UIAnimationSmoke UIAnimationSmoke.cpp)
ailu_configure_test_target(UIAnimationSmoke)
add_test(NAME UIAnimationSmoke COMMAND UIAnimationSmoke)
add_custom_command(TARGET UIAnimationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:UIAnimationSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:UIAnimationSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:UIAnimationSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll" "$<TARGET_FILE_DIR:UIAnimationSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:UIAnimationSmoke>"
    VERBATIM)

# UI interaction smoke uses an isolated initialized graphics runtime.
add_executable(UISliderHoverSmoke UISliderHoverSmoke.cpp)
ailu_configure_test_target(UISliderHoverSmoke)
add_custom_command(TARGET UISliderHoverSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:UISliderHoverSmoke>"
    VERBATIM)

# Game HUD runtime: WidgetAsset instances, scene ownership and the game output composite.
add_executable(GameUIRuntimeSmoke GameUIRuntimeSmoke.cpp)
ailu_configure_test_target(GameUIRuntimeSmoke)
add_custom_command(TARGET GameUIRuntimeSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GameUIRuntimeSmoke>"
    VERBATIM)

# Game UI M3: UIScaler presets, DPI invariance, Editor/Player viewport routing, blocking shield, keyboard & gamepad nav.
add_executable(GameUIInputScalingSmoke GameUIInputScalingSmoke.cpp)
ailu_configure_test_target(GameUIInputScalingSmoke)
add_custom_command(TARGET GameUIInputScalingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GameUIInputScalingSmoke>"
    VERBATIM)

# Game UI M4: cooked manifest_v1 runtime, 500x3 stress loops, popup focus order, error diagnostics, perf baseline.
add_executable(GameUIM4AcceptanceSmoke GameUIM4AcceptanceSmoke.cpp)
ailu_configure_test_target(GameUIM4AcceptanceSmoke)
add_custom_command(TARGET GameUIM4AcceptanceSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GameUIM4AcceptanceSmoke>"
    VERBATIM)

# Editor progress state tests require no window, renderer or initialized runtime.
add_executable(EditorProgressSmoke EditorProgressSmoke.cpp "${CMAKE_SOURCE_DIR}/Editor/Src/Common/EditorProgressService.cpp")
ailu_configure_test_target(EditorProgressSmoke)
set_target_properties(EditorProgressSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME EditorProgressSmoke COMMAND EditorProgressSmoke)
add_custom_command(TARGET EditorProgressSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:EditorProgressSmoke>"
    VERBATIM)

add_executable(AssetImportQueueSmoke AssetImportQueueSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditorHelpers.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Widgets/AssetImportController.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/EditorProgressService.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/EditorPopup.cpp")
ailu_configure_test_target(AssetImportQueueSmoke)
add_custom_command(TARGET AssetImportQueueSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetImportQueueSmoke>"
    VERBATIM)

add_executable(BlenderLinkControlSmoke EXCLUDE_FROM_ALL BlenderLinkControlSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Plugins/BlenderLiveLink/Src/LiveLinkControl.cpp")
ailu_configure_test_target(BlenderLinkControlSmoke)
target_include_directories(BlenderLinkControlSmoke PRIVATE
    "${CMAKE_SOURCE_DIR}/Plugins/BlenderLiveLink/Inc" "${ENGINE_ROOT_PATH}/Ext/rapidjson/inc")
set_target_properties(BlenderLinkControlSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET BlenderLinkControlSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:BlenderLinkControlSmoke>"
    VERBATIM)
add_test(NAME BlenderLinkControlSmoke COMMAND BlenderLinkControlSmoke)

add_executable(BlenderMeshCacheSmoke BlenderMeshCacheSmoke.cpp)
ailu_configure_test_target(BlenderMeshCacheSmoke)
add_custom_command(TARGET BlenderMeshCacheSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:BlenderMeshCacheSmoke>"
    VERBATIM)

add_executable(BlenderLiveLinkReuseSmoke EXCLUDE_FROM_ALL BlenderLiveLinkReuseSmoke.cpp)
add_executable(BlenderMeshIngestSmoke EXCLUDE_FROM_ALL BlenderMeshIngestSmoke.cpp)
ailu_configure_test_target(BlenderMeshIngestSmoke)
add_custom_command(TARGET BlenderMeshIngestSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:BlenderMeshIngestSmoke>"
    VERBATIM)

ailu_configure_test_target(BlenderLiveLinkReuseSmoke)
target_include_directories(BlenderLiveLinkReuseSmoke PRIVATE "${ENGINE_ROOT_PATH}/Ext/rapidjson/inc")
target_link_libraries(BlenderLiveLinkReuseSmoke PRIVATE advapi32)
set_target_properties(BlenderLiveLinkReuseSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET BlenderLiveLinkReuseSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:BlenderLiveLinkReuseSmoke>"
    VERBATIM)

add_executable(BlenderMaterialIndexSmoke BlenderMaterialIndexSmoke.cpp)
target_compile_features(BlenderMaterialIndexSmoke PRIVATE cxx_std_20)
set_target_properties(BlenderMaterialIndexSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if (MSVC)
    target_compile_options(BlenderMaterialIndexSmoke PRIVATE /utf-8)
    # This isolated CPU fault test must not fail inside MSVC's noexcept Debug iterator-proxy constructors.
    # It does not link Engine; production targets retain their ordinary Debug STL configuration.
    target_compile_definitions(BlenderMaterialIndexSmoke PRIVATE _ITERATOR_DEBUG_LEVEL=0)
endif()
add_test(NAME BlenderMaterialIndexSmoke COMMAND BlenderMaterialIndexSmoke)

add_executable(BlenderPersistenceSmoke BlenderPersistenceSmoke.cpp)
ailu_configure_test_target(BlenderPersistenceSmoke)
add_custom_command(TARGET BlenderPersistenceSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:BlenderPersistenceSmoke>"
    VERBATIM)

add_executable(BlenderCameraSmoke BlenderCameraSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/Transform.cpp"
    "${EDITOR_ROOT_PATH}/Src/Common/CameraControllers.cpp")
ailu_configure_test_target(BlenderCameraSmoke)
add_custom_command(TARGET BlenderCameraSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:BlenderCameraSmoke>"
    VERBATIM)

add_executable(StreamlineDx12BridgeSmoke StreamlineDx12BridgeSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/RHI/DX12/D3DGPUTimer.cpp"
    "${ENGINE_ROOT_PATH}/Src/RHI/DX12/StreamlineDx12Bridge.cpp"
    "${ENGINE_ROOT_PATH}/Src/RHI/DX12/StreamlineRuntime.cpp")
ailu_configure_test_target(StreamlineDx12BridgeSmoke)
target_compile_definitions(StreamlineDx12BridgeSmoke PRIVATE AILU_WITH_STREAMLINE=0)
target_link_libraries(StreamlineDx12BridgeSmoke PRIVATE d3d12 dxgi)
add_custom_command(TARGET StreamlineDx12BridgeSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:StreamlineDx12BridgeSmoke>"
    VERBATIM)

add_executable(D3DDepthStencilSmoke D3DDepthStencilSmoke.cpp "${ENGINE_ROOT_PATH}/Src/Render/PipelineState.cpp")

add_executable(RhiPipelineLegacySmoke RhiPipelineLegacySmoke.cpp "${ENGINE_ROOT_PATH}/Src/Render/PipelineState.cpp")
ailu_configure_test_target(RhiPipelineLegacySmoke)
add_test(NAME RhiPipelineLegacySmoke COMMAND RhiPipelineLegacySmoke)

add_executable(PathTracingDenoiserSmoke PathTracingDenoiserSmoke.cpp)
add_executable(OidnGpuRenderGraphSmoke OidnGpuRenderGraphSmoke.cpp)
ailu_configure_test_target(OidnGpuRenderGraphSmoke)
target_link_libraries(OidnGpuRenderGraphSmoke PRIVATE d3d12 dxgi)
add_custom_command(TARGET OidnGpuRenderGraphSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:OidnGpuRenderGraphSmoke>"
    VERBATIM)
ailu_configure_test_target(PathTracingDenoiserSmoke)
add_custom_command(TARGET PathTracingDenoiserSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:PathTracingDenoiserSmoke>"
    VERBATIM)
target_include_directories(D3DDepthStencilSmoke PRIVATE "${ENGINE_ROOT_PATH}/Src")
ailu_configure_test_target(D3DDepthStencilSmoke)
add_custom_command(TARGET D3DDepthStencilSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:D3DDepthStencilSmoke>"
    VERBATIM)

add_executable(ObjectBoxBumpSmoke ObjectBoxBumpSmoke.cpp)
target_include_directories(ObjectBoxBumpSmoke PRIVATE "${ENGINE_ROOT_PATH}")
target_link_libraries(ObjectBoxBumpSmoke PRIVATE d3d12 dxgi)
if(MSVC)
    target_compile_options(ObjectBoxBumpSmoke PRIVATE /utf-8)
endif()

add_executable(PngCaptureEncoderSmoke EXCLUDE_FROM_ALL PngCaptureEncoderSmoke.cpp)
target_compile_features(PngCaptureEncoderSmoke PRIVATE cxx_std_20)
target_include_directories(PngCaptureEncoderSmoke PRIVATE "${ENGINE_ROOT_PATH}" "${ENGINE_ROOT_PATH}/Inc")
target_compile_definitions(PngCaptureEncoderSmoke PRIVATE NOMINMAX UNICODE _UNICODE)
target_link_libraries(PngCaptureEncoderSmoke PRIVATE Engine)
add_custom_command(TARGET PngCaptureEncoderSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:PngCaptureEncoderSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:PngCaptureEncoderSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:PngCaptureEncoderSmoke>"
    VERBATIM)
if(MSVC)
    target_compile_options(PngCaptureEncoderSmoke PRIVATE /utf-8)
endif()

add_executable(SamplerSmoke SamplerSmoke.cpp)
ailu_configure_test_target(SamplerSmoke)
add_custom_command(TARGET SamplerSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:SamplerSmoke>"
    VERBATIM)
add_custom_command(TARGET SamplerSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll" "$<TARGET_FILE_DIR:SamplerSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:SamplerSmoke>"
    VERBATIM)
add_executable(SunVisibilityGpuSmoke EXCLUDE_FROM_ALL SunVisibilityGpuSmoke.cpp)
ailu_configure_test_target(SunVisibilityGpuSmoke)
add_custom_command(TARGET SunVisibilityGpuSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:SunVisibilityGpuSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll" "$<TARGET_FILE_DIR:SunVisibilityGpuSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:SunVisibilityGpuSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:SunVisibilityGpuSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll" "$<TARGET_FILE_DIR:SunVisibilityGpuSmoke>"
    VERBATIM)
add_executable(ToneMappingSmoke ToneMappingSmoke.cpp)
ailu_configure_test_target(ToneMappingSmoke)
target_compile_definitions(ToneMappingSmoke PRIVATE AILU_REPO_ROOT="${CMAKE_SOURCE_DIR}")
set(tone_mapping_fbxsdk_directory "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64")
add_custom_command(TARGET ToneMappingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ToneMappingSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${tone_mapping_fbxsdk_directory}/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:ToneMappingSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:ToneMappingSmoke>"
    VERBATIM)

add_executable(GfxCommandLifetimeSmoke GfxCommandLifetimeSmoke.cpp)
ailu_configure_test_target(GfxCommandLifetimeSmoke)
add_test(NAME GfxCommandLifetimeSmoke COMMAND GfxCommandLifetimeSmoke)
add_custom_command(TARGET GfxCommandLifetimeSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GfxCommandLifetimeSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:GfxCommandLifetimeSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:GfxCommandLifetimeSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll" "$<TARGET_FILE_DIR:GfxCommandLifetimeSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:GfxCommandLifetimeSmoke>"
    VERBATIM)

add_executable(GpuCommandWorkerSmoke GpuCommandWorkerSmoke.cpp)
ailu_configure_test_target(GpuCommandWorkerSmoke)
add_test(NAME GpuCommandWorkerSmoke COMMAND GpuCommandWorkerSmoke)
add_custom_command(TARGET GpuCommandWorkerSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GpuCommandWorkerSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:GpuCommandWorkerSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:GpuCommandWorkerSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll" "$<TARGET_FILE_DIR:GpuCommandWorkerSmoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:GpuCommandWorkerSmoke>"
    VERBATIM)

add_executable(RhiPipelineTypesSmoke RhiPipelineTypesSmoke.cpp
    ${ENGINE_ROOT_PATH}/Src/RHI/Types/Binding.cpp
    ${ENGINE_ROOT_PATH}/Src/RHI/Types/FormatInfo.cpp
    ${ENGINE_ROOT_PATH}/Src/RHI/Types/PipelineDesc.cpp)
add_executable(RhiCommandTypesSmoke RhiCommandTypesSmoke.cpp ${ENGINE_ROOT_PATH}/Src/RHI/Types/FormatInfo.cpp)
target_include_directories(RhiCommandTypesSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_definitions(RhiCommandTypesSmoke PRIVATE AILU_BUILD_DLL)
target_compile_features(RhiCommandTypesSmoke PRIVATE cxx_std_20)
set_target_properties(RhiCommandTypesSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME RhiCommandTypesSmoke COMMAND RhiCommandTypesSmoke)
add_executable(RhiStateMappingSmoke RhiStateMappingSmoke.cpp)
ailu_configure_test_target(RhiStateMappingSmoke)
add_test(NAME RhiStateMappingSmoke COMMAND RhiStateMappingSmoke)
add_executable(RhiCommandSyncNativeSmoke RhiCommandSyncNativeSmoke.cpp)
ailu_configure_test_target(RhiCommandSyncNativeSmoke)
target_compile_features(RhiCommandSyncNativeSmoke PRIVATE cxx_std_20)
target_link_libraries(RhiCommandSyncNativeSmoke PRIVATE d3d12 dxgi d3dcompiler)
set_target_properties(RhiCommandSyncNativeSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(RhiCommandTypesSmoke PRIVATE /utf-8)
    target_compile_options(RhiCommandSyncNativeSmoke PRIVATE /utf-8)
endif()
target_include_directories(RhiPipelineTypesSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_definitions(RhiPipelineTypesSmoke PRIVATE AILU_BUILD_DLL)
target_compile_features(RhiPipelineTypesSmoke PRIVATE cxx_std_20)
set_target_properties(RhiPipelineTypesSmoke PROPERTIES EXCLUDE_FROM_ALL TRUE
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME RhiPipelineTypesSmoke COMMAND RhiPipelineTypesSmoke)
if(MSVC)
    target_compile_options(RhiPipelineTypesSmoke PRIVATE /utf-8)
endif()

add_executable(RhiPipelineNativeSmoke EXCLUDE_FROM_ALL RhiPipelineNativeSmoke.cpp)
ailu_configure_test_target(RhiPipelineNativeSmoke)
target_link_libraries(RhiPipelineNativeSmoke PRIVATE d3d12 dxgi d3dcompiler)

add_executable(RhiBindingTypesSmoke RhiBindingTypesSmoke.cpp ${ENGINE_ROOT_PATH}/Src/RHI/Types/Binding.cpp)
target_include_directories(RhiBindingTypesSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_definitions(RhiBindingTypesSmoke PRIVATE AILU_BUILD_DLL)
set_target_properties(RhiBindingTypesSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME RhiBindingTypesSmoke COMMAND RhiBindingTypesSmoke)
if(MSVC)
    target_compile_options(RhiBindingTypesSmoke PRIVATE /utf-8)
endif()

add_executable(RhiViewTypesSmoke RhiViewTypesSmoke.cpp ${ENGINE_ROOT_PATH}/Src/RHI/Types/FormatInfo.cpp)
target_include_directories(RhiViewTypesSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_definitions(RhiViewTypesSmoke PRIVATE AILU_BUILD_DLL)
set_target_properties(RhiViewTypesSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME RhiViewTypesSmoke COMMAND RhiViewTypesSmoke)
add_executable(RhiViewDx12Smoke RhiViewDx12Smoke.cpp)
ailu_configure_test_target(RhiViewDx12Smoke)
target_link_libraries(RhiViewDx12Smoke PRIVATE d3d12 dxgi d3dcompiler)
if(MSVC)
    target_compile_options(RhiViewTypesSmoke PRIVATE /utf-8)
endif()

add_executable(RhiBufferTypesSmoke RhiBufferTypesSmoke.cpp)
target_include_directories(RhiBufferTypesSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
set_target_properties(RhiBufferTypesSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME RhiBufferTypesSmoke COMMAND RhiBufferTypesSmoke)
add_executable(RhiBufferDx12Smoke RhiBufferDx12Smoke.cpp)
ailu_configure_test_target(RhiBufferDx12Smoke)
target_link_libraries(RhiBufferDx12Smoke PRIVATE d3d12 dxgi d3dcompiler)
add_executable(RhiBufferLegacySmoke RhiBufferLegacySmoke.cpp)
ailu_configure_test_target(RhiBufferLegacySmoke)
add_test(NAME RhiBufferLegacySmoke COMMAND RhiBufferLegacySmoke)
if(MSVC)
    target_compile_options(RhiBufferTypesSmoke PRIVATE /utf-8)
endif()

add_executable(RhiTextureTypesSmoke RhiTextureTypesSmoke.cpp ${ENGINE_ROOT_PATH}/Src/RHI/Types/FormatInfo.cpp)
target_include_directories(RhiTextureTypesSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_definitions(RhiTextureTypesSmoke PRIVATE AILU_BUILD_DLL)
set_target_properties(RhiTextureTypesSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME RhiTextureTypesSmoke COMMAND RhiTextureTypesSmoke)

add_executable(RhiTextureDx12Smoke RhiTextureDx12Smoke.cpp)
ailu_configure_test_target(RhiTextureDx12Smoke)
target_link_libraries(RhiTextureDx12Smoke PRIVATE d3d12 dxgi)
add_executable(RhiTextureCreationLifetimeSmoke RhiTextureCreationLifetimeSmoke.cpp)
ailu_configure_test_target(RhiTextureCreationLifetimeSmoke)
target_link_libraries(RhiTextureCreationLifetimeSmoke PRIVATE d3d12 dxgi)
if(MSVC)
    target_compile_options(RhiTextureTypesSmoke PRIVATE /utf-8)
endif()

add_executable(RhiSamplerTypesSmoke RhiSamplerTypesSmoke.cpp)
target_include_directories(RhiSamplerTypesSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
set_target_properties(RhiSamplerTypesSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME RhiSamplerTypesSmoke COMMAND RhiSamplerTypesSmoke)

add_executable(RhiSamplerDx12Smoke RhiSamplerDx12Smoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/RHI/DX12/D3DDebugMessageCapture.cpp")
target_include_directories(RhiSamplerDx12Smoke PRIVATE "${ENGINE_ROOT_PATH}/Inc" "${ENGINE_ROOT_PATH}/Ext")
target_compile_definitions(RhiSamplerDx12Smoke PRIVATE AILU_BUILD_DLL)
target_link_libraries(RhiSamplerDx12Smoke PRIVATE d3d12 dxgi d3dcompiler)
set_target_properties(RhiSamplerDx12Smoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(RhiSamplerTypesSmoke PRIVATE /utf-8)
    target_compile_options(RhiSamplerDx12Smoke PRIVATE /utf-8)
endif()

add_executable(RhiFormatTypesSmoke RhiFormatTypesSmoke.cpp ${ENGINE_ROOT_PATH}/Src/RHI/Types/FormatInfo.cpp)
target_include_directories(RhiFormatTypesSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_definitions(RhiFormatTypesSmoke PRIVATE AILU_BUILD_DLL)
set_target_properties(RhiFormatTypesSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME RhiFormatTypesSmoke COMMAND RhiFormatTypesSmoke)

add_executable(RhiLegacyFormatSmoke RhiLegacyFormatSmoke.cpp)
ailu_configure_test_target(RhiLegacyFormatSmoke)
add_test(NAME RhiLegacyFormatSmoke COMMAND RhiLegacyFormatSmoke)

add_executable(RhiFormatDx12Smoke RhiFormatDx12Smoke.cpp)
ailu_configure_test_target(RhiFormatDx12Smoke)
target_link_libraries(RhiFormatDx12Smoke PRIVATE d3d12 dxgi)
foreach(format_test RhiLegacyFormatSmoke RhiFormatDx12Smoke RhiTextureDx12Smoke RhiBufferDx12Smoke RhiBufferLegacySmoke RhiViewDx12Smoke
                    RhiPipelineNativeSmoke)
    add_custom_command(TARGET ${format_test} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${format_test}>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
            "$<TARGET_FILE_DIR:${format_test}>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:${format_test}>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:${format_test}>"
        VERBATIM)
endforeach()

add_executable(RhiValidation RhiValidation.cpp
    ${ENGINE_ROOT_PATH}/Src/Render/RenderGraph/RenderGraphTextureDebugger.cpp
    ${ENGINE_ROOT_PATH}/Src/RHI/DX12/D3DResourceStateTracker.cpp
    ${ENGINE_ROOT_PATH}/Src/RHI/DX12/D3DQueueResourceStateTracker.cpp
    ${ENGINE_ROOT_PATH}/Src/RHI/DX12/DescriptorManager.cpp)
ailu_configure_test_target(RhiValidation)
if(MSVC)
    target_compile_options(RhiValidation PRIVATE /bigobj)
endif()
target_compile_definitions(RhiValidation PRIVATE AILU_RHI_VALIDATE_IMGUI=$<BOOL:${AILU_WITH_IMGUI}>)
target_link_libraries(RhiValidation PRIVATE d3d12 d3dcompiler dxgi psapi)
set_target_properties(RhiValidation PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET RhiValidation POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/RhiValidation.hlsl" "${CMAKE_CURRENT_SOURCE_DIR}/RhiDescriptorBaseline.hlsl" "$<TARGET_FILE_DIR:RhiValidation>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:RhiValidation>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/fbxsdk/lib/vs2019/x64/$<IF:$<CONFIG:Debug>,debug,release>/libfbxsdk.dll"
        "$<TARGET_FILE_DIR:RhiValidation>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxcompiler.dll" "$<TARGET_FILE_DIR:RhiValidation>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${AILU_EXT_PACKAGES_DIR}/dxc/bin/x64/dxil.dll" "$<TARGET_FILE_DIR:RhiValidation>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ENGINE_ROOT_PATH}/Ext/pix/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:RhiValidation>"
    VERBATIM)

add_executable(PlayerBootstrapSmoke PlayerBootstrapSmoke.cpp)
ailu_configure_test_target(PlayerBootstrapSmoke)
add_custom_command(TARGET PlayerBootstrapSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:PlayerBootstrapSmoke>"
    VERBATIM)

add_executable(BuildCliSmoke BuildCliSmoke.cpp)
ailu_configure_test_target(BuildCliSmoke)
target_compile_definitions(BuildCliSmoke PRIVATE AILU_BUILD_ARTIFACT_ROOT="${AiluBuildPath}")

add_executable(BuildAssetGraphSmoke BuildAssetGraphSmoke.cpp)
ailu_configure_test_target(BuildAssetGraphSmoke)
target_link_libraries(BuildAssetGraphSmoke PRIVATE Engine)

add_executable(ShaderPackageGpuAcceptance ShaderPackageGpuAcceptance.cpp ${CMAKE_SOURCE_DIR}/Player/Src/PlayerApp.cpp)
ailu_configure_test_target(ShaderPackageGpuAcceptance)
target_include_directories(ShaderPackageGpuAcceptance PRIVATE ${CMAKE_SOURCE_DIR}/Player/Inc ${ENGINE_ROOT_PATH}/Ext/rapidjson/inc)
target_link_libraries(ShaderPackageGpuAcceptance PRIVATE Engine)

add_executable(RayTraceGIPsoCacheGpuAcceptance RayTraceGIPsoCacheGpuAcceptance.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/ShaderArtifact.cpp")
ailu_configure_test_target(RayTraceGIPsoCacheGpuAcceptance)
target_link_libraries(RayTraceGIPsoCacheGpuAcceptance PRIVATE Engine d3d12 dxgi)

add_executable(ShaderCookSmoke ShaderCookSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/RHI/DX12/D3DShaderCompiler.cpp"
    "${ENGINE_ROOT_PATH}/Src/RHI/DX12/DxcCompilerContext.cpp")
add_executable(RhiHistoricalShaderSmoke EXCLUDE_FROM_ALL RhiHistoricalShaderSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/ShaderArtifact.cpp")
ailu_configure_test_target(RhiHistoricalShaderSmoke)
target_link_libraries(RhiHistoricalShaderSmoke PRIVATE Engine)

ailu_configure_test_target(ShaderCookSmoke)
target_link_libraries(ShaderCookSmoke PRIVATE Engine
    "${AILU_EXT_PACKAGES_DIR}/dxc/lib/x64/dxcompiler.lib" d3dcompiler dxguid)
add_custom_command(TARGET ShaderCookSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ShaderCookSmoke>")

add_executable(LightTransportCompileProbe LightTransportCompileProbe.cpp)
ailu_configure_test_target(LightTransportCompileProbe)
target_include_directories(LightTransportCompileProbe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(LightTransportCompileProbe PRIVATE
    AILU_LIGHT_TRANSPORT_PROBE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/LightTransportProbe"
    AILU_LIGHT_TRANSPORT_SHARED_SOURCE_DIR="${ENGINE_ROOT_PATH}/Res/Shaders/hlsl/light_transport")
target_link_libraries(LightTransportCompileProbe PRIVATE Engine d3d12 dxgi)
add_custom_command(TARGET LightTransportCompileProbe POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LightTransportCompileProbe>"
    VERBATIM)

add_executable(LightTransportMathSmoke LightTransportMathSmoke.cpp)
target_include_directories(LightTransportMathSmoke PRIVATE "${ENGINE_ROOT_PATH}/Res/Shaders/hlsl")
target_link_libraries(LightTransportMathSmoke PRIVATE Ailu::Math)
set_target_properties(LightTransportMathSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME LightTransportMathSmoke COMMAND LightTransportMathSmoke)

add_executable(LightTransportMaterialSmoke LightTransportMaterialSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/PathIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/IrradianceIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTransportSceneAccess.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTraceScene.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/BVHBuilder.cpp")
target_compile_definitions(LightTransportMaterialSmoke PRIVATE AILU_BUILD_DLL)
target_link_libraries(LightTransportMaterialSmoke PRIVATE Ailu::Math)
set_target_properties(LightTransportMaterialSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME LightTransportMaterialSmoke COMMAND LightTransportMaterialSmoke)

add_executable(LightTransportLightingSmoke LightTransportLightingSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/PathIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/IrradianceIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTransportSceneAccess.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTraceScene.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/BVHBuilder.cpp")
target_compile_definitions(LightTransportLightingSmoke PRIVATE AILU_BUILD_DLL)
target_link_libraries(LightTransportLightingSmoke PRIVATE Ailu::Math)
set_target_properties(LightTransportLightingSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME LightTransportLightingSmoke COMMAND LightTransportLightingSmoke)

add_executable(LightTransportDielectricSmoke LightTransportDielectricSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/PathIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/IrradianceIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTransportSceneAccess.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTraceScene.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/BVHBuilder.cpp")
target_compile_definitions(LightTransportDielectricSmoke PRIVATE AILU_BUILD_DLL)
target_link_libraries(LightTransportDielectricSmoke PRIVATE Ailu::Math)
set_target_properties(LightTransportDielectricSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME LightTransportDielectricSmoke COMMAND LightTransportDielectricSmoke)

add_executable(LightTransportStandardPathGpuSmoke LightTransportStandardPathGpuSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/PathIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/IrradianceIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTransportSceneAccess.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTraceScene.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/BVHBuilder.cpp")
target_compile_definitions(LightTransportStandardPathGpuSmoke PRIVATE AILU_BUILD_DLL)
target_include_directories(LightTransportStandardPathGpuSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_link_libraries(LightTransportStandardPathGpuSmoke PRIVATE Ailu::Math d3d12 dxgi dxguid)
set_target_properties(LightTransportStandardPathGpuSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(LightTransportStandardPathGpuSmoke PRIVATE /utf-8)
endif()

add_executable(LightTransportDielectricGpuSmoke LightTransportDielectricGpuSmoke.cpp)
target_include_directories(LightTransportDielectricGpuSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_link_libraries(LightTransportDielectricGpuSmoke PRIVATE Ailu::Math d3d12 dxgi dxguid)
set_target_properties(LightTransportDielectricGpuSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(LightTransportDielectricSmoke PRIVATE /utf-8)
    target_compile_options(LightTransportDielectricGpuSmoke PRIVATE /utf-8)
endif()

add_executable(LightTransportLightingGpuSmoke LightTransportLightingGpuSmoke.cpp)
target_include_directories(LightTransportLightingGpuSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_link_libraries(LightTransportLightingGpuSmoke PRIVATE Ailu::Math d3d12 dxgi dxguid)
set_target_properties(LightTransportLightingGpuSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(LightTransportLightingSmoke PRIVATE /utf-8)
    target_compile_options(LightTransportLightingGpuSmoke PRIVATE /utf-8)
endif()

add_executable(LightTransportTextureSnapshotSmoke LightTransportTextureSnapshotSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/PipelineState.cpp"
    "${ENGINE_ROOT_PATH}/Src/Scene/TransformSystem.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/Transform.cpp")
ailu_configure_test_target(LightTransportTextureSnapshotSmoke)
target_link_libraries(LightTransportTextureSnapshotSmoke PRIVATE Engine DirectXTex)
add_custom_command(TARGET LightTransportTextureSnapshotSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LightTransportTextureSnapshotSmoke>"
    VERBATIM)

add_executable(LightTransportStandardSurfaceSceneSmoke LightTransportStandardSurfaceSceneSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/PipelineState.cpp"
    "${ENGINE_ROOT_PATH}/Src/Scene/TransformSystem.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/Transform.cpp")
ailu_configure_test_target(LightTransportStandardSurfaceSceneSmoke)
target_link_libraries(LightTransportStandardSurfaceSceneSmoke PRIVATE Engine)
add_custom_command(TARGET LightTransportStandardSurfaceSceneSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LightTransportStandardSurfaceSceneSmoke>"
    VERBATIM)

add_executable(LightTransportMaterialGpuSmoke LightTransportMaterialGpuSmoke.cpp)
ailu_configure_test_target(LightTransportMaterialGpuSmoke)
target_include_directories(LightTransportMaterialGpuSmoke PRIVATE "${ENGINE_ROOT_PATH}")
target_link_libraries(LightTransportMaterialGpuSmoke PRIVATE Ailu::Math d3d12 dxgi d3dcompiler)

add_executable(LightTransportSceneSmoke LightTransportSceneSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTraceScene.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/BVHBuilder.cpp")
target_compile_definitions(LightTransportSceneSmoke PRIVATE AILU_BUILD_DLL)
target_link_libraries(LightTransportSceneSmoke PRIVATE Ailu::Math)
set_target_properties(LightTransportSceneSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME LightTransportSceneSmoke COMMAND LightTransportSceneSmoke)

add_executable(LightTransportIrradianceSmoke LightTransportIrradianceSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/IrradianceIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTransportSceneAccess.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTraceScene.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/BVHBuilder.cpp")
target_compile_definitions(LightTransportIrradianceSmoke PRIVATE AILU_BUILD_DLL)
target_include_directories(LightTransportIrradianceSmoke PRIVATE "${ENGINE_ROOT_PATH}")
target_link_libraries(LightTransportIrradianceSmoke PRIVATE Ailu::Math)
set_target_properties(LightTransportIrradianceSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(LightTransportIrradianceSmoke PRIVATE /utf-8)
endif()
add_test(NAME LightTransportIrradianceSmoke COMMAND LightTransportIrradianceSmoke)

add_executable(LightTransportSurfelReferenceSmoke LightTransportSurfelReferenceSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/SurfelReferenceFill.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/IrradianceIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTransportSceneAccess.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTraceScene.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/BVHBuilder.cpp")
target_compile_definitions(LightTransportSurfelReferenceSmoke PRIVATE AILU_BUILD_DLL)
target_include_directories(LightTransportSurfelReferenceSmoke PRIVATE "${ENGINE_ROOT_PATH}")
target_link_libraries(LightTransportSurfelReferenceSmoke PRIVATE Ailu::Math)
if(MSVC)
    target_compile_options(LightTransportSurfelReferenceSmoke PRIVATE /utf-8)
endif()
set_target_properties(LightTransportSurfelReferenceSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME LightTransportSurfelReferenceSmoke COMMAND LightTransportSurfelReferenceSmoke)

add_executable(LightTransportCpuJobsSmoke LightTransportCpuJobsSmoke.cpp)
ailu_configure_test_target(LightTransportCpuJobsSmoke)
target_link_libraries(LightTransportCpuJobsSmoke PRIVATE Engine)
add_custom_command(TARGET LightTransportCpuJobsSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LightTransportCpuJobsSmoke>"
    VERBATIM)
add_test(NAME LightTransportCpuJobsSmoke COMMAND LightTransportCpuJobsSmoke)

add_executable(LightTransportSurfelReferenceSceneSmoke LightTransportSurfelReferenceSceneSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/PipelineState.cpp"
    "${ENGINE_ROOT_PATH}/Src/Scene/TransformSystem.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/Transform.cpp")
ailu_configure_test_target(LightTransportSurfelReferenceSceneSmoke)
target_link_libraries(LightTransportSurfelReferenceSceneSmoke PRIVATE Engine)
add_custom_command(TARGET LightTransportSurfelReferenceSceneSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LightTransportSurfelReferenceSceneSmoke>"
    VERBATIM)

add_executable(LightTransportSceneAdapterSmoke LightTransportSceneAdapterSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/PipelineState.cpp"
    "${ENGINE_ROOT_PATH}/Src/Scene/TransformSystem.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/Transform.cpp")
ailu_configure_test_target(LightTransportSceneAdapterSmoke)
target_link_libraries(LightTransportSceneAdapterSmoke PRIVATE Engine)
add_custom_command(TARGET LightTransportSceneAdapterSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LightTransportSceneAdapterSmoke>"
    VERBATIM)

add_executable(LightTransportMathGpuSmoke LightTransportMathGpuSmoke.cpp "${ENGINE_ROOT_PATH}/Src/Render/ShaderArtifact.cpp")
ailu_configure_test_target(LightTransportMathGpuSmoke)
target_compile_definitions(LightTransportMathGpuSmoke PRIVATE
    AILU_LIGHT_TRANSPORT_SHARED_SOURCE_DIR="${ENGINE_ROOT_PATH}/Res/Shaders/hlsl/light_transport")
target_link_libraries(LightTransportMathGpuSmoke PRIVATE Engine d3d12 dxgi)
add_custom_command(TARGET LightTransportMathGpuSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LightTransportMathGpuSmoke>"
    VERBATIM)

add_executable(LightTransportPathStateSmoke LightTransportPathStateSmoke.cpp)
target_include_directories(LightTransportPathStateSmoke PRIVATE "${ENGINE_ROOT_PATH}")
target_link_libraries(LightTransportPathStateSmoke PRIVATE Ailu::Math)
set_target_properties(LightTransportPathStateSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME LightTransportPathStateSmoke COMMAND LightTransportPathStateSmoke)

add_executable(LightTransportPathSmoke LightTransportPathSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/PathIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/IrradianceIntegrator.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTransportSceneAccess.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/LightTransport/CpuTraceScene.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/BVHBuilder.cpp")
target_compile_definitions(LightTransportPathSmoke PRIVATE AILU_BUILD_DLL)
target_include_directories(LightTransportPathSmoke PRIVATE "${ENGINE_ROOT_PATH}")
target_link_libraries(LightTransportPathSmoke PRIVATE Ailu::Math)
set_target_properties(LightTransportPathSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
if(MSVC)
    target_compile_options(LightTransportPathSmoke PRIVATE /utf-8)
endif()
add_test(NAME LightTransportPathSmoke COMMAND LightTransportPathSmoke)

add_executable(LightTransportPathGpuSmoke LightTransportPathGpuSmoke.cpp
    "${ENGINE_ROOT_PATH}/Src/Render/ShaderArtifact.cpp")
ailu_configure_test_target(LightTransportPathGpuSmoke)
target_link_libraries(LightTransportPathGpuSmoke PRIVATE Engine d3d12 dxgi)
add_custom_command(TARGET LightTransportPathGpuSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LightTransportPathGpuSmoke>"
    VERBATIM)

add_executable(LightTransportProductionGpuAcceptance EXCLUDE_FROM_ALL LightTransportProductionGpuAcceptance.cpp)
ailu_configure_test_target(LightTransportProductionGpuAcceptance)
target_link_libraries(LightTransportProductionGpuAcceptance PRIVATE d3d12)
add_custom_command(TARGET LightTransportProductionGpuAcceptance POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:LightTransportProductionGpuAcceptance>"
    VERBATIM)

# Exercise the optional dynamic CUDA runtime on captured transport inputs without changing the Engine's OFF/ON configuration.
add_executable(LightTransportOidnGpuAcceptance EXCLUDE_FROM_ALL LightTransportOidnGpuAcceptance.cpp
    "${ENGINE_ROOT_PATH}/Src/RHI/DX12/OidnGpuInteropD3D12.cpp")
target_include_directories(LightTransportOidnGpuAcceptance PRIVATE "${ENGINE_ROOT_PATH}/Src" "${ENGINE_ROOT_PATH}/Ext/DirectXTex/DirectXTex")
target_compile_definitions(LightTransportOidnGpuAcceptance PRIVATE AILU_WITH_OIDN_GPU=1)
target_link_libraries(LightTransportOidnGpuAcceptance PRIVATE DirectXTex d3d12 dxgi dxguid ole32 windowscodecs)
set_target_properties(LightTransportOidnGpuAcceptance PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")

add_executable(PackageBuilderSmoke PackageBuilderSmoke.cpp)
ailu_configure_test_target(PackageBuilderSmoke)
target_link_libraries(PackageBuilderSmoke PRIVATE Engine)
add_executable(RuntimeSuiteSmoke EXCLUDE_FROM_ALL RuntimeSuiteSmoke.cpp)
ailu_configure_test_target(RuntimeSuiteSmoke)
add_executable(PackageVerificationSmoke EXCLUDE_FROM_ALL PackageVerificationSmoke.cpp
    "${EDITOR_ROOT_PATH}/Src/BuildPipeline/BuildVerification.cpp")
ailu_configure_test_target(PackageVerificationSmoke)
add_custom_command(TARGET PackageVerificationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:PackageVerificationSmoke>"
    VERBATIM)
add_executable(WidgetAssetValidationSmoke EXCLUDE_FROM_ALL WidgetAssetValidationSmoke.cpp)
ailu_configure_test_target(WidgetAssetValidationSmoke)
add_executable(WidgetAuthoringSmoke EXCLUDE_FROM_ALL WidgetAuthoringSmoke.cpp "${EDITOR_ROOT_PATH}/Src/Assets/WidgetAuthoring.cpp")
ailu_configure_test_target(WidgetAuthoringSmoke)
add_executable(AssetPersistenceSmoke EXCLUDE_FROM_ALL AssetPersistenceSmoke.cpp)
ailu_configure_test_target(AssetPersistenceSmoke)
add_executable(ScriptDependencySmoke EXCLUDE_FROM_ALL ScriptDependencySmoke.cpp)
ailu_configure_test_target(ScriptDependencySmoke)
add_executable(ScriptDeclarationSmoke EXCLUDE_FROM_ALL ScriptDeclarationSmoke.cpp)
ailu_configure_test_target(ScriptDeclarationSmoke)
add_executable(VfxScriptSmoke EXCLUDE_FROM_ALL VfxScriptSmoke.cpp)
ailu_configure_test_target(VfxScriptSmoke)
add_custom_command(TARGET VfxScriptSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:VfxScriptSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:VfxScriptSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_executable(ScriptAssetReferenceSmoke EXCLUDE_FROM_ALL ScriptAssetReferenceSmoke.cpp)
ailu_configure_test_target(ScriptAssetReferenceSmoke)
add_executable(ScriptResourceGraphSmoke EXCLUDE_FROM_ALL ScriptResourceGraphSmoke.cpp)
ailu_configure_test_target(ScriptResourceGraphSmoke)
add_executable(ScriptResourceDeliverySmoke EXCLUDE_FROM_ALL ScriptResourceDeliverySmoke.cpp)
ailu_configure_test_target(ScriptResourceDeliverySmoke)
add_executable(PlayerDeliveryFixture EXCLUDE_FROM_ALL PlayerDeliveryFixture.cpp)
ailu_configure_test_target(PlayerDeliveryFixture)
add_executable(InputButtonEdgeSmoke EXCLUDE_FROM_ALL InputButtonEdgeSmoke.cpp)
ailu_configure_test_target(InputButtonEdgeSmoke)
add_executable(MouseModeTransitionSmoke EXCLUDE_FROM_ALL MouseModeTransitionSmoke.cpp)
ailu_configure_test_target(MouseModeTransitionSmoke)
foreach(asset_smoke IN ITEMS WidgetAssetValidationSmoke WidgetAuthoringSmoke AssetPersistenceSmoke
                            ScriptDependencySmoke ScriptDeclarationSmoke ScriptAssetReferenceSmoke ScriptResourceGraphSmoke ScriptResourceDeliverySmoke
                            PlayerDeliveryFixture InputButtonEdgeSmoke)
    add_custom_command(TARGET ${asset_smoke} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${asset_smoke}>"
        VERBATIM)
endforeach()
add_custom_command(TARGET RuntimeSuiteSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:RuntimeSuiteSmoke>"
    VERBATIM)
add_custom_command(TARGET PackageBuilderSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:PackageBuilderSmoke>")
add_custom_command(TARGET BuildAssetGraphSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:BuildAssetGraphSmoke>"
    VERBATIM)

add_executable(CookPipelineSmoke CookPipelineSmoke.cpp)
ailu_configure_test_target(CookPipelineSmoke)
target_link_libraries(CookPipelineSmoke PRIVATE Engine)
add_custom_command(TARGET CookPipelineSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:CookPipelineSmoke>"
    VERBATIM)
# Keep standalone regression/GPU smoke targets available, but out of the normal ALL build.
add_executable(MaterialShaderLifetimeSmoke MaterialShaderLifetimeSmoke.cpp)
ailu_configure_test_target(MaterialShaderLifetimeSmoke)
add_custom_command(TARGET MaterialShaderLifetimeSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:MaterialShaderLifetimeSmoke>"
    VERBATIM)

add_executable(ShaderPsoIdentitySmoke ShaderPsoIdentitySmoke.cpp PsoDynamicDrawChecks.cpp PsoAsyncGpuChecks.cpp)
ailu_configure_test_target(ShaderPsoIdentitySmoke)
target_link_libraries(ShaderPsoIdentitySmoke PRIVATE d3d12)
add_custom_command(TARGET ShaderPsoIdentitySmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ShaderPsoIdentitySmoke>"
    VERBATIM)

add_executable(PsoKeySmoke PsoKeySmoke.cpp "${ENGINE_ROOT_PATH}/Src/Render/PsoKey.cpp")
target_include_directories(PsoKeySmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_features(PsoKeySmoke PRIVATE cxx_std_20)
target_compile_definitions(PsoKeySmoke PRIVATE AILU_BUILD_DLL)
if(MSVC)
    target_compile_options(PsoKeySmoke PRIVATE /utf-8)
endif()

add_executable(PsoRecipeSmoke PsoRecipeSmoke.cpp "${ENGINE_ROOT_PATH}/Src/Render/PsoKey.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/PsoRecipeArtifact.cpp")
target_include_directories(PsoRecipeSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_features(PsoRecipeSmoke PRIVATE cxx_std_20)
target_compile_definitions(PsoRecipeSmoke PRIVATE AILU_BUILD_DLL)
if(MSVC)
    target_compile_options(PsoRecipeSmoke PRIVATE /utf-8)
endif()

add_executable(PsoRecipeCacheSmoke PsoRecipeCacheSmoke.cpp "${ENGINE_ROOT_PATH}/Src/Render/PsoKey.cpp"
    "${ENGINE_ROOT_PATH}/Src/Render/PsoRecipeArtifact.cpp" "${ENGINE_ROOT_PATH}/Src/Render/PsoRecipeCache.cpp")
target_include_directories(PsoRecipeCacheSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_features(PsoRecipeCacheSmoke PRIVATE cxx_std_20)
target_compile_definitions(PsoRecipeCacheSmoke PRIVATE AILU_BUILD_DLL)
if(MSVC)
    target_compile_options(PsoRecipeCacheSmoke PRIVATE /utf-8)
endif()

add_executable(PsoRuntimeLifecycleSmoke PsoRuntimeLifecycleSmoke.cpp)
target_link_libraries(PsoRuntimeLifecycleSmoke PRIVATE Engine)
target_compile_definitions(PsoRuntimeLifecycleSmoke PRIVATE UNICODE _UNICODE)
if(MSVC)
    target_compile_options(PsoRuntimeLifecycleSmoke PRIVATE /utf-8)
endif()
add_custom_command(TARGET PsoRuntimeLifecycleSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:PsoRuntimeLifecycleSmoke>"
    VERBATIM)


add_executable(PsoCompilerSmoke PsoCompilerSmoke.cpp "${ENGINE_ROOT_PATH}/Src/Render/PsoCompiler.cpp")
target_include_directories(PsoCompilerSmoke PRIVATE "${ENGINE_ROOT_PATH}/Inc")
target_compile_features(PsoCompilerSmoke PRIVATE cxx_std_20)
target_compile_definitions(PsoCompilerSmoke PRIVATE AILU_BUILD_DLL)
if(MSVC)
    target_compile_options(PsoCompilerSmoke PRIVATE /utf-8)
endif()
add_test(NAME PsoCompilerSmoke COMMAND PsoCompilerSmoke)

set(AILU_TEST_TARGETS
    D3DDebugMessageCaptureSmoke
    RhiPipelineNativeSmoke
    RhiPipelineTypesSmoke
    RhiPipelineLegacySmoke
    RhiBindingTypesSmoke
    RhiViewTypesSmoke
    RhiViewDx12Smoke
    RhiTextureTypesSmoke
    RhiTextureCreationLifetimeSmoke
    RhiBufferTypesSmoke
    RhiBufferDx12Smoke
    RhiBufferLegacySmoke
    RhiTextureDx12Smoke
    RhiSamplerTypesSmoke
    RhiSamplerDx12Smoke
    RhiFormatTypesSmoke
    RhiLegacyFormatSmoke
    RhiFormatDx12Smoke
    PsoCompilerSmoke
    ShaderPsoIdentitySmoke
    PsoKeySmoke
    PsoRecipeSmoke
    PsoRecipeCacheSmoke
    PsoRuntimeLifecycleSmoke
    ObjectBoxBumpSmoke
    PngCaptureEncoderSmoke
    ToneMappingSmoke
    RhiValidation
    GfxCommandLifetimeSmoke
    GpuCommandWorkerSmoke
    Test
    OidnGpuInteropSpike
    CameraTemporalHistorySmoke
    ObjectIdentitySmoke
    ObjectRegistryShutdownSmoke
    ScriptSmoke
    ScriptRegression
    DynamicLibrarySmoke
    LogSmoke
    ProfilerCapacitySmoke
    StringEncodingSmoke
    UnicodeTextSmoke
    AssetMigrationSmoke
    AssetImportEncodingSmoke
    AssetPathSmoke
    EngineRuntimeBaseSmoke
    PathEncodingSmoke
    ShaderDependencyPathSmoke
    GltfPathSmoke
    EditorLogServiceSmoke
    ConsoleCommandRegistrySmoke
    AutomationConsoleBridgeSmoke
    ProcessPipeChild
    ProcessPipeSmoke
    EditorTaskServiceSmoke
    AiluDynamicLibraryProbe
    PluginSmoke
    AiluPluginSmoke
    AiluPluginBadVersion
    AiluPluginLifecycle
    AiluPluginSecond
    AiluPluginInvalid
    AiluPluginNullCreate
    AiluPluginLoadFail
    AiluPluginMissingDescriptor
    AiluPluginMissingCreate
    AiluPluginMissingDestroy
    PluginManagerSmoke
    PluginManifestSmoke
    PluginRegistrationSmoke
    AiluPluginAgentProbe
    PluginAutomationSmoke
    JobGroupLifetimeSmoke
    VolumetricFogSmoke
    InspectorMultiEditSmoke
    MotionVectorGpuAcceptance
    DescriptorPageGrowthSmoke
    TaaGpuAcceptance
    UISliderHoverSmoke
    GameUIRuntimeSmoke
    GameUIInputScalingSmoke
    GameUIM4AcceptanceSmoke
    EditorProgressSmoke
    PlayerBootstrapSmoke
    BuildCliSmoke
    BuildAssetGraphSmoke
    PackageBuilderSmoke
    ShaderCookSmoke
    ShaderPackageGpuAcceptance
    RayTraceGIPsoCacheGpuAcceptance
    CookPipelineSmoke
    AssetImportQueueSmoke
    MaterialShaderLifetimeSmoke
    BlenderMeshCacheSmoke
    BlenderMaterialIndexSmoke
    BlenderPersistenceSmoke
    BlenderCameraSmoke
    StreamlineDx12BridgeSmoke
    D3DDepthStencilSmoke
    PathTracingDenoiserSmoke
    OidnGpuRenderGraphSmoke
    SamplerSmoke
    SunVisibilityGpuSmoke
    MemoryTelemetrySmoke
    LinearAllocatorSmoke
    AllocatorAdaptersSmoke
    MemoryOwnerAllocatorSmoke
    MeshMemoryAccountingSmoke
    GpuOwnerAccountingSmoke
    MemoryAccountingIntegrationSmoke
    TextWrappingSmoke
    AllocatorAdaptersDllSmoke
    RenderScratchSlicesSmoke
    MemoryDiagnosticFixture)
list(APPEND AILU_TEST_TARGETS JoltSdkSmoke)
list(APPEND AILU_TEST_TARGETS Physics3DWorldSmoke Physics3DFaultSmoke)
list(APPEND AILU_TEST_TARGETS Physics3DSceneSmoke Physics3DRetirementSmoke Physics3DSerializationSmoke Physics3DGameplaySmoke Physics3DScriptSmoke Physics3DDeliverySmoke)
set(AILU_EXISTING_TEST_TARGETS)
foreach(target_name IN LISTS AILU_TEST_TARGETS)
    if(TARGET ${target_name})
        set_property(TARGET ${target_name} PROPERTY EXCLUDE_FROM_ALL TRUE)
        list(APPEND AILU_EXISTING_TEST_TARGETS ${target_name})
    endif()
endforeach()
add_custom_target(ailu_test_targets DEPENDS ${AILU_EXISTING_TEST_TARGETS})
add_dependencies(ailu_test_targets VfxScriptSmoke)
get_property(test_directory_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(target_name IN LISTS test_directory_targets)
    set_property(TARGET ${target_name} PROPERTY FOLDER "Tests")
endforeach()

# Pure integer range allocation: compile the production implementation without Engine/GPU initialization.
add_executable(FreeRangeAllocatorSmoke EXCLUDE_FROM_ALL FreeRangeAllocatorSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Engine/Src/Framework/Common/FreeRangeAllocator.cpp")
target_compile_features(FreeRangeAllocatorSmoke PRIVATE cxx_std_20)
target_include_directories(FreeRangeAllocatorSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(FreeRangeAllocatorSmoke PRIVATE AILU_BUILD_DLL)
if(MSVC)
    target_compile_options(FreeRangeAllocatorSmoke PRIVATE /utf-8 /wd4251)
endif()
set_target_properties(FreeRangeAllocatorSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME FreeRangeAllocatorSmoke COMMAND FreeRangeAllocatorSmoke)

add_executable(CodebaseHygieneSmoke EXCLUDE_FROM_ALL CodebaseHygieneSmoke.cpp)
ailu_configure_test_target(CodebaseHygieneSmoke)
add_custom_command(TARGET CodebaseHygieneSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:CodebaseHygieneSmoke>"
    VERBATIM)

add_executable(TextureExternalDecodeSmoke EXCLUDE_FROM_ALL TextureExternalDecodeSmoke.cpp)
ailu_configure_test_target(TextureExternalDecodeSmoke)
target_link_libraries(TextureExternalDecodeSmoke PRIVATE DirectXTex ole32)
add_custom_command(TARGET TextureExternalDecodeSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:TextureExternalDecodeSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets TextureExternalDecodeSmoke)

add_executable(TextureExternalPreviewSmoke EXCLUDE_FROM_ALL TextureExternalPreviewSmoke.cpp)
ailu_configure_test_target(TextureExternalPreviewSmoke)
target_link_libraries(TextureExternalPreviewSmoke PRIVATE DirectXTex ole32)
set_target_properties(TextureExternalPreviewSmoke PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET TextureExternalPreviewSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:TextureExternalPreviewSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets TextureExternalPreviewSmoke)

add_executable(TextureExrDecodeSmoke EXCLUDE_FROM_ALL TextureExrDecodeSmoke.cpp)
ailu_configure_test_target(TextureExrDecodeSmoke)
target_link_libraries(TextureExrDecodeSmoke PRIVATE OpenEXR::OpenEXR ole32)
set_target_properties(TextureExrDecodeSmoke PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET TextureExrDecodeSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:TextureExrDecodeSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets TextureExrDecodeSmoke)

add_executable(TexturePrepareProbe EXCLUDE_FROM_ALL TexturePrepareProbe.cpp)
ailu_configure_test_target(TexturePrepareProbe)
target_link_libraries(TexturePrepareProbe PRIVATE DirectXTex ole32 advapi32)
set_target_properties(TexturePrepareProbe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET TexturePrepareProbe POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:TexturePrepareProbe>"
    VERBATIM)

add_executable(ExternalTexturePrepareSmoke EXCLUDE_FROM_ALL ExternalTexturePrepareSmoke.cpp)
ailu_configure_test_target(ExternalTexturePrepareSmoke)
target_link_libraries(ExternalTexturePrepareSmoke PRIVATE advapi32)
set_target_properties(ExternalTexturePrepareSmoke PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET ExternalTexturePrepareSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ExternalTexturePrepareSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets ExternalTexturePrepareSmoke)

add_executable(ExternalTexturePrepareProbe EXCLUDE_FROM_ALL ExternalTexturePrepareProbe.cpp)
ailu_configure_test_target(ExternalTexturePrepareProbe)
target_link_libraries(ExternalTexturePrepareProbe PRIVATE Psapi)
set_target_properties(ExternalTexturePrepareProbe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET ExternalTexturePrepareProbe POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ExternalTexturePrepareProbe>"
    VERBATIM)
add_dependencies(ailu_test_targets ExternalTexturePrepareProbe)

add_executable(AssetRegistrySmoke EXCLUDE_FROM_ALL AssetRegistrySmoke.cpp)
ailu_configure_test_target(AssetRegistrySmoke)
add_custom_command(TARGET AssetRegistrySmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetRegistrySmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets AssetRegistrySmoke)

add_executable(ResourceRegistrationSmoke EXCLUDE_FROM_ALL ResourceRegistrationSmoke.cpp)
ailu_configure_test_target(ResourceRegistrationSmoke)
add_custom_command(TARGET ResourceRegistrationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ResourceRegistrationSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets ResourceRegistrationSmoke)
add_executable(ShaderCookUriSmoke EXCLUDE_FROM_ALL ShaderCookUriSmoke.cpp)
ailu_configure_test_target(ShaderCookUriSmoke)
add_custom_command(TARGET ShaderCookUriSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:ShaderCookUriSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets ShaderCookUriSmoke)

# VFX M1 CPU simulation and production Automation/Authoring acceptance (no graphics device).
add_executable(VfxSimulationSmoke EXCLUDE_FROM_ALL VfxSimulationSmoke.cpp)
ailu_configure_test_target(VfxSimulationSmoke)
add_executable(VfxAuthoringSmoke EXCLUDE_FROM_ALL VfxAuthoringSmoke.cpp)
foreach(source IN ITEMS
    Automation/AutomationVfxService Automation/AutomationAnimationService Automation/AutomationContentService Automation/AutomationAssetService
    Automation/AutomationTerrainService Automation/AutomationTerrainCreation Automation/AutomationTerrainAnalysis Automation/AutomationScatterService Terrain/TerrainEditSession
    Automation/AutomationWriteService Automation/AutomationRegistry Automation/AutomationTypes Automation/AutomationJson
    Automation/AutomationService Automation/AutomationAdapter Automation/AutomationReadModel Automation/AutomationCommand
    Automation/AutomationTransaction Automation/AutomationSceneCommands Assets/VfxAuthoring Assets/WidgetAuthoring
    Automation/AutomationPhysicsService Common/EditorProgressService Common/Undo
    Inspector/ComponentEditorRegistry Inspector/MultiComponentEditor Inspector/ComponentInspectorFields Inspector/ComponentEditorHelpers
    Inspector/Physics3DInspectorFields Inspector/ReflectedInspectorFields Inspector/ScriptInspectorFields
    Inspector/Collider2DInspectorFields Inspector/MeshInspectorFields Inspector/TransformPropertyCommand)
    target_sources(VfxAuthoringSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Src/${source}.cpp")
endforeach()
ailu_configure_test_target(VfxAuthoringSmoke)
# S3 M1 owner/lifetime fixture reuses the existing production Automation support sources, never the VFX smoke main.
get_target_property(native_ui_editor_sources VfxAuthoringSmoke SOURCES)
list(REMOVE_ITEM native_ui_editor_sources VfxAuthoringSmoke.cpp)
add_executable(NativeUIAuthoringSmoke EXCLUDE_FROM_ALL NativeUIAuthoringSmoke.cpp ${native_ui_editor_sources}
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationUIService.cpp")
ailu_configure_test_target(NativeUIAuthoringSmoke)
add_custom_command(TARGET NativeUIAuthoringSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:NativeUIAuthoringSmoke>"
    VERBATIM)
# S3 M2 uses the same production Automation support, without the M1 fixture main or an implicit test invocation.
get_target_property(game_ui_observation_editor_sources NativeUIAuthoringSmoke SOURCES)
list(FILTER game_ui_observation_editor_sources EXCLUDE REGEX "(^|/)NativeUIAuthoringSmoke[.]cpp$")
add_executable(GameUIObservationSmoke EXCLUDE_FROM_ALL GameUIObservationSmoke.cpp ${game_ui_observation_editor_sources}
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditorHelpers.cpp")
ailu_configure_test_target(GameUIObservationSmoke)
add_custom_command(TARGET GameUIObservationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:GameUIObservationSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:GameUIObservationSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
# GameUIObservationSmoke requires its explicit fresh task-artifact directory and the appropriate wrapper resource lock.
# S3 M3 focused fixtures use Engine APIs; no Automation support sources or automatic test invocation are needed.
foreach(game_ui_m3_target IN ITEMS GameUIReuseSmoke GameUIListSmoke GameUIPresentationSmoke)
    add_executable(${game_ui_m3_target} EXCLUDE_FROM_ALL ${game_ui_m3_target}.cpp)
    ailu_configure_test_target(${game_ui_m3_target})
    set_target_properties(${game_ui_m3_target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
    add_custom_command(TARGET ${game_ui_m3_target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${game_ui_m3_target}>"
        COMMAND ${CMAKE_COMMAND}
            "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
            "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
            "-Dconfiguration=$<CONFIG>"
            "-Ddestination=$<TARGET_FILE_DIR:${game_ui_m3_target}>"
            -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
        VERBATIM)
endforeach()
# Compile the actual disabled facade and generated TU without Engine's PUBLIC Lua=1 definition, Lua includes or PCH.
add_library(GameUINoLuaCompile OBJECT EXCLUDE_FROM_ALL GameUINoLuaCompile.cpp
    "${ENGINE_ROOT_PATH}/Src/Framework/Script/ScriptUI.cpp"
    "${ENGINE_ROOT_PATH}/Inc/Framework/Script/generated/ScriptUI.gen.cpp")
get_target_property(game_ui_no_lua_includes Engine INCLUDE_DIRECTORIES)
list(FILTER game_ui_no_lua_includes EXCLUDE REGEX "([Ss][Oo][Ll]2|[Ll][Uu][Aa])")
target_include_directories(GameUINoLuaCompile PRIVATE ${game_ui_no_lua_includes})
target_compile_features(GameUINoLuaCompile PRIVATE cxx_std_20)
target_link_libraries(GameUINoLuaCompile PRIVATE Ailu::Math)
target_compile_definitions(GameUINoLuaCompile PRIVATE AILU_ENABLE_LUA_SCRIPTING=0 AILU_BUILD_DLL FBXSDK_SHARED UNICODE _UNICODE
    AILU_ENABLE_ENGINE_PROFILER=$<BOOL:${AILU_ENABLE_ENGINE_PROFILER}>)
set_target_properties(GameUINoLuaCompile PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)
add_dependencies(GameUINoLuaCompile ailu_reflection_codegen)
if(MSVC)
    target_compile_options(GameUINoLuaCompile PRIVATE /utf-8 /W3 /bigobj)
endif()
# Requires an explicit fresh directory under manifest.tests; invoke through the task CPU wrapper.
foreach(target IN ITEMS VfxSimulationSmoke VfxAuthoringSmoke)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
    add_dependencies(ailu_test_targets ${target})
endforeach()
add_test(NAME VfxSimulationSmoke COMMAND VfxSimulationSmoke)
# VfxAuthoringSmoke requires an explicit, fresh test-artifact directory and is run by the milestone procedure.

add_executable(VfxGpuAbiSmoke EXCLUDE_FROM_ALL VfxGpuAbiSmoke.cpp)
ailu_configure_test_target(VfxGpuAbiSmoke)
target_link_libraries(VfxGpuAbiSmoke PRIVATE d3d12)
add_custom_command(TARGET VfxGpuAbiSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:VfxGpuAbiSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets VfxGpuAbiSmoke)
add_test(NAME VfxGpuAbiSmoke COMMAND VfxGpuAbiSmoke)

add_executable(VfxGpuPlannerSmoke EXCLUDE_FROM_ALL VfxGpuPlannerSmoke.cpp)
ailu_configure_test_target(VfxGpuPlannerSmoke)
add_custom_command(TARGET VfxGpuPlannerSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:VfxGpuPlannerSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets VfxGpuPlannerSmoke)
add_test(NAME VfxGpuPlannerSmoke COMMAND VfxGpuPlannerSmoke)

add_executable(VfxCodecSmoke EXCLUDE_FROM_ALL VfxCodecSmoke.cpp)
ailu_configure_test_target(VfxCodecSmoke)
add_custom_command(TARGET VfxCodecSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:VfxCodecSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets VfxCodecSmoke)
add_test(NAME VfxCodecSmoke COMMAND VfxCodecSmoke)

foreach(target IN ITEMS VfxSimulationSmoke VfxCodecSmoke VfxGpuAbiSmoke VfxGpuPlannerSmoke VfxAuthoringSmoke)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
            "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
            "-Dconfiguration=$<CONFIG>"
            "-Ddestination=$<TARGET_FILE_DIR:${target}>"
            -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
        VERBATIM)
endforeach()

# VFX M2: one dependency graph for the milestone build; all runtime evidence is launched separately in isolated fixtures.
add_executable(VfxSceneSmoke EXCLUDE_FROM_ALL VfxSceneSmoke.cpp)
add_executable(VfxRenderDataSmoke EXCLUDE_FROM_ALL VfxRenderDataSmoke.cpp)
add_executable(VfxRuntimeAutomationSmoke EXCLUDE_FROM_ALL VfxRuntimeAutomationSmoke.cpp)
get_target_property(vfx_authoring_sources VfxAuthoringSmoke SOURCES)
list(FILTER vfx_authoring_sources EXCLUDE REGEX "(^|/)VfxAuthoringSmoke[.]cpp$")
target_sources(VfxRuntimeAutomationSmoke PRIVATE ${vfx_authoring_sources})

# CPU-only coverage for asset diagnostics queries and caller-owned load request cleanup.
add_executable(AssetDiagnosticsAutomationSmoke EXCLUDE_FROM_ALL AssetDiagnosticsAutomationSmoke.cpp ${vfx_authoring_sources})
target_sources(AssetDiagnosticsAutomationSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditorHelpers.cpp")
ailu_configure_test_target(AssetDiagnosticsAutomationSmoke)
add_custom_command(TARGET AssetDiagnosticsAutomationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetDiagnosticsAutomationSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets AssetDiagnosticsAutomationSmoke)

# Per-asset load metrics use the real AnimationClip DDC in an isolated non-CPU-only service without creating a graphics device.
add_executable(AssetLoadMetricsSmoke EXCLUDE_FROM_ALL AssetLoadMetricsSmoke.cpp)
ailu_configure_test_target(AssetLoadMetricsSmoke)
add_custom_command(TARGET AssetLoadMetricsSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetLoadMetricsSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets AssetLoadMetricsSmoke)

# S2 M1 authoring acceptance: explicit fresh manifest.tests directories are required.
add_executable(AnimationAuthoringSmoke EXCLUDE_FROM_ALL AnimationAuthoringSmoke.cpp)
add_executable(AnimationAutomationSmoke EXCLUDE_FROM_ALL AnimationAutomationSmoke.cpp ${vfx_authoring_sources})
foreach(target IN ITEMS AnimationAuthoringSmoke AnimationAutomationSmoke)
    ailu_configure_test_target(${target})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        COMMAND ${CMAKE_COMMAND}
            "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
            "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
            "-Dconfiguration=$<CONFIG>"
            "-Ddestination=$<TARGET_FILE_DIR:${target}>"
            -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
        VERBATIM)
    add_dependencies(ailu_test_targets ${target})
endforeach()

# Shared transaction recovery acceptance; uses the existing real authoring/registry source closure.
add_executable(TransactionRecoverySmoke EXCLUDE_FROM_ALL TransactionRecoverySmoke.cpp ${vfx_authoring_sources})
ailu_configure_test_target(TransactionRecoverySmoke)
add_custom_command(TARGET TransactionRecoverySmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:TransactionRecoverySmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets TransactionRecoverySmoke)

# Shared authored placement acceptance. Launch separately through the task Gpu wrapper with a fresh artifact directory.
add_executable(MeshPlacementAutomationSmoke EXCLUDE_FROM_ALL MeshPlacementAutomationSmoke.cpp ${vfx_authoring_sources})
target_sources(MeshPlacementAutomationSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditorHelpers.cpp")
target_sources(MeshPlacementAutomationSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationSceneGeometry.cpp")
ailu_configure_test_target(MeshPlacementAutomationSmoke)
add_custom_command(TARGET MeshPlacementAutomationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:MeshPlacementAutomationSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:MeshPlacementAutomationSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_dependencies(ailu_test_targets MeshPlacementAutomationSmoke)

add_executable(VfxRenderSmoke EXCLUDE_FROM_ALL VfxRenderSmoke.cpp)
add_executable(VfxGpuRenderSmoke EXCLUDE_FROM_ALL VfxGpuRenderSmoke.cpp)
target_link_libraries(VfxGpuRenderSmoke PRIVATE d3d12 dxgi dxguid)
add_executable(VfxGpuPipelineSmoke EXCLUDE_FROM_ALL VfxGpuPipelineSmoke.cpp)
target_link_libraries(VfxGpuPipelineSmoke PRIVATE d3d12 dxgi dxguid)
add_executable(VfxGpuPerfSmoke EXCLUDE_FROM_ALL VfxGpuPerfSmoke.cpp)
target_link_libraries(VfxGpuPerfSmoke PRIVATE d3d12 dxgi dxguid)
add_executable(VfxGpuM2Smoke EXCLUDE_FROM_ALL VfxGpuM2Smoke.cpp)
target_link_libraries(VfxGpuM2Smoke PRIVATE d3d12 dxgi dxguid)
add_executable(VfxGpuM2LifecycleSmoke EXCLUDE_FROM_ALL VfxGpuM2LifecycleSmoke.cpp)
target_link_libraries(VfxGpuM2LifecycleSmoke PRIVATE d3d12 dxgi dxguid)
add_executable(VfxGpuM3Smoke EXCLUDE_FROM_ALL VfxGpuM3Smoke.cpp)
target_link_libraries(VfxGpuM3Smoke PRIVATE d3d12 dxgi dxguid)
add_executable(VfxGpuM3PerfSmoke EXCLUDE_FROM_ALL VfxGpuM3PerfSmoke.cpp)
target_link_libraries(VfxGpuM3PerfSmoke PRIVATE d3d12 dxgi dxguid)
add_executable(VfxGpuM4PerfSmoke EXCLUDE_FROM_ALL VfxGpuM4PerfSmoke.cpp)
target_link_libraries(VfxGpuM4PerfSmoke PRIVATE d3d12 dxgi dxguid)
add_executable(VfxGpuSparseDispatchSmoke EXCLUDE_FROM_ALL VfxGpuSparseDispatchSmoke.cpp)
target_link_libraries(VfxGpuSparseDispatchSmoke PRIVATE d3d12 dxgi dxguid)
add_executable(VfxGpuWorldCellSmoke EXCLUDE_FROM_ALL VfxGpuWorldCellSmoke.cpp)
target_link_libraries(VfxGpuWorldCellSmoke PRIVATE d3d12 dxgi dxguid)
add_executable(VfxPipelineSmoke EXCLUDE_FROM_ALL VfxPipelineSmoke.cpp)
target_link_libraries(VfxPipelineSmoke PRIVATE d3d12 dxgi dxguid)
target_link_libraries(VfxRenderSmoke PRIVATE d3d12 dxgi dxguid)
foreach(target IN ITEMS VfxSceneSmoke VfxRenderDataSmoke VfxRuntimeAutomationSmoke VfxRenderSmoke VfxPipelineSmoke VfxGpuRenderSmoke VfxGpuPipelineSmoke VfxGpuPerfSmoke VfxGpuM2Smoke VfxGpuM2LifecycleSmoke VfxGpuM3Smoke VfxGpuM3PerfSmoke VfxGpuM4PerfSmoke VfxGpuSparseDispatchSmoke VfxGpuWorldCellSmoke)
    ailu_configure_test_target(${target})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        COMMAND ${CMAKE_COMMAND}
            "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
            "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
            "-Dconfiguration=$<CONFIG>"
            "-Ddestination=$<TARGET_FILE_DIR:${target}>"
            -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
        VERBATIM)
    add_dependencies(ailu_test_targets ${target})
endforeach()
add_test(NAME VfxRenderDataSmoke COMMAND VfxRenderDataSmoke)
# Scene/Registry/GPU smokes require explicit fresh artifact/project paths; the milestone runner owns them.
set(vfx_m2_build_targets VfxCodecSmoke VfxSimulationSmoke VfxAuthoringSmoke VfxSceneSmoke VfxRenderDataSmoke
    VfxRuntimeAutomationSmoke VfxRenderSmoke VfxPipelineSmoke)
foreach(target IN ITEMS Engine Editor Player)
    if(TARGET ${target})
        list(APPEND vfx_m2_build_targets ${target})
    endif()
endforeach()
add_custom_target(vfx_m2_acceptance_targets DEPENDS ${vfx_m2_build_targets})

# M3 adds native Editor RPC coverage and extends CPU/Scene regression cases; retain every accepted M1/M2 build target.
add_custom_target(vfx_m3_acceptance_targets DEPENDS vfx_m2_acceptance_targets)

# S1 native physics authoring Automation acceptance; CPU-only, explicit shared-integration gate.
add_executable(Physics3DAuthoringAutomationSmoke EXCLUDE_FROM_ALL Physics3DAuthoringAutomationSmoke.cpp)
foreach(source IN ITEMS
    Automation/AutomationPhysicsService Automation/AutomationWriteService Automation/AutomationRegistry Automation/AutomationTypes
    Automation/AutomationJson Automation/AutomationAdapter Automation/AutomationReadModel Automation/AutomationCommand
    Automation/AutomationTransaction Automation/AutomationSceneCommands Common/Undo Inspector/ComponentEditorRegistry Inspector/MultiComponentEditor
    Inspector/ComponentInspectorFields Inspector/Physics3DInspectorFields Inspector/ReflectedInspectorFields Inspector/ScriptInspectorFields
    Inspector/Collider2DInspectorFields Inspector/MeshInspectorFields Inspector/TransformPropertyCommand)
    target_sources(Physics3DAuthoringAutomationSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Src/${source}.cpp")
endforeach()
ailu_configure_test_target(Physics3DAuthoringAutomationSmoke)
add_custom_command(TARGET Physics3DAuthoringAutomationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:Physics3DAuthoringAutomationSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:Physics3DAuthoringAutomationSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_dependencies(ailu_test_targets Physics3DAuthoringAutomationSmoke)

# AI Native Physics M2 observation; reuse the exact existing Physics authoring support sources.
get_target_property(physics_observation_sources Physics3DAuthoringAutomationSmoke SOURCES)
list(FILTER physics_observation_sources EXCLUDE REGEX "(^|/)Physics3DAuthoringAutomationSmoke[.]cpp$")
add_executable(PhysicsObservationAutomationSmoke EXCLUDE_FROM_ALL PhysicsObservationAutomationSmoke.cpp ${physics_observation_sources}
    "${CMAKE_SOURCE_DIR}/Editor/Src/Terrain/TerrainEditSession.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditorHelpers.cpp")
ailu_configure_test_target(PhysicsObservationAutomationSmoke)
add_custom_command(TARGET PhysicsObservationAutomationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:PhysicsObservationAutomationSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:PhysicsObservationAutomationSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_dependencies(ailu_test_targets PhysicsObservationAutomationSmoke)

# AI Native Animation M2 CPU evaluation and real Automation adapter coverage.
add_executable(AnimationRuntimeSmoke EXCLUDE_FROM_ALL AnimationRuntimeSmoke.cpp)
add_executable(AnimationRuntimeAutomationSmoke EXCLUDE_FROM_ALL AnimationRuntimeAutomationSmoke.cpp ${vfx_authoring_sources})
foreach(target IN ITEMS AnimationRuntimeSmoke AnimationRuntimeAutomationSmoke)
    ailu_configure_test_target(${target})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        COMMAND ${CMAKE_COMMAND}
            "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
            "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
            "-Dconfiguration=$<CONFIG>"
            "-Ddestination=$<TARGET_FILE_DIR:${target}>"
            -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
        VERBATIM)
    add_dependencies(ailu_test_targets ${target})
endforeach()

# AI Native Physics M3: pure native/Lua fixtures and existing real authoring adapter closure.
foreach(target IN ITEMS Physics3DCharacterSmoke Physics3DCharacterScriptSmoke)
    add_executable(${target} EXCLUDE_FROM_ALL ${target}.cpp)
endforeach()
add_executable(PhysicsCharacterAutomationSmoke EXCLUDE_FROM_ALL PhysicsCharacterAutomationSmoke.cpp ${physics_observation_sources})
foreach(target IN ITEMS Physics3DCharacterSmoke Physics3DCharacterScriptSmoke PhysicsCharacterAutomationSmoke)
    ailu_configure_test_target(${target})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        COMMAND ${CMAKE_COMMAND}
            "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
            "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
            "-Dconfiguration=$<CONFIG>"
            "-Ddestination=$<TARGET_FILE_DIR:${target}>"
            -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
        VERBATIM)
    add_dependencies(ailu_test_targets ${target})
endforeach()

# AI Native Animation M3: Engine-only trim and existing real Automation preview closure.
add_executable(AnimationClipTrimSmoke EXCLUDE_FROM_ALL AnimationClipTrimSmoke.cpp)
add_executable(AnimationPreviewAutomationSmoke EXCLUDE_FROM_ALL AnimationPreviewAutomationSmoke.cpp ${vfx_authoring_sources}
    "${CMAKE_SOURCE_DIR}/Editor/Src/Animation/AnimationPreviewSample.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationAnimationPreviewService.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Animation/AnimationClipPreview.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Animation/AssetPreviewViewport3D.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Render/AssetPreviewMaterial.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/CameraControllers.cpp")
foreach(target IN ITEMS AnimationClipTrimSmoke AnimationPreviewAutomationSmoke)
    ailu_configure_test_target(${target})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        COMMAND ${CMAKE_COMMAND}
            "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
            "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
            "-Dconfiguration=$<CONFIG>"
            "-Ddestination=$<TARGET_FILE_DIR:${target}>"
            -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
        VERBATIM)
    add_dependencies(ailu_test_targets ${target})
endforeach()

# These two fixtures bind actual native callbacks into the Engine-owned Lua state.
# The source-provider configuration keeps Lua C symbols private inside Engine, so tests link the same SDK sources locally.
if(AILU_ENABLE_LUA_SCRIPTING AND NOT AILU_LUA_LIBRARY AND EXISTS "${AILU_LUA_SOURCE_DIR}/onelua.c")
    add_library(GameUILuaFixtureSupport STATIC EXCLUDE_FROM_ALL "${AILU_LUA_SOURCE_DIR}/onelua.c")
    target_compile_definitions(GameUILuaFixtureSupport PRIVATE MAKE_LIB)
    set_target_properties(GameUILuaFixtureSupport PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)
    target_link_libraries(GameUIObservationSmoke PRIVATE GameUILuaFixtureSupport)
    target_link_libraries(GameUIRuntimeSmoke PRIVATE GameUILuaFixtureSupport)
endif()

# Asset-system M1 CPU metadata/extraction checks; runtime validation uses isolated task fixtures.
foreach(target IN ITEMS AssetDatabaseSmoke AssetReferencesSmoke AssetCatalogFixtureSmoke)
    add_executable(${target} EXCLUDE_FROM_ALL ${target}.cpp)
    ailu_configure_test_target(${target})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
    add_dependencies(ailu_test_targets ${target})
endforeach()

# Focused M2 asset acceptance compilation; native runs remain explicit and use isolated F-drive fixtures.
set(asset_system_m2_build_targets AssetRegistrySmoke AssetDatabaseSmoke AssetReferencesSmoke AssetCatalogFixtureSmoke
    ResourceRegistrationSmoke AssetPersistenceSmoke AssetPathSmoke AssetImportEncodingSmoke AssetMigrationSmoke
    ScriptDeclarationSmoke ScriptDependencySmoke ScriptAssetReferenceSmoke ScriptResourceGraphSmoke ScriptResourceDeliverySmoke
    ScriptRegression BuildAssetGraphSmoke CookPipelineSmoke ShaderCookUriSmoke WidgetAssetValidationSmoke WidgetAuthoringSmoke MemoryTelemetrySmoke)
foreach(target IN ITEMS EngineRuntimeBaseSmoke NativeSdkConsumer)
    if(TARGET ${target})
        list(APPEND asset_system_m2_build_targets ${target})
    endif()
endforeach()
add_custom_target(asset_system_m2_acceptance_targets DEPENDS ${asset_system_m2_build_targets})

# M3 unified loader: real background prepare and owner publication, with explicit isolated native fixtures.
add_executable(AssetLoadPipelineSmoke EXCLUDE_FROM_ALL AssetLoadPipelineSmoke.cpp)
ailu_configure_test_target(AssetLoadPipelineSmoke)
add_custom_command(TARGET AssetLoadPipelineSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetLoadPipelineSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets AssetLoadPipelineSmoke)
add_custom_target(asset_system_m3_acceptance_targets DEPENDS asset_system_m2_acceptance_targets AssetLoadPipelineSmoke)

# M4 explicit residency and safe eviction: isolated native acceptance is invoked separately.
add_executable(AssetResidencySmoke EXCLUDE_FROM_ALL AssetResidencySmoke.cpp)
ailu_configure_test_target(AssetResidencySmoke)
add_custom_command(TARGET AssetResidencySmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetResidencySmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets AssetResidencySmoke)
add_custom_target(asset_system_m4_acceptance_targets DEPENDS asset_system_m3_acceptance_targets AssetResidencySmoke)

# M5 document/instance separation and the shared entity restore boundary, with explicit F-drive fixtures.
add_executable(SceneAssetSeparationSmoke EXCLUDE_FROM_ALL SceneAssetSeparationSmoke.cpp)
ailu_configure_test_target(SceneAssetSeparationSmoke)
add_custom_command(TARGET SceneAssetSeparationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:SceneAssetSeparationSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets SceneAssetSeparationSmoke)
# CPU Scene invalidation/ownership checks; native execution writes only to an explicit fresh F-drive task directory.
add_executable(SceneInvalidationSmoke EXCLUDE_FROM_ALL SceneInvalidationSmoke.cpp)
ailu_configure_test_target(SceneInvalidationSmoke)
set_target_properties(SceneInvalidationSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET SceneInvalidationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:SceneInvalidationSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets SceneInvalidationSmoke)
# M3.1 durable index proof; real CPU-only persistence, explicitly run with a fresh F-drive artifact root.
add_executable(AssetPersistedIndexSmoke EXCLUDE_FROM_ALL AssetPersistedIndexSmoke.cpp)
ailu_configure_test_target(AssetPersistedIndexSmoke)
set_target_properties(AssetPersistedIndexSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET AssetPersistedIndexSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetPersistedIndexSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets AssetPersistedIndexSmoke)
add_executable(AssetDeferredCreationSmoke EXCLUDE_FROM_ALL AssetDeferredCreationSmoke.cpp)
ailu_configure_test_target(AssetDeferredCreationSmoke)
set_target_properties(AssetDeferredCreationSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET AssetDeferredCreationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetDeferredCreationSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets AssetDeferredCreationSmoke)
add_dependencies(ailu_test_targets BlenderLiveLinkReuseSmoke)
# M3.2 bounded persistence and owned child-process journal recovery fixtures.
add_executable(AssetBatchPersistenceSmoke EXCLUDE_FROM_ALL AssetBatchPersistenceSmoke.cpp)
ailu_configure_test_target(AssetBatchPersistenceSmoke)
set_target_properties(AssetBatchPersistenceSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_custom_command(TARGET AssetBatchPersistenceSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AssetBatchPersistenceSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets AssetBatchPersistenceSmoke)
add_custom_target(asset_system_m5_acceptance_targets DEPENDS asset_system_m4_acceptance_targets SceneAssetSeparationSmoke
    Physics3DSerializationSmoke Physics3DSceneSmoke Physics3DRetirementSmoke VfxSceneSmoke GameUIRuntimeSmoke)

# M7 CPU-only streaming document policy and bounds validation.
add_executable(SceneStreamingSmoke EXCLUDE_FROM_ALL SceneStreamingSmoke.cpp)
ailu_configure_test_target(SceneStreamingSmoke)
add_custom_command(TARGET SceneStreamingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:SceneStreamingSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets SceneStreamingSmoke)
add_custom_target(asset_system_m7_acceptance_targets DEPENDS asset_system_m5_acceptance_targets SceneStreamingSmoke)

# Editor-host CPU coverage for partial Edit Scenes, merged saves and Editor/Play lifecycle transitions.
add_executable(EditorSceneStreamingSmoke EXCLUDE_FROM_ALL EditorSceneStreamingSmoke.cpp)
ailu_configure_test_target(EditorSceneStreamingSmoke)
add_custom_command(TARGET EditorSceneStreamingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:EditorSceneStreamingSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets EditorSceneStreamingSmoke)

# CPU-only native coverage for streaming authoring commands and caller/session runtime requests.
add_executable(SceneStreamingAutomationSmoke EXCLUDE_FROM_ALL SceneStreamingAutomationSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/Undo.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationAdapter.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationCommand.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationReadModel.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationSceneStreamingService.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Automation/AutomationTypes.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/SceneStreamingAuthoring.cpp")
ailu_configure_test_target(SceneStreamingAutomationSmoke)
add_custom_command(TARGET SceneStreamingAutomationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:SceneStreamingAutomationSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets SceneStreamingAutomationSmoke)

# CPU-only regression and scale checks for M8 Editor streaming UI virtualization, delta updates, inspector handle safety, and batch bounds.
add_executable(EditorStreamingUiSmoke EXCLUDE_FROM_ALL EditorStreamingUiSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/Undo.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditorHelpers.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditCommand.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/SceneStreamingAuthoring.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Common/Selection.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/TransformPropertyCommand.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditorRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/MultiComponentEditor.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentInspectorFields.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/Physics3DInspectorFields.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ReflectedInspectorFields.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ScriptInspectorFields.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/Collider2DInspectorFields.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/MeshInspectorFields.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ReflectedPropertyPanel.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditors/TransformComponentEditor.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditors/CameraComponentEditor.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Inspector/ComponentEditors/LightComponentEditor.cpp"
    "${ENGINE_ROOT_PATH}/Src/Scene/TransformSystem.cpp"
    "${ENGINE_ROOT_PATH}/Src/Framework/Math/Transform.cpp")
ailu_configure_test_target(EditorStreamingUiSmoke)
add_custom_command(TARGET EditorStreamingUiSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:EditorStreamingUiSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets EditorStreamingUiSmoke)

add_custom_target(asset_system_m8_acceptance_targets DEPENDS asset_system_m7_acceptance_targets SceneStreamingAutomationSmoke EditorStreamingUiSmoke)

# Combined Asset/AI gameplay integration compilation. Native acceptance remains explicit in isolated task fixtures.
add_custom_target(asset_gameplay_integration_targets DEPENDS Editor Player asset_system_m5_acceptance_targets AiluBuild PsoRecipeCacheSmoke
    TransactionRecoverySmoke MeshPlacementAutomationSmoke Physics3DAuthoringAutomationSmoke PhysicsObservationAutomationSmoke
    Physics3DCharacterSmoke Physics3DCharacterScriptSmoke PhysicsCharacterAutomationSmoke AnimationAuthoringSmoke AnimationAutomationSmoke
    AnimationClipTrimSmoke AnimationPreviewAutomationSmoke AnimationRuntimeSmoke AnimationRuntimeAutomationSmoke
    GameUIListSmoke GameUIReuseSmoke GameUIPresentationSmoke GameUIObservationSmoke NativeUIAuthoringSmoke MotionVectorGpuAcceptance)

# Terrain M1 is CPU-only. Native fixtures and the strict package use a fresh external artifact directory.
foreach(target IN ITEMS TerrainQuerySmoke TerrainFoundationSmoke)
    add_executable(${target} EXCLUDE_FROM_ALL ${target}.cpp)
    ailu_configure_test_target(${target})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
    add_dependencies(ailu_test_targets ${target})
endforeach()
add_custom_target(terrain_m1_acceptance_targets DEPENDS TerrainQuerySmoke TerrainFoundationSmoke AssetPersistenceSmoke
    AssetReferencesSmoke ResourceRegistrationSmoke SceneAssetSeparationSmoke Physics3DSerializationSmoke)

# Terrain M2: one concentrated build, followed by explicit CPU, native GPU, Editor and packaged Player runs.
foreach(target IN ITEMS TerrainLodSmoke TerrainPhysicsSmoke TerrainFixtureTool TerrainRenderSmoke)
    add_executable(${target} EXCLUDE_FROM_ALL ${target}.cpp)
    ailu_configure_test_target(${target})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
    add_dependencies(ailu_test_targets ${target})
endforeach()
add_custom_target(terrain_m2_acceptance_targets DEPENDS AiluBuild TerrainLodSmoke TerrainPhysicsSmoke TerrainFixtureTool TerrainRenderSmoke
    TerrainQuerySmoke TerrainFoundationSmoke AssetReferencesSmoke SceneAssetSeparationSmoke Physics3DWorldSmoke
    Physics3DSceneSmoke Physics3DSerializationSmoke Physics3DRetirementSmoke RenderPathContractSmoke PackageVerificationSmoke)

# Terrain M3: pure CPU operations, real managed commands and a focused native derived-version mode.
add_executable(TerrainAuthoringSmoke EXCLUDE_FROM_ALL TerrainAuthoringSmoke.cpp)
add_executable(TerrainEditSmoke EXCLUDE_FROM_ALL TerrainEditSmoke.cpp
    "${CMAKE_SOURCE_DIR}/Editor/Src/Terrain/TerrainEditSession.cpp"
    "${CMAKE_SOURCE_DIR}/Editor/Src/Terrain/TerrainStrokeSampler.cpp")
get_target_property(terrain_edit_sources VfxAuthoringSmoke SOURCES)
list(FILTER terrain_edit_sources EXCLUDE REGEX "(^|/)VfxAuthoringSmoke[.]cpp$")
target_sources(TerrainEditSmoke PRIVATE ${terrain_edit_sources})
foreach(target IN ITEMS TerrainAuthoringSmoke TerrainEditSmoke)
    ailu_configure_test_target(${target})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        COMMAND ${CMAKE_COMMAND}
            "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
            "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
            "-Dconfiguration=$<CONFIG>"
            "-Ddestination=$<TARGET_FILE_DIR:${target}>"
            -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
        VERBATIM)
    add_dependencies(ailu_test_targets ${target})
endforeach()
add_custom_target(terrain_m3_acceptance_targets DEPENDS TerrainAuthoringSmoke TerrainEditSmoke TerrainRenderSmoke TerrainFixtureTool
    TerrainQuerySmoke TerrainPhysicsSmoke TerrainFoundationSmoke AssetReferencesSmoke)

# M3 native Create menus must route above underlying Dock drag/resize zones.
add_executable(TerrainPopupRoutingSmoke EXCLUDE_FROM_ALL TerrainPopupRoutingSmoke.cpp)
ailu_configure_test_target(TerrainPopupRoutingSmoke)
add_custom_command(TARGET TerrainPopupRoutingSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:TerrainPopupRoutingSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:TerrainPopupRoutingSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_dependencies(terrain_m3_acceptance_targets TerrainPopupRoutingSmoke)
# Terrain M4: production registry/handlers in CPU-only mode; actual MCP transport runs in the separate native fixture.
add_executable(TerrainAutomationSmoke EXCLUDE_FROM_ALL TerrainAutomationSmoke.cpp)
get_target_property(terrain_automation_sources VfxAuthoringSmoke SOURCES)
list(FILTER terrain_automation_sources EXCLUDE REGEX "(^|/)VfxAuthoringSmoke[.]cpp$")
target_sources(TerrainAutomationSmoke PRIVATE ${terrain_automation_sources})
ailu_configure_test_target(TerrainAutomationSmoke)
add_custom_command(TARGET TerrainAutomationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:TerrainAutomationSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:TerrainAutomationSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_dependencies(ailu_test_targets TerrainAutomationSmoke)
add_custom_target(terrain_m4_acceptance_targets DEPENDS TerrainAutomationSmoke TerrainEditSmoke TerrainAuthoringSmoke VfxAuthoringSmoke)
# Terrain M5: CPU geometry/masks/scatter, then production Automation and managed Undo integration.
foreach(target IN ITEMS TerrainM5AuthoringSmoke TerrainScatterSmoke)
    add_executable(${target} EXCLUDE_FROM_ALL ${target}.cpp)
    ailu_configure_test_target(${target})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
endforeach()
add_executable(TerrainM5AutomationSmoke EXCLUDE_FROM_ALL TerrainM5AutomationSmoke.cpp)
target_sources(TerrainM5AutomationSmoke PRIVATE ${terrain_automation_sources})
ailu_configure_test_target(TerrainM5AutomationSmoke)
add_custom_command(TARGET TerrainM5AutomationSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:TerrainM5AutomationSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:TerrainM5AutomationSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_custom_target(terrain_m5_acceptance_targets DEPENDS TerrainM5AuthoringSmoke TerrainScatterSmoke TerrainM5AutomationSmoke
    TerrainEditSmoke TerrainAuthoringSmoke TerrainPhysicsSmoke TerrainFoundationSmoke TerrainAutomationSmoke TerrainFixtureTool AiluBuild)

add_executable(WindFieldSmoke EXCLUDE_FROM_ALL WindFieldSmoke.cpp)
ailu_configure_test_target(WindFieldSmoke)
set_target_properties(WindFieldSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME WindFieldSmoke COMMAND WindFieldSmoke)
add_custom_command(TARGET WindFieldSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:WindFieldSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:WindFieldSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_dependencies(ailu_test_targets WindFieldSmoke)

add_executable(FoliageRenderSmoke EXCLUDE_FROM_ALL FoliageRenderSmoke.cpp)
target_link_libraries(FoliageRenderSmoke PRIVATE d3d12 dxgi dxguid)
ailu_configure_test_target(FoliageRenderSmoke)
add_custom_command(TARGET FoliageRenderSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:FoliageRenderSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:FoliageRenderSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_dependencies(ailu_test_targets FoliageRenderSmoke)

add_executable(FoliageGpuDrivenSmoke EXCLUDE_FROM_ALL FoliageGpuDrivenSmoke.cpp)
target_link_libraries(FoliageGpuDrivenSmoke PRIVATE d3d12 dxgi dxguid)
ailu_configure_test_target(FoliageGpuDrivenSmoke)
add_custom_command(TARGET FoliageGpuDrivenSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:FoliageGpuDrivenSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:FoliageGpuDrivenSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_dependencies(ailu_test_targets FoliageGpuDrivenSmoke)
add_test(NAME FoliageGpuDrivenSmoke COMMAND FoliageGpuDrivenSmoke)

add_executable(FoliageAuthoringSmoke EXCLUDE_FROM_ALL FoliageAuthoringSmoke.cpp
    "${EDITOR_ROOT_PATH}/Src/Common/Undo.cpp"
    "${EDITOR_ROOT_PATH}/Src/Foliage/FoliagePaintSession.cpp")
ailu_configure_test_target(FoliageAuthoringSmoke)
add_custom_command(TARGET FoliageAuthoringSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:FoliageAuthoringSmoke>"
    COMMAND ${CMAKE_COMMAND}
        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
        "-Dconfiguration=$<CONFIG>"
        "-Ddestination=$<TARGET_FILE_DIR:FoliageAuthoringSmoke>"
        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
    VERBATIM)
add_dependencies(ailu_test_targets FoliageAuthoringSmoke)

add_executable(GameViewPreviewLayoutSmoke GameViewPreviewLayoutSmoke.cpp "${CMAKE_SOURCE_DIR}/Editor/Src/Widgets/GameViewPreviewLayout.cpp")
target_compile_features(GameViewPreviewLayoutSmoke PRIVATE cxx_std_20)
target_include_directories(GameViewPreviewLayoutSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Inc" "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(GameViewPreviewLayoutSmoke PRIVATE NOMINMAX)
set_target_properties(GameViewPreviewLayoutSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME GameViewPreviewLayoutSmoke COMMAND GameViewPreviewLayoutSmoke)

add_executable(CloudRegionListEditSmoke CloudRegionListEditSmoke.cpp)
target_compile_features(CloudRegionListEditSmoke PRIVATE cxx_std_20)
target_include_directories(CloudRegionListEditSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Editor/Inc" "${CMAKE_SOURCE_DIR}/Engine/Inc")
target_compile_definitions(CloudRegionListEditSmoke PRIVATE NOMINMAX)
set_target_properties(CloudRegionListEditSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_test(NAME CloudRegionListEditSmoke COMMAND CloudRegionListEditSmoke)
add_executable(WeatherSystemSmoke EXCLUDE_FROM_ALL WeatherSystemSmoke.cpp)
ailu_configure_test_target(WeatherSystemSmoke)
add_custom_command(TARGET WeatherSystemSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:WeatherSystemSmoke>"
    VERBATIM)
add_dependencies(ailu_test_targets WeatherSystemSmoke)
add_test(NAME WeatherSystemSmoke COMMAND WeatherSystemSmoke)
add_executable(SnowfallLatticeSmoke EXCLUDE_FROM_ALL SnowfallLatticeSmoke.cpp)
target_compile_features(SnowfallLatticeSmoke PRIVATE cxx_std_20)
target_include_directories(SnowfallLatticeSmoke PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Inc")
set_target_properties(SnowfallLatticeSmoke PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/out/test/bin/x64/$<LOWER_CASE:$<CONFIG>>")
add_dependencies(ailu_test_targets SnowfallLatticeSmoke)
add_test(NAME SnowfallLatticeSmoke COMMAND SnowfallLatticeSmoke)
