# SPDX-License-Identifier: Apache-2.0
#
# BLASIUS_PRELOAD_SOURCES at configure time, run as
#
#   cmake -DSRC_DIR=<source> -DWORK_DIR=<scratch> [-DGENERATOR=<generator>] -P apple_configure_check.cmake
#
# Configures tests/preload/apple_configure, which declares the option through
# the main build's module, once per case:
#
#   Apple, default            -> `named`
#   Apple, `global`           -> fails, naming BLASIUS_PRELOAD_SOURCES
#   Apple, `named;global`     -> fails the same way
#   Apple, `named`            -> accepted
#   Linux, default            -> `named;global`
#   any, `bogus`              -> fails, naming BLASIUS_PRELOAD_SOURCES
foreach(v SRC_DIR WORK_DIR)
    if(NOT ${v})
        message(FATAL_ERROR "set -D${v}=")
    endif()
endforeach()

set(_project ${SRC_DIR}/tests/preload/apple_configure)
set(_failures 0)

# configure(<name> <system> <sources or "-" for the default> <expect: ok|fail> <regex>)
function(configure name system sources expect regex)
    set(dir ${WORK_DIR}/${name})
    file(REMOVE_RECURSE ${dir})
    set(args -S ${_project} -B ${dir} -DBLASIUS_SOURCE_DIR=${SRC_DIR} -DCMAKE_SYSTEM_NAME=${system})
    if(GENERATOR)
        # The main build's generator: the one a host is known to have.
        list(APPEND args -G "${GENERATOR}")
    endif()
    if(NOT sources STREQUAL "-")
        # Through an initial cache, so a list reaches the configure whole.
        file(WRITE ${WORK_DIR}/${name}.cmake "set(BLASIUS_PRELOAD_SOURCES \"${sources}\" CACHE STRING \"\")\n")
        list(APPEND args -C ${WORK_DIR}/${name}.cmake)
    endif()
    execute_process(COMMAND ${CMAKE_COMMAND} ${args} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    set(text "${out}${err}")
    set(ok TRUE)
    if(expect STREQUAL "ok" AND NOT rc EQUAL 0)
        set(ok FALSE)
    elseif(expect STREQUAL "fail" AND rc EQUAL 0)
        set(ok FALSE)
    endif()
    if(NOT text MATCHES "${regex}")
        set(ok FALSE)
    endif()
    if(ok)
        message(STATUS "pass: ${name} (${system}, '${sources}': ${expect})")
    else()
        message(STATUS "FAIL: ${name} (${system}, '${sources}'): expected ${expect} and /${regex}/, got rc=${rc}:\n${text}")
        math(EXPR n "${_failures} + 1")
        set(_failures ${n} PARENT_SCOPE)
    endif()
    file(REMOVE_RECURSE ${dir} ${WORK_DIR}/${name}.cmake)
endfunction()

configure(apple_default Darwin "-" ok "APPLE=1 BLASIUS_PRELOAD_SOURCES=named\n")
configure(apple_global Darwin "global" fail "BLASIUS_PRELOAD_SOURCES: `global` is not offered on Apple")
configure(apple_both Darwin "named;global" fail "BLASIUS_PRELOAD_SOURCES: `global` is not offered on Apple")
configure(apple_named Darwin "named" ok "BLASIUS_PRELOAD_SOURCES=named\n")
configure(linux_default Linux "-" ok "APPLE= BLASIUS_PRELOAD_SOURCES=named;global\n")
configure(bogus Linux "named;bogus" fail "BLASIUS_PRELOAD_SOURCES: 'bogus' is not a preload source")

if(_failures GREATER 0)
    message(FATAL_ERROR "${_failures} BLASIUS_PRELOAD_SOURCES configure case(s) failed")
endif()
