# SPDX-License-Identifier: Apache-2.0
#
# Runtime dependency closure of shared objects, checked against the LGPL
# deny-list (lgpl_denylist.txt). Two uses, one
# implementation:
#
#   include()d:  defines _blasius_closure_scan(), which lgpl_deps.cmake calls at
#                configure time (BLASIUS_LGPL_DEPS) and the test calls through
#   cmake -P:    the `licensing.closure` CTest (cmake/LicensingClosure.cmake)
#
# _blasius_closure_scan(<closure-var> <denied-var>
#                       LIBRARIES <file>... [DIRECTORIES <dir>...]
#                       [FORMAT elf|macho] [TOOL <path>] [DENYLIST <file>])
#
# Follows the dependency entries of each file recursively: DT_NEEDED through
# `readelf -d` (ELF), or install names through `otool -L` (Mach-O). A needed
# library is looked up by file name in DIRECTORIES and next to the file that
# needs it; one that isn't found is still listed and matched by name, just not
# followed further. <closure-var> gets every file name in the closure.
# <denied-var> gets one entry per deny-listed name, `<stem>|<licence>|<reason>|
# <name in the closure>|<file that needs it>`. Reads the file's own entries only: nothing is loaded
# or run.
#
# As a script (cmake -P), with -D variables (lists |-separated):
#   LIBRARIES, DIRECTORIES, FORMAT, TOOL, DENYLIST   as above
#   LGPL_POLICY  warn | quiet | refuse (default warn): refuse fails if a
#                deny-listed library is in the closure; the others report it
#                and pass
#   WHAT     what is scanned, for the messages

