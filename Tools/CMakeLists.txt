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
