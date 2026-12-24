# SPDX-License-Identifier: Apache-2.0
#
# Test (cmake -P): the x86_64 TARGET floor and the DYNAMIC_ARCH core list of the
# Shipped baseline.
#
# TARGET=NEHALEM compiles OpenBLAS's common code for x86-64-v2, so the nested
# build's config.h, which getarch writes for the TARGET, must not claim the
# build host's AVX, AVX2 or FMA3. DYNAMIC_ARCH still carries one kernel table
# (gotoblas_<CORE>, a data symbol, local after the rename) per core of
# OpenBLAS's default list, picked at run time.
#
# Variables (either or both):
#   CONFIG_H   a nested build's config.h: must define none of HAVE_AVX,
#              HAVE_AVX2, HAVE_FMA3
#   LIBRARY    a built baseline library, read with NM...
#   NM         ...for its gotoblas_<CORE> data symbols, which must include...
#   CORES      ...each core of this |-list

cmake_minimum_required(VERSION 3.18)

if(NOT CONFIG_H AND NOT LIBRARY)
    message(FATAL_ERROR "check_target_floor.cmake: give CONFIG_H and/or LIBRARY")
endif()

if(CONFIG_H)
    file(STRINGS "${CONFIG_H}" _have REGEX "^#define (HAVE_[A-Z0-9_]+|CORE_[A-Z0-9_]+)")
    string(REPLACE "#define " "" _have "${_have}")
    message("${CONFIG_H}: ${_have}")
    foreach(_isa IN ITEMS HAVE_AVX HAVE_AVX2 HAVE_FMA3)
        if(_isa IN_LIST _have)
            message(FATAL_ERROR "check_target_floor.cmake: ${CONFIG_H} defines ${_isa}: the "
                    "common code is built for the build host's ISA, not the TARGET floor")
        endif()
    endforeach()
endif()

if(LIBRARY)
    execute_process(COMMAND ${NM} "${LIBRARY}" RESULT_VARIABLE _rc
                    OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "check_target_floor.cmake: ${NM} ${LIBRARY} failed: ${_err}")
    endif()
    string(REGEX MATCHALL "[dD] gotoblas_[A-Z0-9]+\n" _tables "${_out}")
    string(REGEX REPLACE "[dD] gotoblas_([A-Z0-9]+)\n" "\\1" _built "${_tables}")
    message("${LIBRARY}: DYNAMIC_ARCH kernel tables: ${_built}")
    string(REPLACE "|" ";" _cores "${CORES}")
    foreach(_core IN LISTS _cores)
        if(NOT _core IN_LIST _built)
            message(FATAL_ERROR "check_target_floor.cmake: ${LIBRARY} has no kernel table "
                    "for ${_core}, which OpenBLAS's default DYNAMIC_LIST includes")
        endif()
    endforeach()
endif()
