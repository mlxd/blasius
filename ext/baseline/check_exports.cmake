# SPDX-License-Identifier: Apache-2.0
#
# Test (cmake -P): a Shipped baseline library exports only its API, under the
# width's mangling preset.
#
# Variables: NM, LIBRARY, PREFIX (e.g. blasius_lp64_), FORMAT (ELF|MACHO),
# SYMBOLS (optional: the exact list rename.cmake exported; the dynamic symbol
# table must match it name for name).

if(FORMAT STREQUAL "MACHO")
    set(_us "_")
    set(_dyn "")
else()
    set(_us "")
    set(_dyn "-D")
endif()

execute_process(COMMAND "${NM}" ${_dyn} -g --defined-only -P "${LIBRARY}"
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "nm failed on ${LIBRARY}: ${_err}")
endif()

string(REGEX MATCHALL "[^\n]+" _lines "${_out}")
set(_exported "")
set(_bad "")
foreach(_l IN LISTS _lines)
    if(NOT _l MATCHES "^([^ ]+) ([A-Za-z]) ")
        continue()
    endif()
    set(_sym "${CMAKE_MATCH_1}")
    if(_sym MATCHES "^${_us}${PREFIX}(.+)$")
        list(APPEND _exported "${PREFIX}${CMAKE_MATCH_1}")
    else()
        list(APPEND _bad "${_sym}")
    endif()
endforeach()

list(LENGTH _exported _n)
if(_bad)
    list(LENGTH _bad _nbad)
    message(FATAL_ERROR "${LIBRARY}: ${_nbad} exports without ${PREFIX}: ${_bad}")
endif()
if(_n LESS 1000)
    message(FATAL_ERROR "${LIBRARY}: only ${_n} ${PREFIX}* exports")
endif()

if(SYMBOLS)
    file(STRINGS "${SYMBOLS}" _want)
    list(SORT _want)
    list(SORT _exported)
    if(NOT _want STREQUAL _exported)
        list(LENGTH _want _nw)
        message(FATAL_ERROR "${LIBRARY}: ${_n} exports differ from the ${_nw} API names in ${SYMBOLS}")
    endif()
endif()

message(STATUS "${LIBRARY}: ${_n} exports, all ${PREFIX}*")
