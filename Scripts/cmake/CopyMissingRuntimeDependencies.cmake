cmake_minimum_required(VERSION 4.1)

foreach(required_argument IN ITEMS packages_directory pix_directory configuration destination)
    if(NOT DEFINED ${required_argument} OR "${${required_argument}}" STREQUAL "")
        message(FATAL_ERROR "Missing runtime deployment argument: ${required_argument}")
    endif()
endforeach()

set(fbx_configuration release)
if(configuration STREQUAL "Debug")
    set(fbx_configuration debug)
endif()

set(runtime_files
    "${packages_directory}/fbxsdk/lib/vs2019/x64/${fbx_configuration}/libfbxsdk.dll"
    "${pix_directory}/WinPixEventRuntime.dll"
    "${packages_directory}/dxc/bin/x64/dxcompiler.dll"
    "${packages_directory}/dxc/bin/x64/dxil.dll")

file(MAKE_DIRECTORY "${destination}")
foreach(runtime_file IN LISTS runtime_files)
    cmake_path(GET runtime_file FILENAME runtime_name)
    if(NOT EXISTS "${destination}/${runtime_name}")
        file(COPY_FILE "${runtime_file}" "${destination}/${runtime_name}" RESULT copy_result)
        if(NOT copy_result STREQUAL "0")
            message(FATAL_ERROR "Failed to deploy runtime dependency ${runtime_file}: ${copy_result}")
        endif()
        message(STATUS "Copied missing runtime dependency: ${runtime_name}")
    endif()
endforeach()
