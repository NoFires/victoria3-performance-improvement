# SPDX-License-Identifier: MIT
if(NOT TARGET V3MF::SDK)
    get_filename_component(_v3mf_sdk_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
    add_library(V3MF::SDK INTERFACE IMPORTED)
    set_target_properties(V3MF::SDK PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${_v3mf_sdk_root}/include;${_v3mf_sdk_root}/sdk")
    unset(_v3mf_sdk_root)
endif()
