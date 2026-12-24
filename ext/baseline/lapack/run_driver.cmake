# SPDX-License-Identifier: Apache-2.0
#
# Run one reference LAPACK test driver on one input file and report pass/fail
# (cmake -P script).
#
# The drivers exit 0 whatever they find, so the verdict comes from the output,
# the way the netlib summary script reads it. Each of these is one problem:
#   - a "N out of M tests failed to pass the threshold" line with N > 0,
#   - an "illegal" or " INFO" line (a wrong error exit),
#   - a line containing FAILED (the DMD drivers),
#   - a non-zero exit status ("exit status <status>"),
#   - no "End of tests" / "Test completed" line ("no end-of-tests line").
# Lines are compared with runs of blanks collapsed to one space.
#
# Known failures: KNOWN names a list (known_failures/<platform>/<flavour>.txt)
# of "<run> <problem>" lines, <run> being RUN_KEY (<driver>_<input>, the same
# for both widths). The run fails only on a problem that is not listed for it.
# "<run> crash" lists a run that dies (non-zero exit or no end-of-tests line):
# where such a run dies, and what it prints first, varies from run to run (the
# C_LAPACK ?laghe/cdotc_ ABI mismatch reads stack garbage), so once it has
# crashed every problem in its output counts as known.
# "<run> unstable" lists a run whose problems vary from run to run and between
# widths without it necessarily crashing (the same stack garbage reaching the
# numerics, linux-aarch64 C_LAPACK): every problem in its output counts as known.
# A listed problem that no longer happens is reported, not failed: the gate
# fails on new failures only, and the list is trimmed by hand.
#
# The run's core limit is zero (a crash must not wait for the system core handler).
#
# Variables: DRIVER (executable), INPUT (input file), WORK_DIR (scratch
# directory the driver may write its own files into), NAME (for messages),
# RUN_KEY (<driver>_<input>), KNOWN (optional known-failure list),
# EMULATOR (optional, ;-list, e.g. qemu-aarch64-static;-L;/sysroot).

cmake_minimum_required(VERSION 3.18)

foreach(_v DRIVER INPUT WORK_DIR NAME)
    if(NOT ${_v})
        message(FATAL_ERROR "run_driver.cmake: ${_v} is required")
    endif()
endforeach()

# tests.cmake passes the emulator command |-separated.
string(REPLACE "|" ";" EMULATOR "${EMULATOR}")

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(_out "${WORK_DIR}/output.txt")

string(TIMESTAMP _t0 "%s")
execute_process(
    COMMAND sh -c "ulimit -c 0; exec \"$@\"" sh ${EMULATOR} "${DRIVER}"
    WORKING_DIRECTORY "${WORK_DIR}"
    INPUT_FILE "${INPUT}"
    OUTPUT_FILE "${_out}"
    ERROR_FILE "${WORK_DIR}/stderr.txt"
    RESULT_VARIABLE _rc)
string(TIMESTAMP _t1 "%s")
math(EXPR _secs "${_t1} - ${_t0}")

file(READ "${_out}" _text)
file(READ "${WORK_DIR}/stderr.txt" _err)

# One problem string per offending line, blanks collapsed, so the list file is
# stable against the drivers' column alignment.
macro(_add_problem _line)
    string(REGEX REPLACE "[ \t]+" " " _p "${_line}")
    string(STRIP "${_p}" _p)
    list(APPEND _problems "${_p}")
endmacro()

set(_failed 0)
set(_run 0)
set(_problems "")
string(REGEX MATCHALL "[^\n]*out of[^\n]*" _out_of "${_text}")
foreach(_l IN LISTS _out_of)
    if(_l MATCHES "([0-9]+) out of")
        math(EXPR _failed "${_failed} + ${CMAKE_MATCH_1}")
        if(CMAKE_MATCH_1 GREATER 0)
            _add_problem("${_l}")
        endif()
    endif()
endforeach()
string(REGEX MATCHALL "[0-9]+ tests run\\)" _runs "${_text}")
foreach(_l IN LISTS _runs)
    if(_l MATCHES "^([0-9]+) tests")
        math(EXPR _run "${_run} + ${CMAKE_MATCH_1}")
    endif()
endforeach()
string(REGEX MATCHALL "[^\n]*([Ii]llegal| INFO|FAILED)[^\n]*" _bad "${_text}")
foreach(_l IN LISTS _bad)
    _add_problem("${_l}")
endforeach()
if(NOT _rc EQUAL 0)
    _add_problem("exit status ${_rc}")
endif()
# Most drivers end with "End of tests"; the DMD drivers say "Test completed".
if(NOT _text MATCHES "End of tests|Test completed")
    _add_problem("no end-of-tests line")
endif()
list(REMOVE_DUPLICATES _problems)

# Split the problems into known (listed for this run) and new.
set(_known "")
if(KNOWN AND RUN_KEY)
    file(STRINGS "${KNOWN}" _klines REGEX "^[^#]")
    foreach(_k IN LISTS _klines)
        string(REGEX REPLACE "[ \t]+" " " _k "${_k}")
        string(STRIP "${_k}" _k)
        if(_k MATCHES "^([^ ]+) (.+)$" AND CMAKE_MATCH_1 STREQUAL RUN_KEY)
            list(APPEND _known "${CMAKE_MATCH_2}")
        endif()
    endforeach()
endif()
set(_crashed 0)
if(NOT _rc EQUAL 0 OR NOT _text MATCHES "End of tests|Test completed")
    set(_crashed 1)
endif()
set(_new "")
set(_seen "")
if(_crashed AND "crash" IN_LIST _known)
    list(APPEND _seen crash)
endif()
if(_problems AND "unstable" IN_LIST _known)
    list(APPEND _seen unstable)
endif()
foreach(_p IN LISTS _problems)
    if(_p IN_LIST _known OR "crash" IN_LIST _seen OR "unstable" IN_LIST _seen)
        list(APPEND _seen "${_p}")
    else()
        list(APPEND _new "${_p}")
    endif()
endforeach()
foreach(_k IN LISTS _known)
    if(NOT _k IN_LIST _seen)
        message(STATUS "${NAME}: known failure not seen, remove it from ${KNOWN}: ${RUN_KEY} ${_k}")
    endif()
endforeach()
list(LENGTH _seen _nseen)

message(STATUS "${NAME}: ${_run} tests run, ${_failed} failed, ${_nseen} known problem(s), ${_secs} s")
if(_new)
    string(LENGTH "${_text}" _len)
    if(_len GREATER 6000)
        string(SUBSTRING "${_text}" 0 3000 _head)
        math(EXPR _from "${_len} - 3000")
        string(SUBSTRING "${_text}" ${_from} 3000 _tail)
        set(_text "${_head}\n[...]\n${_tail}")
    endif()
    list(JOIN _new "\n  ${RUN_KEY} " _list)
    message("---- output (${_out}) ----\n${_text}\n---- stderr ----\n${_err}")
    message(FATAL_ERROR "${NAME} FAILED, new problem(s) not in the known-failure list"
            " ${KNOWN}:\n  ${RUN_KEY} ${_list}")
endif()
