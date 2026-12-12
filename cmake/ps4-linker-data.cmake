# create-fself takes the initialized writable region from the process parameters
# through the end of .data. Fold compiler/library data subsections into .data
# before that conversion. The SDK's special sections are matched earlier.
function(ps4_linker_script sdk_script out)
    file(READ "${sdk_script}" script)
    if (NOT script MATCHES "\\*\\([.]data\\)" AND NOT script MATCHES "\\*\\([.]data [.]data\\.\\*\\)")
        message(FATAL_ERROR "Unrecognized initialized-data layout in ${sdk_script}")
    endif ()
    string(REPLACE "*(.data)" "*(.data .data.*)" script "${script}")
    set(path "${CMAKE_CURRENT_BINARY_DIR}/ps4-link.x")
    file(CONFIGURE OUTPUT "${path}" CONTENT "${script}" @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${sdk_script}" "${CMAKE_CURRENT_FUNCTION_LIST_FILE}")
    set("${out}" "${path}" PARENT_SCOPE)
endfunction()
