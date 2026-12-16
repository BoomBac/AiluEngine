cmake_minimum_required(VERSION 3.23)
project(AiluMath VERSION 1.0.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# Keep the existing include paths and a single source of truth shared with Engine.
set(ailu_math_engine_root "${CMAKE_CURRENT_SOURCE_DIR}/../Engine")
set(ailu_math_sources
    "${ailu_math_engine_root}/Src/Framework/Math/MatrixMath.cpp"
    "${ailu_math_engine_root}/Src/Framework/Math/Projection.cpp"
    "${ailu_math_engine_root}/Src/Framework/Math/QuaternionMatrix.cpp"
    "${ailu_math_engine_root}/Src/Framework/Math/TransformMath.cpp"
    "${ailu_math_engine_root}/Src/Framework/Math/Geometry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/VectorFormat.cpp")
add_library(AiluMath STATIC ${ailu_math_sources})
add_library(Ailu::Math ALIAS AiluMath)
set_target_properties(AiluMath PROPERTIES EXPORT_NAME Math POSITION_INDEPENDENT_CODE ON)
target_compile_features(AiluMath PUBLIC cxx_std_20)
# Projection code and every consumer must share Ailu's reversed-Z convention.
target_compile_definitions(AiluMath PUBLIC _REVERSED_Z)
target_include_directories(AiluMath PUBLIC
    "$<BUILD_INTERFACE:${ailu_math_engine_root}/Inc>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
if(MSVC)
    target_compile_options(AiluMath PUBLIC /utf-8 /EHsc)
endif()

set(ailu_math_headers
    ALMath.hpp Color.h Geometry.h MathCommon.hpp MathConstants.h MathHash.hpp Matrix.hpp MatrixMath.h
    Projection.h Quaternion.h QuaternionMatrix.h Rect.h TransformMath.h Vector.hpp VectorMath.hpp)
foreach(header IN LISTS ailu_math_headers)
    install(FILES "${ailu_math_engine_root}/Inc/Framework/Math/${header}"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/Framework/Math")
endforeach()
# These are standard-library aliases and compiler/platform macros, with no runtime dependency.
foreach(header Core/Types.h Core/String.h Core/Containers/Array.h Core/Containers/Vector.h
               Platform/Api.h Platform/Compiler.h Platform/Platform.h)
    get_filename_component(header_dir "${header}" DIRECTORY)
    install(FILES "${ailu_math_engine_root}/Inc/Framework/${header}"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/Framework/${header_dir}")
endforeach()
install(TARGETS AiluMath EXPORT AiluMathTargets ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(EXPORT AiluMathTargets NAMESPACE Ailu:: DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/AiluMath")
configure_package_config_file(cmake/AiluMathConfig.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/AiluMathConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/AiluMath")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/AiluMathConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/AiluMathConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/AiluMathConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/AiluMath")

option(AILU_MATH_BUILD_TESTS "Build the independent math smoke test" ${PROJECT_IS_TOP_LEVEL})
if(AILU_MATH_BUILD_TESTS)
    enable_testing()
    add_executable(AiluMathSmoke tests/MathSmoke.cpp)
    set_property(TARGET AiluMathSmoke PROPERTY FOLDER "Tests")
    target_link_libraries(AiluMathSmoke PRIVATE Ailu::Math)
    add_test(NAME AiluMathSmoke COMMAND AiluMathSmoke)
endif()
