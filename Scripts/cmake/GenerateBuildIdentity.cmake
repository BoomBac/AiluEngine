cmake_minimum_required(VERSION 4.1)
include("${identity_input}")

function(WriteIfChanged path content)
    if(EXISTS "${path}")
        file(READ "${path}" previous)
        if(previous STREQUAL content)
            return()
        endif()
    endif()
    file(WRITE "${path}" "${content}")
endfunction()

function(JsonString output value)
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\"" "\\\"" value "${value}")
    string(REPLACE "\n" "\\n" value "${value}")
    string(REPLACE "\r" "\\r" value "${value}")
    string(REPLACE "\t" "\\t" value "${value}")
    set(${output} "\"${value}\"" PARENT_SCOPE)
endfunction()

set(source_revision "unknown")
set(source_dirty "unknown")
find_program(git_executable git)
# rev-parse alone could accidentally discover the parent repository of a source archive.
if(git_executable AND EXISTS "${source_root}/.git")
    execute_process(COMMAND "${git_executable}" -C "${source_root}" rev-parse HEAD RESULT_VARIABLE git_result
        OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET TIMEOUT 15)
    if(git_result EQUAL 0)
        set(source_revision "${revision}")
        execute_process(COMMAND "${git_executable}" -C "${source_root}" status --porcelain=v1 --untracked-files=normal --ignore-submodules
            RESULT_VARIABLE status_result OUTPUT_VARIABLE dirty_status ERROR_QUIET TIMEOUT 15)
        if(status_result EQUAL 0)
            set(source_dirty "false")
            if(NOT dirty_status STREQUAL "")
                set(source_dirty "true")
            endif()
        endif()
    endif()
endif()

set(identity_json "{\"schema\":1")
foreach(pair IN ITEMS "component|component" "productVersion|product_version" "sourceRevision|source_revision" "sourceDirty|source_dirty"
        "architecture|architecture" "configuration|configuration" "compiler|compiler" "buildOptions|build_options")
    string(REPLACE "|" ";" pair "${pair}")
    list(GET pair 0 key)
    list(GET pair 1 variable)
    JsonString(encoded "${${variable}}")
    string(APPEND identity_json ",\"${key}\":${encoded}")
endforeach()
set(required_engine "{}")
foreach(pair IN ITEMS "productVersion|product_version" "architecture|architecture" "configuration|configuration" "compiler|compiler" "buildOptions|build_options")
    string(REPLACE "|" ";" pair "${pair}")
    list(GET pair 0 key)
    list(GET pair 1 variable)
    JsonString(encoded "${${variable}}")
    string(JSON required_engine SET "${required_engine}" "${key}" "${encoded}")
endforeach()
if(component STREQUAL "Player")
    if(NOT DEFINED required_engine_path OR NOT EXISTS "${required_engine_path}" OR IS_DIRECTORY "${required_engine_path}")
        message(FATAL_ERROR "Player identity requires the completed Engine link target: ${required_engine_path}")
    endif()
    file(SHA256 "${required_engine_path}" required_engine_sha256)
    string(JSON required_engine SET "${required_engine}" binarySha256 "\"${required_engine_sha256}\"")
endif()
string(APPEND identity_json ",\"requiredEngine\":${required_engine}}")
string(SHA256 identity_id "${identity_json}")
string(JSON identity_json SET "${identity_json}" buildId "\"${identity_id}\"")

file(MAKE_DIRECTORY "${output_directory}")
WriteIfChanged("${output_directory}/identity.json" "${identity_json}\n")
set(cpp "#include \"Framework/Common/BuildIdentity.h\"\nnamespace Ailu\n{\nconst BuildIdentity &Get${component}BuildIdentity()\n{\n")
string(APPEND cpp "    static const BuildIdentity s_identity = {\n")
foreach(variable IN ITEMS component product_version source_revision source_dirty architecture configuration compiler build_options identity_json)
    string(APPEND cpp "        R\"ailu(${${variable}})ailu\",\n")
endforeach()
string(APPEND cpp "    };\n    return s_identity;\n}\n}\n")
WriteIfChanged("${output_directory}/BuildIdentity.cpp" "${cpp}")

set(file_flags "0")
if(product_version MATCHES "-")
    set(file_flags "VS_FF_PRERELEASE")
endif()
set(file_type "VFT_APP")
if(component STREQUAL "Engine")
    set(file_type "VFT_DLL")
endif()
set(rc [=[#include <winver.h>
AILU_BUILD_IDENTITY RCDATA "@output_directory@/identity.json"
1 VERSIONINFO
FILEVERSION @version_numbers@
PRODUCTVERSION @version_numbers@
FILEFLAGSMASK VS_FFI_FILEFLAGSMASK
FILEFLAGS @file_flags@
FILEOS VOS_NT_WINDOWS32
FILETYPE @file_type@
BEGIN
 BLOCK "StringFileInfo"
 BEGIN
  BLOCK "040904b0"
  BEGIN
   VALUE "CompanyName", "AiluEngine\0"
   VALUE "FileDescription", "Ailu @component@\0"
   VALUE "FileVersion", "@product_version@\0"
   VALUE "ProductName", "AiluEngine\0"
   VALUE "ProductVersion", "@product_version@\0"
  END
 END
 BLOCK "VarFileInfo"
 BEGIN
  VALUE "Translation", 0x409, 1200
 END
END
]=])
string(CONFIGURE "${rc}" rc @ONLY)
WriteIfChanged("${output_directory}/BuildIdentity.rc" "${rc}")
