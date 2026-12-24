# SPDX-License-Identifier: Apache-2.0
#
# blasius_wheel_rpath's computation, for both binary formats, on any host
# (`cmake -P`). The installed-wheel check is `python.rpath` (label python).
#
#   -DMODULE=<cmake/BLASiusWheelRpath.cmake>
#   -DESCAPE=<dir> -DFORMAT=ELF|MACHO   (child mode: compute and let it fail)
cmake_minimum_required(VERSION 3.24)
include(${MODULE})

if(DEFINED ESCAPE)
    _blasius_wheel_rpath_compute(r "${ESCAPE}" ${FORMAT})
    message(STATUS "computed ${r}")
    return()
endif()

set(cases
    ".|/blasius/lib"
    "|/blasius/lib"
    "mypkg|/../blasius/lib"
    "mypkg/|/../blasius/lib"
    "./mypkg|/../blasius/lib"
    "mypkg/_core|/../../blasius/lib"
    "mypkg/sub/../_core|/../../blasius/lib"
    "a/b/c/d|/../../../../blasius/lib"
    "blasius|/../blasius/lib")
foreach(format_origin IN ITEMS "ELF|$ORIGIN" "MACHO|@loader_path")
    string(REPLACE "|" ";" fo "${format_origin}")
    list(GET fo 0 format)
    list(GET fo 1 origin)
    foreach(c IN LISTS cases)
        string(FIND "${c}" "|" bar)
        string(SUBSTRING "${c}" 0 ${bar} dir)
        math(EXPR tail_at "${bar} + 1")
        string(SUBSTRING "${c}" ${tail_at} -1 tail)
        _blasius_wheel_rpath_compute(r "${dir}" ${format})
        if(NOT r STREQUAL "${origin}${tail}")
            message(FATAL_ERROR "${format} INSTALL_DIR '${dir}': got '${r}', want '${origin}${tail}'")
        endif()
    endforeach()
    foreach(bad IN ITEMS ".." "../x" "mypkg/../.." "mypkg/../../other" "a/b/../../../c" "/abs/mypkg")
        execute_process(COMMAND ${CMAKE_COMMAND} -DMODULE=${MODULE} -DESCAPE=${bad} -DFORMAT=${format}
                                -P ${CMAKE_CURRENT_LIST_FILE}
                        RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE e)
        if(rc EQUAL 0)
            message(FATAL_ERROR "${format} INSTALL_DIR '${bad}' did not fail: ${o}")
        endif()
        if(NOT "${o}${e}" MATCHES "climbs[ \t\r\n]+out[ \t\r\n]+of[ \t\r\n]+site-packages|is[ \t\r\n]+absolute")
            message(FATAL_ERROR "${format} INSTALL_DIR '${bad}' failed for another reason:\n${o}${e}")
        endif()
    endforeach()
endforeach()
message(STATUS "blasius_wheel_rpath: every case computes as expected for ELF and Mach-O")