if(CMAKE_SCRIPT_MODE_FILE AND CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    cmake_minimum_required(VERSION 3.18)
endif()

set(_blasius_closure_denylist_default ${CMAKE_CURRENT_LIST_DIR}/lgpl_denylist.txt)

function(_blasius_closure_scan closure_var denied_var)
    cmake_parse_arguments(PARSE_ARGV 2 ARG "" "FORMAT;TOOL;DENYLIST" "LIBRARIES;DIRECTORIES")
    if(NOT ARG_DENYLIST)
        set(ARG_DENYLIST ${_blasius_closure_denylist_default})
    endif()
    if(NOT ARG_FORMAT)
        set(ARG_FORMAT elf)
    endif()
    if(NOT ARG_TOOL)
        if(ARG_FORMAT STREQUAL "macho")
            find_program(BLASIUS_OTOOL NAMES otool llvm-otool)
            set(ARG_TOOL "${BLASIUS_OTOOL}")
        else()
            find_program(BLASIUS_READELF NAMES readelf llvm-readelf)
            set(ARG_TOOL "${BLASIUS_READELF}")
        endif()
        if(NOT ARG_TOOL)
            message(FATAL_ERROR "closure scan: no ${ARG_FORMAT} reader (readelf, or otool on macOS) found.")
        endif()
    endif()

    # The deny-list: stem | licence | reason.
    file(STRINGS "${ARG_DENYLIST}" _entries REGEX "^[ \t]*[^# \t]")
    set(_stems "")
    foreach(_e IN LISTS _entries)
        string(REPLACE "|" ";" _f "${_e}")
        list(LENGTH _f _n)
        if(NOT _n EQUAL 3)
            message(FATAL_ERROR "${ARG_DENYLIST}: expected '<stem> | <licence> | <reason>', got '${_e}'")
        endif()
        foreach(_i RANGE 0 2)
            list(GET _f ${_i} _v)
            string(STRIP "${_v}" _v)
            set(_d${_i} "${_v}")
        endforeach()
        list(APPEND _stems "${_d0}")
        set(_licence_of_${_d0} "${_d1}")
        set(_reason_of_${_d0} "${_d2}")
    endforeach()

    set(_queue ${ARG_LIBRARIES})
    set(_seen "")
    set(_closure "")
    set(_denied "")
    while(_queue)
        list(POP_FRONT _queue _file)
        get_filename_component(_from "${_file}" NAME)
        get_filename_component(_home "${_file}" DIRECTORY)
        if(ARG_FORMAT STREQUAL "macho")
            execute_process(COMMAND "${ARG_TOOL}" -L "${_file}"
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
        else()
            execute_process(COMMAND "${ARG_TOOL}" -d "${_file}"
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
        endif()
        if(NOT _rc EQUAL 0)
            message(FATAL_ERROR "closure scan: ${ARG_TOOL} on ${_file} failed (${_rc}): ${_err}")
        endif()
        if(ARG_FORMAT STREQUAL "macho")
            string(REGEX MATCHALL "\n[ \t]+[^ \t\r\n]+ \\(compatibility" _needed "${_out}")
            list(TRANSFORM _needed REPLACE "^\n[ \t]+" "")
            list(TRANSFORM _needed REPLACE " \\(compatibility$" "")
        else()
            # Square brackets would make list elements of the names: swap them.
            string(REGEX REPLACE "\\[([^ \t\r\n]*)\\]" "<\\1>" _out "${_out}")
            string(REGEX MATCHALL "\\(NEEDED\\)[ \t]+Shared library: <[^ \t\r\n]+>" _needed "${_out}")
            list(TRANSFORM _needed REPLACE "^.*<" "")
            list(TRANSFORM _needed REPLACE ">$" "")
        endif()
        foreach(_name IN LISTS _needed)
            get_filename_component(_base "${_name}" NAME)
            if(_base STREQUAL _from)
                continue()   # a Mach-O file lists its own install name
            endif()
            if(_base IN_LIST _seen)
                continue()
            endif()
            list(APPEND _seen "${_base}")
            list(APPEND _closure "${_base}")
            foreach(_s IN LISTS _stems)
                if(_base MATCHES "^${_s}[.-]")
                    list(APPEND _denied "${_s}|${_licence_of_${_s}}|${_reason_of_${_s}}|${_base}|${_from}")
                endif()
            endforeach()
            set(_found "")
            if(IS_ABSOLUTE "${_name}" AND EXISTS "${_name}")
                set(_found "${_name}")
            else()
                foreach(_d IN LISTS ARG_DIRECTORIES _home)
                    if(EXISTS "${_d}/${_base}")
                        set(_found "${_d}/${_base}")
                        break()
                    endif()
                endforeach()
            endif()
            if(_found)
                get_filename_component(_real "${_found}" REALPATH)
                list(APPEND _queue "${_real}")
            endif()
        endforeach()
    endwhile()
    set(${closure_var} "${_closure}" PARENT_SCOPE)
    set(${denied_var} "${_denied}" PARENT_SCOPE)
endfunction()

# Text for one denied entry: "libquadmath (LGPL-2.1-or-later, no runtime
# exception)".
function(_blasius_closure_describe out entry)
    string(REPLACE "|" ";" _f "${entry}")
    list(GET _f 0 _name)
    list(GET _f 1 _licence)
    list(GET _f 2 _reason)
    set(${out} "${_name} (${_licence}, ${_reason})" PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE AND CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    if(NOT LIBRARIES)
        message("closure of ${WHAT}: nothing to scan")
        return()
    endif()
    if(NOT LGPL_POLICY)
        set(LGPL_POLICY warn)
    endif()
    string(REPLACE "|" ";" LIBRARIES "${LIBRARIES}")
    string(REPLACE "|" ";" DIRECTORIES "${DIRECTORIES}")
    foreach(_f IN LISTS LIBRARIES)
        if(NOT EXISTS "${_f}")
            message(FATAL_ERROR "closure: ${_f} does not exist (not built yet?)")
        endif()
    endforeach()
    set(_opts "")
    foreach(_o FORMAT TOOL DENYLIST)
        if(${_o})
            list(APPEND _opts ${_o} "${${_o}}")
        endif()
    endforeach()
    _blasius_closure_scan(_closure _denied LIBRARIES ${LIBRARIES} DIRECTORIES ${DIRECTORIES} ${_opts})
    list(JOIN _closure " " _text)
    message("closure of ${WHAT}: ${_text}")
    if(NOT _denied)
        message("no deny-listed library in the closure")
        return()
    endif()
    foreach(_d IN LISTS _denied)
        _blasius_closure_describe(_what "${_d}")
        string(REPLACE "|" ";" _f "${_d}")
        list(GET _f 3 _name)
        list(GET _f 4 _from)
        message("deny-listed: ${_what}; ${_name} is needed by ${_from}")
    endforeach()
    if(LGPL_POLICY STREQUAL "refuse")
        message(FATAL_ERROR "BLASIUS_LGPL_DEPS=refuse: ${WHAT} depends on a library that is LGPL without a runtime exception")
    endif()
    message("BLASIUS_LGPL_DEPS=${LGPL_POLICY}: reported, not refused")
endif()
