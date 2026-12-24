# SPDX-License-Identifier: Apache-2.0
#
# Static link test driver, run by CTest as `cmake -P`.
#
#   -DMODE=run      run CMD with ENV (NAME=VALUE items) under EMULATOR
#                   (optional); it must exit 0 and its combined output must
#                   match every regex in EXPECT
#   -DMODE=exports  `NM -D --defined-only LIB` must define none of HIDDEN, and
#                   every one of EXPORTED
#
# Every list argument separates its items with '|', not ';': add_test would
# split a ';' list into separate arguments.
cmake_minimum_required(VERSION 3.24)

foreach(_var IN ITEMS CMD ENV EXPECT EMULATOR HIDDEN EXPORTED)
    string(REPLACE "|" ";" ${_var} "${${_var}}")
endforeach()

if(MODE STREQUAL "run")
    execute_process(COMMAND ${CMAKE_COMMAND} -E env ${ENV} ${EMULATOR} ${CMD}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    set(all "${out}\n${err}")
    message("${all}")
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "exit ${rc}: ${CMD}")
    endif()
    foreach(re IN LISTS EXPECT)
        if(NOT all MATCHES "${re}")
            message(FATAL_ERROR "expected /${re}/ in the output of ${CMD}")
        endif()
    endforeach()
elseif(MODE STREQUAL "exports")
    execute_process(COMMAND ${NM} -D --defined-only ${LIB} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "nm failed (${rc}): ${err}")
    endif()
    string(REPLACE "\n" ";" lines "${out}")
    set(names "")
    foreach(line IN LISTS lines)
        if(line MATCHES "^[0-9a-fA-F]+ [A-Za-z] ([^ @]+)")
            list(APPEND names "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    foreach(name IN LISTS HIDDEN)
        if(name IN_LIST names)
            message(FATAL_ERROR "${LIB} exports the provider's ${name}")
        endif()
    endforeach()
    foreach(name IN LISTS EXPORTED)
        if(NOT name IN_LIST names)
            message(FATAL_ERROR "${LIB} does not export ${name}")
        endif()
    endforeach()
    message("${LIB}: none of [${HIDDEN}] exported; [${EXPORTED}] exported")
else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()
