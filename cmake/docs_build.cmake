# SPDX-License-Identifier: Apache-2.0
#
# Build the documentation site with warnings as errors (script mode, run by
# the `blasius_docs` target and the docs.build test from cmake/Docs.cmake).
#
#   cmake -DSRC_DIR=<source> -DOUT_DIR=<out> -DSPHINX=<sphinx-build>
#         -DDOXYGEN=<doxygen> -DVERSION=<x.y.z> -DMODE=target|test -P docs_build.cmake
#
# Writes <out>/html (the site), <out>/doctrees and <out>/doxygen and
# <out>/doxygen-internals (the XML). The target also packs the site as
# <out>/blasius-docs-<version>.tar.gz, one top-level directory
# blasius-docs-<version>/ to serve from any path.
# Both modes fail on a root-relative link (href="/..." or src="/..."): the site
# links relatively, so it works under any path prefix.
# A missing tool fails the target, and makes the test print BLASIUS_SKIP.
cmake_minimum_required(VERSION 3.24)

set(_missing "")
if(NOT EXISTS "${SPHINX}")
    string(APPEND _missing " sphinx-build (looked for ${SPHINX}; install the docs "
           "toolchain with /usr/bin/python3 ${SRC_DIR}/tools/ci/bootstrap.py)")
endif()
if(NOT DOXYGEN OR NOT EXISTS "${DOXYGEN}")
    string(APPEND _missing " doxygen 1.14 or newer (not on PATH at configure time)")
endif()
if(_missing)
    if(MODE STREQUAL "test")
        message("BLASIUS_SKIP: missing${_missing}")
        return()
    endif()
    message(FATAL_ERROR "docs: missing${_missing}")
endif()

set(ENV{DOXYGEN} "${DOXYGEN}")
execute_process(
    COMMAND "${SPHINX}" -b html -W --keep-going -q
            -d "${OUT_DIR}/doctrees" "${SRC_DIR}/docs" "${OUT_DIR}/html"
    RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "docs: sphinx-build failed (${_rc})")
endif()

# Relative links only: a root-relative one breaks when the site is served from
# a subdirectory.
file(GLOB_RECURSE _pages "${OUT_DIR}/html/*.html")
set(_absolute "")
foreach(_page IN LISTS _pages)
    file(STRINGS "${_page}" _hits REGEX "(href|src)=\"/[^/]")
    if(_hits)
        file(RELATIVE_PATH _rel "${OUT_DIR}/html" "${_page}")
        list(APPEND _absolute "${_rel}")
    endif()
endforeach()
if(_absolute)
    list(JOIN _absolute ", " _absolute)
    message(FATAL_ERROR "docs: root-relative links (href=\"/...\") in: ${_absolute}")
endif()
message(STATUS "docs: ${OUT_DIR}/html/index.html")

if(MODE STREQUAL "target")
    set(_name "blasius-docs-${VERSION}")
    set(_stage "${OUT_DIR}/tarball")
    file(REMOVE_RECURSE "${_stage}")
    file(COPY "${OUT_DIR}/html/" DESTINATION "${_stage}/${_name}" PATTERN ".buildinfo" EXCLUDE)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E tar czf "${OUT_DIR}/${_name}.tar.gz" "${_name}"
                    WORKING_DIRECTORY "${_stage}" RESULT_VARIABLE _rc)
    file(REMOVE_RECURSE "${_stage}")
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "docs: packing ${OUT_DIR}/${_name}.tar.gz failed (${_rc})")
    endif()
    message(STATUS "docs: ${OUT_DIR}/${_name}.tar.gz")
endif()
