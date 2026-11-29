cmake_minimum_required(VERSION 4.1)
project(AiluNativeSdkConsumer LANGUAGES CXX)

# Deliberately independent: no add_subdirectory(AiluEngine), internal target defaults, FBX includes, or FBX link library.
set(AILU_SDK_ROOT "" CACHE PATH "AiluEngine checkout providing Engine/Inc")
set(AILU_SDK_ENGINE_DLL "" CACHE FILEPATH "Matching Engine_d.dll")
set(AILU_SDK_ENGINE_LIB "" CACHE FILEPATH "Matching Engine_d.lib")
foreach(required AILU_SDK_ROOT AILU_SDK_ENGINE_DLL AILU_SDK_ENGINE_LIB)
    if(NOT EXISTS "${${required}}")
        message(FATAL_ERROR "${required} must name an existing SDK input")
    endif()
endforeach()

add_library(AiluSdk SHARED IMPORTED)
set_target_properties(AiluSdk PROPERTIES IMPORTED_LOCATION "${AILU_SDK_ENGINE_DLL}" IMPORTED_IMPLIB "${AILU_SDK_ENGINE_LIB}")
add_library(NativeSdkHeaders OBJECT Main.cpp)
target_compile_features(NativeSdkHeaders PRIVATE cxx_std_20)
target_include_directories(NativeSdkHeaders PRIVATE "${AILU_SDK_ROOT}/Engine/Inc")
target_compile_definitions(NativeSdkHeaders PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(NativeSdkHeaders PRIVATE /utf-8 /EHsc /Zc:__cplusplus /permissive-)
add_executable(NativeSdkConsumer $<TARGET_OBJECTS:NativeSdkHeaders>)
target_link_libraries(NativeSdkConsumer PRIVATE AiluSdk)
add_custom_command(TARGET NativeSdkConsumer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${AILU_SDK_ENGINE_DLL}" "$<TARGET_FILE_DIR:NativeSdkConsumer>" VERBATIM)
