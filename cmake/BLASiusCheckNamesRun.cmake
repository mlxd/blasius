# SPDX-License-Identifier: Apache-2.0
#
# The post-link half of blasius_check_names (see BLASiusCheckNames.cmake), run
# as `cmake -P`. Arguments:
#
#   FILE           the linked shared or module library
#   TARGET_NAME    its CMake name, for messages
#   NM             the nm to run
#   SYMS           blasius-redirect.syms: its first column is every standard name
#   MACHO          ON on Mach-O, where nm prints a leading underscore
#   LINKS_COMPAT   the target linked BLASius::compat or compat64
#   LINKS_OVERRIDE the target linked BLASius::override
#   ARCHIVES       static archives it links that are not BLASius's own
cmake_minimum_required(VERSION 3.24)

foreach(var FILE TARGET_NAME NM SYMS)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "blasius_check_names: ${var} not set")
    endif()
endforeach()

# Every standard name: the first column of the objcopy map.
function(_standard_names out)
    file(READ "${SYMS}" text)
    string(REGEX REPLACE "(^|\n)#[^\n]*" "" text "${text}")
    string(REGEX REPLACE "\n\n+" "\n" text "${text}")
    string(REGEX REPLACE "^\n" "" text "${text}")
    string(REGEX REPLACE " [^\n]*" "" text "${text}")
    string(REGEX REPLACE "\n$" "" text "${text}")
    string(REPLACE "\n" ";" text "${text}")
    set(${out} "${text}" PARENT_SCOPE)
endfunction()

# The standard names `file` leaves undefined (`mode` undefined) or defines
# (`mode` defined), one entry per name.
function(_scan file mode out)
    if(mode STREQUAL "undefined")
        if(MACHO)
            set(args -u)
        else()
            set(args -D --undefined-only)
        endif()
        set(kinds "UwWv")
    else()
        set(args -g --defined-only)
        set(kinds "TWDRVBSi")
    endif()
    execute_process(COMMAND ${NM} ${args} "${file}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE text ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "blasius_check_names(${TARGET_NAME}): '${NM} ${args} ${file}' failed (${rc}): ${err}")
    endif()
    set(pattern "^[0-9a-fA-F ]*[${kinds}][ \t]+([A-Za-z0-9_.$]+)")
    if(MACHO AND mode STREQUAL "undefined")
        # Apple's `nm -u` prints the names alone, llvm-nm with a U before them.
        set(pattern "^ *U? *(_[A-Za-z0-9_.$]+)$")
    endif()
    string(REPLACE "\n" ";" lines "${text}")
    set(found "")
    foreach(line IN LISTS lines)
        if(line MATCHES "${pattern}")
            set(name "${CMAKE_MATCH_1}")
            if(MACHO)
                string(REGEX REPLACE "^_" "" name "${name}")
            endif()
            if(name MATCHES "^(cblas_|LAPACKE_)" AND name IN_LIST STANDARD_NAMES)
                list(APPEND found "${name}")
            endif()
        endif()
    endforeach()
    list(REMOVE_DUPLICATES found)
    set(${out} "${found}" PARENT_SCOPE)
endfunction()

_standard_names(STANDARD_NAMES)
list(LENGTH STANDARD_NAMES n_names)
if(n_names LESS 1000)
    message(FATAL_ERROR "blasius_check_names: read only ${n_names} names from ${SYMS}")
endif()

# 1. A name left undefined with nothing to supply it.
if(NOT LINKS_COMPAT AND NOT LINKS_OVERRIDE)
    _scan("${FILE}" undefined unresolved)
    if(unresolved)
        list(LENGTH unresolved count)
        list(SUBLIST unresolved 0 6 shown)
        string(REPLACE ";" ", " shown "${shown}")
        if(count GREATER 6)
            string(APPEND shown ", ...")
        endif()
        # A failed post-link step leaves the library behind, and a generator that
        # judges by timestamps would call the next build up to date and skip
        # this check. Removing it makes the next build link, and check, again.
        file(REMOVE "${FILE}")
        message(FATAL_ERROR
            "blasius_check_names: '${TARGET_NAME}' references ${count} standard CBLAS/LAPACKE name(s) "
            "(${shown}) but links neither BLASius::compat nor BLASius::override.\n"
            "libblasius exports only blasius_* names, so these stay undefined here and bind to whatever "
            "exports them at load time, or fail at the first call.\n"
            "  - link BLASius::compat (BLASius::compat64 for -DMKL_ILP64-style 64-bit integers), "
            "or BLASius::override to let LD_PRELOAD or an earlier provider win; or\n"
            "  - compile with `-include blasius/redirect.h`, or run `objcopy --redefine-syms "
            "blasius-redirect.syms` on the object, to move it onto the prefixed names; or\n"
            "  - opt out: set_property(TARGET ${TARGET_NAME} PROPERTY BLASIUS_CHECK_NAMES OFF) "
            "or -DBLASIUS_CHECK_NAMES=OFF.")
    endif()
endif()

# 2. compat beside a static provider: a Bypass nothing at run time can see.
if(LINKS_COMPAT AND ARCHIVES)
    foreach(archive IN LISTS ARCHIVES)
        if(NOT EXISTS "${archive}")
            continue()
        endif()
        _scan("${archive}" defined provides)
        if(provides)
            list(LENGTH provides count)
            list(GET provides 0 first)
            get_filename_component(archive_name "${archive}" NAME)
            message(WARNING
                "blasius_check_names: '${TARGET_NAME}' links BLASius::compat and the static archive "
                "${archive_name}, which defines ${count} standard name(s) (${first}, ...). "
                "Names it defines are settled at link time: if the archive comes before compat on the link "
                "line it wins at zero cost and BLASius never sees those calls (a Bypass the run-time scan "
                "cannot detect); if compat comes first, compat wins and the archive's definitions go unused.")
        endif()
    endforeach()
endif()
