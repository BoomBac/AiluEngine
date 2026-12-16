add_library(AiluBlenderLiveLink SHARED
    Src/BlenderLiveLinkPlugin.cpp
    Src/LiveLinkDiagnostics.cpp
    Src/LiveLinkControl.cpp
    Src/LiveLinkProtocol.cpp
    Src/LiveLinkServer.cpp
    Src/LiveLinkSession.cpp
    Src/LiveLinkStaging.cpp
    Src/LiveLinkPersistence.cpp)
target_sources(AiluBlenderLiveLink PRIVATE Src/LiveLinkPreview.cpp)

target_include_directories(AiluBlenderLiveLink PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Inc"
    "${CMAKE_SOURCE_DIR}/Engine/Ext/rapidjson/inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/Inc")
target_compile_definitions(AiluBlenderLiveLink PRIVATE AILU_BUILD_PLUGIN UNICODE _UNICODE)
target_link_libraries(AiluBlenderLiveLink PRIVATE ws2_32 advapi32)
target_link_libraries(AiluBlenderLiveLink PRIVATE Engine)
# Profiler.h embeds Tracy-owned fields in CPUProfileBlock; consumers must match the Engine layout and import its client.
# Engine supplies the public Tracy include directory and the existing Engine link supplies the exported client symbols.
if (AILU_ENABLE_TRACY)
    target_compile_definitions(AiluBlenderLiveLink PRIVATE TRACY_ENABLE TRACY_IMPORTS)
    if (AILU_TRACY_ON_DEMAND)
        target_compile_definitions(AiluBlenderLiveLink PRIVATE TRACY_ON_DEMAND)
    endif()
endif()
set_target_properties(AiluBlenderLiveLink PROPERTIES
    OUTPUT_NAME "AiluBlenderLiveLink"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/bin/$<LOWER_CASE:$<CONFIG>>")

if (MSVC)
    target_compile_options(AiluBlenderLiveLink PRIVATE /utf-8)
endif()
