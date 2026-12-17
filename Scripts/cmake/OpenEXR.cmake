# Revision-locked CPU codec, statically linked into Engine; no codec DLLs or host Blender dependency.
include_guard(GLOBAL)
include(FetchContent)

function(ailu_add_openexr)
    # Imath writes CMAKE_DEBUG_POSTFIX to the shared cache. Do not rename Engine_d.dll or consumer outputs.
    get_property(previous_postfix_type CACHE CMAKE_DEBUG_POSTFIX PROPERTY TYPE)
    if(previous_postfix_type)
        set(previous_postfix_value "${CMAKE_DEBUG_POSTFIX}")
    endif()
    # Older transitive projects must honor these scoped options instead of creating default-ON cache values.
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)
    set(OPENEXR_INSTALL OFF)
    set(OPENEXR_INSTALL_TOOLS OFF)
    set(OPENEXR_INSTALL_DEVELOPER_TOOLS OFF)
    set(OPENEXR_BUILD_TOOLS OFF)
    set(OPENEXR_BUILD_EXAMPLES OFF)
    set(OPENEXR_BUILD_PYTHON OFF)
    set(IMATH_INSTALL OFF)
    set(IMATH_BUILD_EXAMPLES OFF)
    set(IMATH_BUILD_TESTS OFF)
    set(IMATH_BUILD_PYTHON OFF)
    set(LIBDEFLATE_BUILD_SHARED_LIB OFF)
    set(LIBDEFLATE_BUILD_GZIP OFF)
    set(OPENEXR_FORCE_INTERNAL_IMATH ON)
    set(OPENEXR_FORCE_INTERNAL_DEFLATE ON)
    # Predeclare transitive sources so OpenEXR cannot silently fetch a moving git branch.
    FetchContent_Declare(Imath
        URL https://codeload.github.com/AcademySoftwareFoundation/Imath/tar.gz/refs/tags/v3.1.12
        DOWNLOAD_NAME imath-3.1.12.tar.gz
        URL_HASH SHA256=8a1bc258f3149b5729c2f4f8ffd337c0e57f09096e4ba9784329f40c4a9035da
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE EXCLUDE_FROM_ALL)
    FetchContent_Declare(deflate
        URL https://codeload.github.com/ebiggers/libdeflate/tar.gz/refs/tags/v1.18
        DOWNLOAD_NAME libdeflate-1.18.tar.gz
        URL_HASH SHA256=225d982bcaf553221c76726358d2ea139bb34913180b20823c782cede060affd
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE EXCLUDE_FROM_ALL)
    FetchContent_Declare(ailu_openexr
        URL https://files.pythonhosted.org/packages/f1/bf/d8acf9e528a2c83b48835551102a1813bd49cee9f82fd04a9d12d33f18a7/openexr-3.3.5.tar.gz
        DOWNLOAD_NAME openexr-3.3.5.tar.gz
        URL_HASH SHA256=7b587ac044b26c555b1c5a88617e6cb56820ce2b6c4cdefd58292c9b9307eb01
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(ailu_openexr)
    if(MSVC)
        foreach(codec_target OpenEXR OpenEXRCore Iex IlmThread Imath)
            set_property(TARGET ${codec_target} PROPERTY MSVC_RUNTIME_CHECKS "")
            target_compile_options(${codec_target} PRIVATE "$<$<CONFIG:Debug>:/O2>")
        endforeach()
    endif()
    if(previous_postfix_type)
        set(CMAKE_DEBUG_POSTFIX "${previous_postfix_value}" CACHE "${previous_postfix_type}" "Debug output postfix" FORCE)
    else()
        unset(CMAKE_DEBUG_POSTFIX CACHE)
    endif()
endfunction()

ailu_add_openexr()
FetchContent_GetProperties(ailu_openexr)
FetchContent_GetProperties(Imath)
FetchContent_GetProperties(deflate)
install(FILES "${ailu_openexr_SOURCE_DIR}/LICENSE.md" DESTINATION licenses/OpenEXR)
install(FILES "${imath_SOURCE_DIR}/LICENSE.md" DESTINATION licenses/Imath)
install(FILES "${deflate_SOURCE_DIR}/COPYING" DESTINATION licenses/libdeflate)
