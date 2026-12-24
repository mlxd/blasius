# SPDX-License-Identifier: Apache-2.0
#
# Report and check the routines the Shipped baseline lacks (cmake -P script).
#
# Three checks against known_absent.txt, so that nothing is silently skipped:
#   1. Every name on the list is still absent from the baseline. A routine that
#      appears means the list is stale (and its drivers may now be buildable).
#   2. The netlib sources define no XBLAS-family routine that is not on the
#      list (a pin bump that adds one is caught).
#   3. What the built drivers need but the baseline lacks (<driver>.absent,
#      written by link_driver.cmake) is a subset of the list. The drivers that
#      would need the listed routines are the XBLAS ones, which are not built.
#
# Variables: WIDTH, KNOWN, LIBRARY, NM, PREFIX, SRC_DIR (lapack-netlib/SRC),
# ABSENT_FILES (|-list).

cmake_minimum_required(VERSION 3.18)

foreach(_v WIDTH KNOWN LIBRARY NM PREFIX SRC_DIR ABSENT_FILES)
    if(NOT ${_v})
        message(FATAL_ERROR "check_absent.cmake: ${_v} is required")
    endif()
endforeach()

file(STRINGS "${KNOWN}" _known REGEX "^[^#]")
list(REMOVE_DUPLICATES _known)
list(SORT _known)
list(LENGTH _known _nk)
message(STATUS "${WIDTH}: ${_nk} routines known to be absent from the baseline (not built, XBLAS):")
string(REPLACE ";" " " _text "${_known}")
message(STATUS "    ${_text}")

# 1. Still absent?
execute_process(COMMAND "${NM}" -D --defined-only -P "${LIBRARY}"
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _syms)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "nm failed on ${LIBRARY}")
endif()
set(_now_present "")
foreach(_k IN LISTS _known)
    if(_syms MATCHES "(^|\n)${PREFIX}${_k} ")
        list(APPEND _now_present ${_k})
    endif()
endforeach()

# 2. Any XBLAS routine in the sources that the list does not know?
file(GLOB _sources RELATIVE "${SRC_DIR}" "${SRC_DIR}/*.f" "${SRC_DIR}/*.F")
set(_unknown "")
foreach(_f IN LISTS _sources)
    if(_f MATCHES "^([sdcz]|[sdcz]la_)(gb|ge|he|po|sy)(rfsx|svxx|rfsx_extended)\\.[fF]$")
        string(REGEX REPLACE "\\.[fF]$" "_" _n "${_f}")
        if(NOT _n IN_LIST _known)
            list(APPEND _unknown ${_n})
        endif()
    endif()
endforeach()

# 3. What the built drivers need.
string(REPLACE "|" ";" ABSENT_FILES "${ABSENT_FILES}")
set(_needed "")
foreach(_f IN LISTS ABSENT_FILES)
    if(NOT EXISTS "${_f}")
        message(FATAL_ERROR "${_f} is missing; build the drivers first")
    endif()
    file(STRINGS "${_f}" _names)
    list(APPEND _needed ${_names})
endforeach()
list(REMOVE_DUPLICATES _needed)
list(SORT _needed)
set(_unlisted ${_needed})
list(REMOVE_ITEM _unlisted ${_known})
list(LENGTH _needed _nn)
message(STATUS "${WIDTH}: ${_nn} absent routines needed by the built drivers: ${_needed}")

if(_now_present OR _unknown OR _unlisted)
    message(FATAL_ERROR "${WIDTH}: absent routines differ from ${KNOWN}\n"
            "  listed but now in the baseline: ${_now_present}\n"
            "  XBLAS routines in the sources, not listed: ${_unknown}\n"
            "  needed by the built drivers, absent, not listed: ${_unlisted}")
endif()
