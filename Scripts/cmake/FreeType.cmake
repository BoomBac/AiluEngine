# Static runtime dependency: no new DLL to stage into Editor/Player packages.
include(FetchContent)
set(FT_DISABLE_ZLIB ON CACHE BOOL "Disable optional FreeType zlib" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "Disable optional FreeType bzip2" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "Disable optional FreeType PNG" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "Disable optional FreeType shaping" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "Disable optional FreeType Brotli" FORCE)
FetchContent_Declare(ailu_freetype
    URL https://download.savannah.gnu.org/releases/freetype/freetype-2.13.3.tar.xz
    URL_HASH SHA256=0550350666d427c74daeb85d5ac7bb353acba5f76956395995311a9c6f063289
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
# FreeType inherits BUILD_SHARED_LIBS; scope its override to this directory's function.
function(ailu_add_freetype)
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_MakeAvailable(ailu_freetype)
endfunction()
ailu_add_freetype()
FetchContent_GetProperties(ailu_freetype)
if(MSVC)
    target_compile_options(freetype PRIVATE /utf-8)
endif()
install(FILES "${ailu_freetype_SOURCE_DIR}/docs/FTL.TXT" "${ailu_freetype_SOURCE_DIR}/LICENSE.TXT"
    DESTINATION licenses/FreeType)
