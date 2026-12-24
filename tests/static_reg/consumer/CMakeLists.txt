# SPDX-License-Identifier: Apache-2.0
#
# An out-of-tree Consumer that reaches a registration target through an
# intermediate static library (ADR 0003). Driven by
# tests/static_reg/consumer_check.cmake, once per way of getting BLASius:
#
#   BLASIUS_FROM=package   find_package of an installed BLASius
#   BLASIUS_FROM=subdir    add_subdirectory of the BLASius source
#   BLASIUS_FROM=fetch     FetchContent of the BLASius source
#
# `mid` is a static library that links BLASius::static_openblas_lp64 and the
# provider archive (whole-archive) PUBLIC; the executable links only `mid`.
# A registration object linked into `mid` as an archive member would never be
# pulled; the INTERFACE target carries the object to the final link instead.
cmake_minimum_required(VERSION 3.24)
project(blasius_static_consumer LANGUAGES C CXX)

set(BLASIUS_FROM "package" CACHE STRING "package | subdir | fetch")
set(BLASIUS_SRC "" CACHE PATH "BLASius source tree (subdir, fetch)")
set(FAKE_SRC "" CACHE FILEPATH "the fake static OpenBLAS source (tests/static_reg/fake_openblas.c)")

if(BLASIUS_FROM STREQUAL "package")
    find_package(BLASius 0.1 REQUIRED)
elseif(BLASIUS_FROM STREQUAL "subdir")
    add_subdirectory(${BLASIUS_SRC} blasius EXCLUDE_FROM_ALL)
elseif(BLASIUS_FROM STREQUAL "fetch")
    include(FetchContent)
    FetchContent_Declare(blasius SOURCE_DIR ${BLASIUS_SRC} EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(blasius)
else()
    message(FATAL_ERROR "BLASIUS_FROM must be package, subdir or fetch")
endif()

add_library(fakeprov STATIC ${FAKE_SRC})
target_compile_definitions(fakeprov PRIVATE FX_TAG=4)
set_target_properties(fakeprov PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(mid STATIC mid.c)
target_link_libraries(mid PUBLIC
        BLASius::static_openblas_lp64 "$<LINK_LIBRARY:WHOLE_ARCHIVE,fakeprov>" BLASius::blasius)

add_executable(app main.c)
target_link_libraries(app PRIVATE mid ${CMAKE_DL_LIBS})
