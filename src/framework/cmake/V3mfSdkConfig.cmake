# SPDX-License-Identifier: MIT
get_filename_component(_v3mf_cmake_dir "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
get_filename_component(_v3mf_sdk_root "${_v3mf_cmake_dir}/.." ABSOLUTE)
set(V3MF_SDK_ROOT "${_v3mf_sdk_root}")
set(V3mfSdk_VERSION "1.0.0")
set(V3MF_SDK_VERSION "1.0.0")

if(NOT TARGET V3MF::SDK)
    add_library(V3MF::SDK INTERFACE IMPORTED)
    set_target_properties(V3MF::SDK PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${_v3mf_sdk_root}/include;${_v3mf_sdk_root}/sdk"
        V3MF_SDK_ROOT "${_v3mf_sdk_root}"
        V3MF_SDK_CMAKE_DIR "${_v3mf_cmake_dir}"
    )
    set_property(TARGET V3MF::SDK APPEND PROPERTY INTERFACE_COMPILE_DEFINITIONS
        WIN32_LEAN_AND_MEAN
        _WIN32_WINNT=0x0A00
    )
    if(MSVC)
        set_property(TARGET V3MF::SDK APPEND PROPERTY INTERFACE_COMPILE_DEFINITIONS
            _CRT_SECURE_NO_WARNINGS
        )
        set_property(TARGET V3MF::SDK APPEND PROPERTY INTERFACE_COMPILE_OPTIONS
            /utf-8
        )
    endif()
endif()

unset(_v3mf_cmake_dir)
unset(_v3mf_sdk_root)

if(NOT COMMAND v3mf_configure_plugin)
    # Configure a Win64 V3MF plugin target with static runtime linkage,
    # manifest hashing (V3mfSdkManifest.cmake), optional content_packs copy,
    # and automatic PE compliance validation (--check-plugin).
    function(v3mf_configure_plugin)
        set(_options NO_STRICT_WARNINGS NO_CHECK_PLUGIN)
        set(_one_value TARGET MANIFEST CONTENT_PACKS OUTPUT_DIR CHECK_TARGET PYTHON_EXECUTABLE)
        cmake_parse_arguments(V3MF_PLUG "${_options}" "${_one_value}" "" ${ARGN})

        if(NOT V3MF_PLUG_TARGET)
            message(FATAL_ERROR "v3mf_configure_plugin: TARGET is required")
        endif()
        if(NOT TARGET "${V3MF_PLUG_TARGET}")
            message(FATAL_ERROR "v3mf_configure_plugin: target '${V3MF_PLUG_TARGET}' does not exist")
        endif()
        if(NOT V3MF_PLUG_MANIFEST)
            message(FATAL_ERROR "v3mf_configure_plugin: MANIFEST is required")
        endif()

        get_target_property(_sdk_root V3MF::SDK V3MF_SDK_ROOT)
        get_target_property(_sdk_cmake_dir V3MF::SDK V3MF_SDK_CMAKE_DIR)
        get_filename_component(_manifest_abs "${V3MF_PLUG_MANIFEST}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        if(NOT EXISTS "${_manifest_abs}")
            message(FATAL_ERROR "v3mf_configure_plugin: manifest not found: ${_manifest_abs}")
        endif()

        target_link_libraries("${V3MF_PLUG_TARGET}" PRIVATE V3MF::SDK)
        set_target_properties("${V3MF_PLUG_TARGET}" PROPERTIES PREFIX "")

        if(V3MF_PLUG_OUTPUT_DIR)
            set(_out_dir "${V3MF_PLUG_OUTPUT_DIR}")
        else()
            set(_out_dir "${CMAKE_BINARY_DIR}/plugin")
        endif()
        if(_out_dir MATCHES "\\$<")
            set_target_properties("${V3MF_PLUG_TARGET}" PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${_out_dir}")
        else()
            set_target_properties("${V3MF_PLUG_TARGET}" PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${_out_dir}>")
        endif()

        if(MSVC)
            set_property(TARGET "${V3MF_PLUG_TARGET}" PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
            if(NOT V3MF_PLUG_NO_STRICT_WARNINGS)
                target_compile_options("${V3MF_PLUG_TARGET}" PRIVATE /W4 /WX)
            endif()
        else()
            if(MINGW)
                target_link_options("${V3MF_PLUG_TARGET}" PRIVATE -static -static-libgcc -static-libstdc++)
            endif()
            if(NOT V3MF_PLUG_NO_STRICT_WARNINGS)
                target_compile_options("${V3MF_PLUG_TARGET}" PRIVATE -Wall -Wextra -Werror)
            endif()
        endif()

        if(NOT V3MF_PLUG_NO_CHECK_PLUGIN)
            if(V3MF_PLUG_PYTHON_EXECUTABLE)
                set(_python_exe "${V3MF_PLUG_PYTHON_EXECUTABLE}")
            else()
                find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
                set(_python_exe "${Python3_EXECUTABLE}")
            endif()

            if(V3MF_PLUG_CHECK_TARGET)
                set(_check_target "${V3MF_PLUG_CHECK_TARGET}")
            else()
                set(_check_target "${V3MF_PLUG_TARGET}_check_plugin")
            endif()

            if(V3MF_PLUG_CONTENT_PACKS)
                get_filename_component(_packs_abs "${V3MF_PLUG_CONTENT_PACKS}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
                if(NOT EXISTS "${_packs_abs}")
                    message(FATAL_ERROR "v3mf_configure_plugin: CONTENT_PACKS not found: ${_packs_abs}")
                endif()
                add_custom_target("${_check_target}" ALL
                    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_packs_abs}"
                            "$<TARGET_FILE_DIR:${V3MF_PLUG_TARGET}>/content_packs"
                    COMMAND "${CMAKE_COMMAND}"
                            "-DDLL=$<TARGET_FILE:${V3MF_PLUG_TARGET}>"
                            "-DMANIFEST=${_manifest_abs}"
                            -P "${_sdk_cmake_dir}/V3mfSdkManifest.cmake"
                    COMMAND "${_python_exe}" -B -X utf8 "${_sdk_root}/tools/v3mf_build.py"
                            --check-plugin "$<TARGET_FILE_DIR:${V3MF_PLUG_TARGET}>"
                    DEPENDS "${V3MF_PLUG_TARGET}"
                    VERBATIM
                )
            else()
                add_custom_target("${_check_target}" ALL
                    COMMAND "${CMAKE_COMMAND}"
                            "-DDLL=$<TARGET_FILE:${V3MF_PLUG_TARGET}>"
                            "-DMANIFEST=${_manifest_abs}"
                            -P "${_sdk_cmake_dir}/V3mfSdkManifest.cmake"
                    COMMAND "${_python_exe}" -B -X utf8 "${_sdk_root}/tools/v3mf_build.py"
                            --check-plugin "$<TARGET_FILE_DIR:${V3MF_PLUG_TARGET}>"
                    DEPENDS "${V3MF_PLUG_TARGET}"
                    VERBATIM
                )
            endif()
        endif()
    endfunction()
endif()
