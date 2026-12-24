# SPDX-License-Identifier: Apache-2.0
#
# For BLASius's own tests: reuse a static OpenBLAS that an earlier nested build
# made from the same inputs. Off unless BLASIUS_TEST_OPENBLAS_ARCHIVES names a
# folder; only tests/embedded/embedded_check.cmake sets it, so that its two
# trees, and those of other build directories, compile OpenBLAS once. A normal
# build, a wheel or a package always compiles OpenBLAS itself.
#
# Included by ext/baseline/CMakeLists.txt:
#   _blasius_openblas_archive_id(<out-var> <source> <arguments>...)
#       what decides the archive's content, as a hash: the source files, the
#       arguments of the nested build, the toolchain files, the compilers and
#       the environment's compiler flags. Paths in the build directory don't.
# Run by the nested build in place of its build command, as `cmake -P`:
#   -DSTORED=<archive in the folder> -DARCHIVE=<archive of the nested build>
#   -P openblas_archives.cmake -- <build command>
#       copies STORED if it is there, else builds and stores the result.

if(CMAKE_SCRIPT_MODE_FILE)
    cmake_minimum_required(VERSION 3.24)
    if(EXISTS "${STORED}")
        message(STATUS "Reusing the static OpenBLAS ${STORED}")
        get_filename_component(_dir "${ARCHIVE}" DIRECTORY)
        file(MAKE_DIRECTORY "${_dir}")
        file(COPY_FILE "${STORED}" "${ARCHIVE}")
        return()
    endif()
    set(_command "")
    set(_after FALSE)
    math(EXPR _last "${CMAKE_ARGC} - 1")
    foreach(_i RANGE ${_last})
        if(_after)
            list(APPEND _command "${CMAKE_ARGV${_i}}")
        elseif(CMAKE_ARGV${_i} STREQUAL "--")
            set(_after TRUE)
        endif()
    endforeach()
    execute_process(COMMAND ${_command} RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "the nested OpenBLAS build failed (${_rc})")
    endif()
    # Renamed into place whole: another build may be reading or storing the same one.
    get_filename_component(_dir "${STORED}" DIRECTORY)
    file(MAKE_DIRECTORY "${_dir}")
    string(RANDOM LENGTH 12 _suffix)
    file(COPY_FILE "${ARCHIVE}" "${STORED}.${_suffix}")
    file(RENAME "${STORED}.${_suffix}" "${STORED}")
    message(STATUS "Stored the static OpenBLAS ${STORED}")
    return()
endif()

function(_blasius_openblas_archive_id out source)
    set(_text "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}\n")
    foreach(_arg IN LISTS ARGN)
        string(REPLACE "${CMAKE_BINARY_DIR}" "<build>" _arg "${_arg}")
        string(APPEND _text "${_arg}\n")
    endforeach()
    foreach(_var IN ITEMS CFLAGS FFLAGS CPPFLAGS LDFLAGS)
        string(APPEND _text "${_var}=$ENV{${_var}}\n")
    endforeach()
    foreach(_compiler IN ITEMS "${CMAKE_C_COMPILER}" "${CMAKE_Fortran_COMPILER}")
        if(_compiler)
            execute_process(COMMAND ${_compiler} --version OUTPUT_VARIABLE _version ERROR_VARIABLE _version)
            string(APPEND _text "${_compiler}: ${_version}\n")
        endif()
    endforeach()
    if(CMAKE_TOOLCHAIN_FILE)
        file(SHA256 "${CMAKE_TOOLCHAIN_FILE}" _hash)
        string(APPEND _text "${_hash} toolchain\n")
    endif()
    # Once per configure: both widths have the same source.
    get_property(_files_hash GLOBAL PROPERTY BLASIUS_OPENBLAS_FILES_HASH)
    if(NOT _files_hash)
        set(_list "")
        file(GLOB_RECURSE _files FOLLOW_SYMLINKS LIST_DIRECTORIES false RELATIVE "${source}" "${source}/*")
        foreach(_file IN LISTS _files)
            file(SHA256 "${source}/${_file}" _hash)
            string(APPEND _list "${_hash} ${_file}\n")
        endforeach()
        string(SHA256 _files_hash "${_list}")
        set_property(GLOBAL PROPERTY BLASIUS_OPENBLAS_FILES_HASH "${_files_hash}")
    endif()
    string(APPEND _text "${_files_hash} source\n")
    string(SHA256 _hash "${_text}")
    string(SUBSTRING "${_hash}" 0 16 _hash)
    set(${out} "${_hash}" PARENT_SCOPE)
endfunction()
