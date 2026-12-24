# SPDX-License-Identifier: Apache-2.0
#
# Enumerate the reference LAPACK test drivers (cmake -P script).
#
# OpenBLAS ships the netlib TESTING tree with its own CMake files that list,
# per driver, the Fortran sources (LIN/CMakeLists.txt, EIG/CMakeLists.txt) and,
# per input file, which driver runs it (TESTING/CMakeLists.txt). Rather than
# copy those lists, this script reads them: the two source-list files are
# executed with the commands that would build something turned into recorders.
# It writes a manifest that lapack/tests.cmake includes, so a pin bump needs no
# list edits.
#
# Variables: TESTING_DIR (lapack-netlib/TESTING), OUTPUT (manifest to write).
#
# Manifest variables:
#   BLASIUS_LAPACK_DRIVERS                  every driver name
#   BLASIUS_LAPACK_<driver>_SOURCES         its sources, relative to TESTING_DIR
#   BLASIUS_LAPACK_RUNS                     "<driver>|<input file>" pairs

cmake_minimum_required(VERSION 3.18)

foreach(_v TESTING_DIR OUTPUT)
    if(NOT ${_v})
        message(FATAL_ERROR "enumerate.cmake: ${_v} is required")
    endif()
endforeach()

# Every precision, no XBLAS: the variant the Shipped baseline can link (the
# XBLAS routines are absent from it, see lapack/known_absent.txt).
set(BUILD_SINGLE ON)
set(BUILD_DOUBLE ON)
set(BUILD_COMPLEX ON)
set(BUILD_COMPLEX16 ON)
set(USE_XBLAS OFF)

set(_drivers "")

# These shadow the built-in commands for the rest of this script. Results go
# to the caller's scope: the macros in the netlib files expand at file scope.
function(add_executable name)
    set(_drivers_next ${_drivers} ${name})
    set(_drivers "${_drivers_next}" PARENT_SCOPE)
    set(_srcs "")
    foreach(_s IN LISTS ARGN)
        list(APPEND _srcs "${_cur_dir}/${_s}")
    endforeach()
    set(_src_${name} "${_srcs}" PARENT_SCOPE)
endfunction()
function(target_link_libraries)
endfunction()

foreach(_dir LIN EIG)
    set(_cur_dir ${_dir})
    include(${TESTING_DIR}/${_dir}/CMakeLists.txt)
endforeach()

set(_manifest "set(BLASIUS_LAPACK_DRIVERS \"${_drivers}\")\n")
foreach(_d IN LISTS _drivers)
    string(APPEND _manifest "set(BLASIUS_LAPACK_${_d}_SOURCES \"${_src_${_d}}\")\n")
endforeach()

# add_lapack_test(<output> <input> <driver>), also inside if(BUILD_*) blocks.
file(STRINGS ${TESTING_DIR}/CMakeLists.txt _lines REGEX "^[ \t]*add_lapack_test\\(")
set(_runs "")
foreach(_l IN LISTS _lines)
    if(_l MATCHES "add_lapack_test\\([^ ]+ +([^ ]+) +([^ )]+)\\)")
        if(EXISTS ${TESTING_DIR}/${CMAKE_MATCH_1})
            list(APPEND _runs "${CMAKE_MATCH_2}|${CMAKE_MATCH_1}")
        endif()
    endif()
endforeach()
string(APPEND _manifest "set(BLASIUS_LAPACK_RUNS \"${_runs}\")\n")

file(WRITE ${OUTPUT} "${_manifest}")
list(LENGTH _drivers _nd)
list(LENGTH _runs _nr)
message(STATUS "enumerate.cmake: ${_nd} drivers, ${_nr} runs")
