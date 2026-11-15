add_library(AiluAgentPlugin SHARED
    Src/AiluAgentPlugin.cpp
    Src/AgentSessionStore.cpp)

target_include_directories(AiluAgentPlugin PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Inc"
    "${CMAKE_SOURCE_DIR}/Engine/Ext/rapidjson/inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/Src")
target_compile_definitions(AiluAgentPlugin PRIVATE AILU_BUILD_PLUGIN UNICODE _UNICODE)
target_link_libraries(AiluAgentPlugin PRIVATE Engine)
set_target_properties(AiluAgentPlugin PROPERTIES
    OUTPUT_NAME "AiluAgentPlugin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/bin/$<LOWER_CASE:$<CONFIG>>")

if (MSVC)
    target_compile_options(AiluAgentPlugin PRIVATE /utf-8)
endif()
