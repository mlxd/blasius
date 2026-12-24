# SPDX-License-Identifier: Apache-2.0
#
# Catch2 test discovery with list-valued test properties.
#
#   blasius_catch_discover_tests(<target> [TEST_SPEC <spec>] [TEST_PREFIX <prefix>]
#                                [LABELS <label>...] [ENVIRONMENT <VAR=value>...])
#
# TEST_SPEC and TEST_PREFIX go to catch_discover_tests unchanged. Labels and
# environment entries are plain list elements: `LABELS config swap` and
# `LABELS "config;swap"` mean the same. An entry cannot hold a `;`.
#
# Why not catch_discover_tests(<target> PROPERTIES LABELS "config;swap")?
# Catch2 hands PROPERTIES through several CMake list expansions on the way to
# the generated test file, and each one splits on `;`. CTest then sees
# `LABELS config` and a property named `swap`, with no error: the test drops
# out of `ctest -L swap`, and ENVIRONMENT "A=1;B=2" runs it without B. A `\;`
# survives one expansion only, so escaping cannot carry a list through.
#
# Catch2's TEST_LIST cannot carry the list either: several test names hold a
# `;`, and a CMake list splits them. So this helper keeps the list out of
# Catch2's hands. It passes one placeholder property (no `;`), and a second
# POST_BUILD step, which runs after Catch2's discovery, replaces the
# placeholder in Catch2's generated test file with the real LABELS and
# ENVIRONMENT as bracket arguments, read from a file written at configure time.
# Every set_tests_properties call Catch2 wrote then carries the whole lists.
#
# Catch2's default SKIP_RETURN_CODE 4 (a Catch2 SKIP) and POST_BUILD discovery
# stay as they are. tests/ctest_properties (the ctest_properties test) fails on
# any test whose list property was flattened, or whose placeholder was left.
#
# Run as a script (cmake -P), this file is that POST_BUILD step:
#   cmake -DTESTS_FILE=<Catch2 _tests.cmake> -DPROPERTIES_FILE=<file> -P BlasiusCatch.cmake

# The placeholder property: a name and a value of plain characters, which
# Catch2 writes unquoted, separated by one space.
set(_blasius_catch_placeholder BLASIUS_CATCH_PROPERTIES placeholder)
string(JOIN " " _blasius_catch_placeholder_text ${_blasius_catch_placeholder})

if(CMAKE_SCRIPT_MODE_FILE)
    file(READ "${TESTS_FILE}" _tests)
    file(READ "${PROPERTIES_FILE}" _properties)
    string(FIND "${_tests}" "${_blasius_catch_placeholder_text}" _at)
    string(FIND "${_tests}" "add_test(" _any_test)
    if(_at EQUAL -1 AND NOT _any_test EQUAL -1)
        message(FATAL_ERROR "BlasiusCatch: no '${_blasius_catch_placeholder_text}' in ${TESTS_FILE}; "
                            "has Catch2 changed how it writes PROPERTIES?")
    endif()
    string(REPLACE "${_blasius_catch_placeholder_text}" "${_properties}" _tests "${_tests}")
    file(WRITE "${TESTS_FILE}" "${_tests}")
    return()
endif()

include_guard(GLOBAL)
include(Catch)

function(blasius_catch_discover_tests target)
    # ${ARGN}, not PARSE_ARGV: flattening a quoted "a;b" into two elements is
    # wanted here, so both spellings of a list mean the same.
    cmake_parse_arguments(A "" "TEST_SPEC;TEST_PREFIX" "LABELS;ENVIRONMENT" ${ARGN})
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "blasius_catch_discover_tests(${target}): unexpected arguments: ${A_UNPARSED_ARGUMENTS}")
    endif()

    set(forward "")
    foreach(opt IN ITEMS TEST_SPEC TEST_PREFIX)
        if(DEFINED A_${opt})
            list(APPEND forward ${opt} "${A_${opt}}")
        endif()
    endforeach()

    set(properties "")
    foreach(prop IN ITEMS LABELS ENVIRONMENT)
        if(A_${prop})
            string(APPEND properties " ${prop} [==[${A_${prop}}]==]")
        endif()
    endforeach()
    if(NOT properties)
        catch_discover_tests(${target} ${forward})
        return()
    endif()
    string(STRIP "${properties}" properties)

    # The rewrite runs as a POST_BUILD step; PRE_TEST discovery writes the test
    # file at `ctest` time, after it, and would leave the placeholder in.
    if(CMAKE_CATCH_DISCOVER_TESTS_DISCOVERY_MODE STREQUAL "PRE_TEST")
        message(FATAL_ERROR "blasius_catch_discover_tests(${target}): needs POST_BUILD discovery, "
                            "not CMAKE_CATCH_DISCOVER_TESTS_DISCOVERY_MODE=PRE_TEST")
    endif()

    catch_discover_tests(${target} ${forward} PROPERTIES ${_blasius_catch_placeholder})

    # Catch2 names its generated file after its include file, the one it just
    # appended to TEST_INCLUDE_FILES: <target>-<hash>_include.cmake / _tests.cmake.
    get_property(includes DIRECTORY PROPERTY TEST_INCLUDE_FILES)
    list(GET includes -1 catch_include)
    if(NOT catch_include MATCHES "/${target}-[0-9a-f]+_include\\.cmake$")
        message(FATAL_ERROR "blasius_catch_discover_tests(${target}): unexpected Catch2 include file ${catch_include}")
    endif()
    string(REGEX REPLACE "_include\\.cmake$" "_tests.cmake" catch_tests "${catch_include}")

    # Named after Catch2's file, so that two calls for one target keep their own properties.
    string(REGEX REPLACE "_tests\\.cmake$" "-blasius-properties.txt" properties_file "${catch_tests}")
    file(WRITE "${properties_file}" "${properties}")
    # The hash puts the properties into the build command, so changing them
    # relinks the target and reruns both discovery steps (as Catch2's own
    # -D TEST_PROPERTIES does); the file alone would leave a stale test file.
    string(SHA1 properties_hash "${properties}")
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -D "TESTS_FILE=${catch_tests}" -D "PROPERTIES_FILE=${properties_file}"
                -D "PROPERTIES_SHA1=${properties_hash}"
                -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
        VERBATIM)
endfunction()
