# SPDX-License-Identifier: Apache-2.0
#
# docs/FAILURES.md carries, per platform, the routines the Shipped baseline
# cannot serve. The build generates the list from the
# baseline's exports (src/mgr/unserved_list.cpp); this script keeps the
# committed copy honest:
#
#   cmake -DGENERATED=<built list> -DUSAGE=<docs/FAILURES.md> -DPLATFORM=<os-arch>
#         [-DREQUIRE=<routine;...>] [-DUPDATE=ON] -P BlasiusUnservedList.cmake
#
# The committed list for PLATFORM sits between the markers
#   <!-- unserved-list:PLATFORM -->  and  <!-- /unserved-list:PLATFORM -->
# Check mode (the default) fails when it differs from the generated list, or
# when a REQUIRE routine is missing from the generated list. With no block for
# PLATFORM it prints "no committed list" (the CTest skips). UPDATE=ON rewrites
# the block in place from the generated list.

foreach(_var IN ITEMS GENERATED USAGE PLATFORM)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "BlasiusUnservedList.cmake: ${_var} is required")
    endif()
endforeach()

file(READ "${GENERATED}" _generated)
string(STRIP "${_generated}" _generated)
foreach(_routine IN LISTS REQUIRE)
    string(FIND "${_generated}" "`${_routine}`" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "${_routine} is not in the generated list of routines the Shipped baseline "
                "cannot serve on ${PLATFORM} (${GENERATED}):\n${_generated}")
    endif()
endforeach()

file(READ "${USAGE}" _usage)
set(_open "<!-- unserved-list:${PLATFORM} -->")
set(_close "<!-- /unserved-list:${PLATFORM} -->")
string(FIND "${_usage}" "${_open}" _begin)
string(FIND "${_usage}" "${_close}" _end)
if(_begin EQUAL -1 OR _end EQUAL -1 OR _end LESS _begin)
    message("no committed list for ${PLATFORM} in ${USAGE}; add the markers ${_open} and ${_close} "
            "and rerun with -DUPDATE=ON. Generated:\n${_generated}")
    return()
endif()

string(LENGTH "${_open}" _open_len)
math(EXPR _body_begin "${_begin} + ${_open_len}")
math(EXPR _body_len "${_end} - ${_body_begin}")
string(SUBSTRING "${_usage}" ${_body_begin} ${_body_len} _committed)
string(STRIP "${_committed}" _committed)

if(UPDATE)
    string(SUBSTRING "${_usage}" 0 ${_body_begin} _head)
    string(SUBSTRING "${_usage}" ${_end} -1 _tail)
    file(WRITE "${USAGE}" "${_head}\n${_generated}\n${_tail}")
    message(STATUS "updated the ${PLATFORM} list in ${USAGE}")
elseif(NOT _committed STREQUAL _generated)
    message(FATAL_ERROR "the ${PLATFORM} list of routines the Shipped baseline cannot serve in ${USAGE} "
            "differs from the one generated from its exports (${GENERATED}). Rerun this script with -DUPDATE=ON "
            "(or `cmake --build <build> --target blasius_unserved_list_update`).\ncommitted:\n${_committed}\n"
            "generated:\n${_generated}")
else()
    message(STATUS "the ${PLATFORM} list in ${USAGE} matches the Shipped baseline's exports")
endif()
