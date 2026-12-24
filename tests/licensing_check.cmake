# SPDX-License-Identifier: Apache-2.0
#
# Licensing checks, run by CTest as `cmake -P licensing_check.cmake` (label
# `licensing`, registered by cmake/Licensing.cmake).
#
#   -DMODE=reuse     `reuse lint` over the whole source tree must pass
#   -DMODE=untagged  `reuse lint` must reject an untagged file: a scratch REUSE
#                    project passes with only tagged files, then fails once an
#                    untagged one is added (guards the lint check itself)
#   -DMODE=install   the licence files install under share/licenses/blasius/
#   -DMODE=notice    NOTICE names the pinned OpenBLAS version and carries the
#                    LAPACK and LAPACKE licences of Reference-LAPACK byte
#                    for byte
#
#   -DSRC_DIR=<source>  -DREUSE=<path to the venv's reuse>
#   -DBUILD_DIR=<main build>  -DWORK_DIR=<scratch>  (modes untagged, install)
#   -DLAPACK_SRC=<Reference-LAPACK source tree>  (mode notice)
#
# Modes reuse and untagged print BLASIUS_SKIP, which the test reports as Skipped,
# when reuse is not installed in the tooling venv.
cmake_minimum_required(VERSION 3.24)

# `reuse lint` on ROOT; sets LINT_RC and LINT_OUT in the caller.
function(reuse_lint root)
    execute_process(COMMAND "${REUSE}" --root "${root}" lint --lines
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    set(LINT_RC "${rc}" PARENT_SCOPE)
    set(LINT_OUT "${out}${err}" PARENT_SCOPE)
endfunction()

if(MODE STREQUAL "reuse" OR MODE STREQUAL "untagged")
    if(NOT EXISTS "${REUSE}")
        message("BLASIUS_SKIP: reuse not found at ${REUSE}. Install it into the "
                "tooling venv (/usr/bin/python3 ${SRC_DIR}/tools/ci/bootstrap.py) "
                "or point BLASIUS_VENV at a venv that has it.")
        return()
    endif()
endif()

if(MODE STREQUAL "reuse")
    reuse_lint("${SRC_DIR}")
    if(NOT LINT_RC EQUAL 0)
        message(FATAL_ERROR "reuse lint failed (${LINT_RC}). Every file needs an "
                "SPDX-License-Identifier line or a REUSE.toml annotation:\n${LINT_OUT}")
    endif()
    message(STATUS "reuse lint: compliant")

elseif(MODE STREQUAL "untagged")
    set(proj "${WORK_DIR}/reuse-fixture")
    file(REMOVE_RECURSE "${proj}")
    file(MAKE_DIRECTORY "${proj}/LICENSES")
    file(COPY_FILE "${SRC_DIR}/LICENSES/Apache-2.0.txt" "${proj}/LICENSES/Apache-2.0.txt")
    file(WRITE "${proj}/tagged.c"
         "// SPDX-License-Identifier: Apache-2.0\n// SPDX-FileCopyrightText: fixture\nint tagged;\n")
    reuse_lint("${proj}")
    if(NOT LINT_RC EQUAL 0)
        message(FATAL_ERROR "fixture with only tagged files should pass reuse lint:\n${LINT_OUT}")
    endif()
    file(WRITE "${proj}/untagged.c" "int untagged;\n")
    reuse_lint("${proj}")
    if(LINT_RC EQUAL 0)
        message(FATAL_ERROR "reuse lint passed a tree with an untagged file:\n${LINT_OUT}")
    endif()
    if(NOT LINT_OUT MATCHES "untagged\\.c: no license identifier")
        message(FATAL_ERROR "reuse lint failed, but not on the untagged file:\n${LINT_OUT}")
    endif()
    message(STATUS "reuse lint rejects an untagged file")

elseif(MODE STREQUAL "install")
    set(prefix "${WORK_DIR}/licensing-prefix")
    file(REMOVE_RECURSE "${prefix}")
    execute_process(COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}"
                            --prefix "${prefix}" --component BLASius_Runtime
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "cmake --install failed (${rc}):\n${out}\n${err}")
    endif()
    set(dest "${prefix}/share/licenses/blasius")
    file(GLOB expected RELATIVE "${SRC_DIR}" "${SRC_DIR}/LICENSES/*.txt")
    list(LENGTH expected n)
    if(n EQUAL 0)
        message(FATAL_ERROR "no licence texts in ${SRC_DIR}/LICENSES")
    endif()
    list(APPEND expected LICENSE NOTICE)
    foreach(f IN LISTS expected)
        if(NOT EXISTS "${dest}/${f}")
            message(FATAL_ERROR "not installed: share/licenses/blasius/${f}")
        endif()
        file(SHA256 "${SRC_DIR}/${f}" want)
        file(SHA256 "${dest}/${f}" got)
        if(NOT want STREQUAL got)
            message(FATAL_ERROR "installed ${f} differs from the source copy")
        endif()
    endforeach()
    message(STATUS "licence files installed under share/licenses/blasius/: ${expected}")

elseif(MODE STREQUAL "notice")
    file(READ "${SRC_DIR}/NOTICE" notice)
    file(STRINGS "${SRC_DIR}/ext/baseline/openblas.pin" pin REGEX "^version=")
    string(REGEX REPLACE "^version=v?" "" version "${pin}")
    string(FIND "${notice}" "OpenBLAS ${version}\n" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "NOTICE does not name the pinned OpenBLAS ${version} "
                "(ext/baseline/openblas.pin); update its OpenBLAS section")
    endif()
    foreach(f IN ITEMS LICENSE LAPACKE/LICENSE)
        file(READ "${LAPACK_SRC}/${f}" text)
        string(FIND "${notice}" "${text}" at)
        if(at EQUAL -1)
            message(FATAL_ERROR "NOTICE does not reproduce Reference-LAPACK's ${f} verbatim")
        endif()
    endforeach()
    message(STATUS "NOTICE matches the OpenBLAS pin and Reference-LAPACK's licences")

else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()
