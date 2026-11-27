if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR OR TARGET DiagnosticsDashboardNativeFixture)
    return()
endif()
# Private build-tree CMAKE_PROJECT_INCLUDE only; no shared CMake edits.
get_filename_component(s7_source_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
add_executable(DiagnosticsDashboardNativeFixture EXCLUDE_FROM_ALL
    "${CMAKE_CURRENT_LIST_DIR}/CaptureFixture.cpp"
    "${s7_source_root}/Engine/Src/Render/FrameDebugger/FrameCaptureSession.cpp"
    "${s7_source_root}/Engine/Src/Render/FrameDebugger/FrameCaptureWriter.cpp"
    "${s7_source_root}/Engine/Src/Render/FrameDebugger/FrameCaptureFinalizer.cpp")
target_include_directories(DiagnosticsDashboardNativeFixture PRIVATE "${s7_source_root}/Engine/Inc")
target_compile_features(DiagnosticsDashboardNativeFixture PRIVATE cxx_std_20)
target_compile_definitions(DiagnosticsDashboardNativeFixture PRIVATE AILU_BUILD_DLL UNICODE _UNICODE)
target_compile_options(DiagnosticsDashboardNativeFixture PRIVATE /utf-8)
set_target_properties(DiagnosticsDashboardNativeFixture PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AiluBuildPath}/s7-native/$<LOWER_CASE:$<CONFIG>>")
