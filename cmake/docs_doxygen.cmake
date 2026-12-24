# SPDX-License-Identifier: Apache-2.0
#
# Run Doxygen over BLASius's documentation comments with warnings as errors
# (script mode, run by the `blasius_doxygen` target and the docs.doxygen test
# from cmake/Docs.cmake).
#
#   cmake -DSRC_DIR=<source> -DGENERATED_DIR=<build>/generated -DOUT_DIR=<out> -DDOXYGEN=<doxygen>
#         -DMODE=target|test -P docs_doxygen.cmake
#
# docs/Doxyfile is the strict configuration for include/blasius/: every
# declaration documented, every parameter too, and any warning fails. This
# script runs it as checked in, with the generated redirect.h added, only sending
# the (unused) XML to <out>, and fails on the first warning. A missing doxygen fails the target and makes the
# test print BLASIUS_SKIP.
cmake_minimum_required(VERSION 3.24)

if(NOT DOXYGEN OR NOT EXISTS "${DOXYGEN}")
    if(MODE STREQUAL "test")
        message("BLASIUS_SKIP: no doxygen 1.14 or newer on PATH at configure time")
        return()
    endif()
    message(FATAL_ERROR "docs: no doxygen 1.14 or newer on PATH at configure time")
endif()

file(MAKE_DIRECTORY "${OUT_DIR}")
# @INCLUDE keeps docs/Doxyfile the one source of the settings; the lines after
# it add redirect.h, and move the output and the warning log into the build tree.
file(WRITE "${OUT_DIR}/Doxyfile"
     "@INCLUDE = \"${SRC_DIR}/docs/Doxyfile\"\n"
     "INPUT += \"${GENERATED_DIR}/include/blasius/redirect.h\"\n"
     "STRIP_FROM_PATH += \"${GENERATED_DIR}/include\"\n"
     "STRIP_FROM_INC_PATH += \"${GENERATED_DIR}/include\"\n"
     "OUTPUT_DIRECTORY = \"${OUT_DIR}\"\n"
     "WARN_LOGFILE = \"${OUT_DIR}/warnings.log\"\n")
execute_process(COMMAND "${DOXYGEN}" "${OUT_DIR}/Doxyfile"
                WORKING_DIRECTORY "${SRC_DIR}"
                RESULT_VARIABLE _rc)
file(READ "${OUT_DIR}/warnings.log" _warnings)
if(NOT _rc EQUAL 0 OR NOT _warnings STREQUAL "")
    message(FATAL_ERROR "docs: doxygen docs/Doxyfile reported warnings (exit ${_rc}):\n${_warnings}")
endif()
message(STATUS "docs: doxygen docs/Doxyfile: no warnings")
