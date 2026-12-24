# SPDX-License-Identifier: Apache-2.0
#
# Test (cmake -P): the OpenMP runtime a Shipped baseline library links.
# BLASIUS_BASELINE_THREADING=openmp links the C compiler's own runtime, so the
# library carries a DT_NEEDED on it: libgomp for the gnu family (GCC), libomp
# for llvm (clang), libiomp5 for intel. The pthreads and serial variants
# (family none) need no OpenMP runtime at all. The family is the one the build
# recorded, which the run time also reports (ADR 0001), so this ties the
# reported family to the linked library.
#
# Variables:
#   LIBRARY   a built baseline library (ELF)
#   READELF   readelf or llvm-readelf
#   FAMILY    the recorded OpenMP family: none, gnu, llvm or intel

cmake_minimum_required(VERSION 3.18)

foreach(_var IN ITEMS LIBRARY READELF FAMILY)
    if(NOT ${_var})
        message(FATAL_ERROR "check_openmp_runtime.cmake: ${_var} is not set")
    endif()
endforeach()

execute_process(COMMAND ${READELF} -d "${LIBRARY}"
                OUTPUT_VARIABLE _out ERROR_VARIABLE _err RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "${READELF} -d ${LIBRARY} failed (${_rc}): ${_err}")
endif()
# Square brackets would make list elements of the names: swap them (as closure.cmake does).
string(REGEX REPLACE "\\[([^ \t\r\n]*)\\]" "<\\1>" _out "${_out}")
string(REGEX MATCHALL "\\(NEEDED\\)[ \t]+Shared library: <[^ \t\r\n]+>" _needed "${_out}")
list(TRANSFORM _needed REPLACE "^.*<" "")
list(TRANSFORM _needed REPLACE ">$" "")
message("${LIBRARY}: DT_NEEDED ${_needed}; OpenMP family ${FAMILY}")

set(_runtimes "^lib(gomp|omp|omp5|iomp5)\\.so")
set(_found "")
foreach(_lib IN LISTS _needed)
    if(_lib MATCHES "${_runtimes}")
        list(APPEND _found ${_lib})
    endif()
endforeach()

if(FAMILY STREQUAL "none")
    if(_found)
        message(FATAL_ERROR "a baseline of OpenMP family none needs an OpenMP runtime: ${_found}")
    endif()
    return()
endif()

if(FAMILY STREQUAL "gnu")
    set(_expect "^libgomp\\.so")
elseif(FAMILY STREQUAL "llvm")
    set(_expect "^lib(omp|omp5)\\.so")
elseif(FAMILY STREQUAL "intel")
    set(_expect "^libiomp5\\.so")
else()
    message(FATAL_ERROR "unknown OpenMP family '${FAMILY}'")
endif()
list(LENGTH _found _count)
if(NOT _count EQUAL 1)
    message(FATAL_ERROR "expected one OpenMP runtime in DT_NEEDED, found ${_count}: '${_found}'")
endif()
if(NOT _found MATCHES "${_expect}")
    message(FATAL_ERROR "OpenMP family ${FAMILY} expects a DT_NEEDED matching ${_expect}, found ${_found}")
endif()
