# SPDX-License-Identifier: Apache-2.0
#
# A parent project that takes BLASius in as a subproject.
# Driven by tests/subproject/subproject_check.cmake, once per way of getting
# BLASius:
#
#   BLASIUS_FROM=subdir    add_subdirectory(<BLASius source>)
#   BLASIUS_FROM=fetch     FetchContent_Declare(blasius SOURCE_DIR <BLASius source>)
#
# The parent owns names BLASius must not touch: its own `docs` target, its own
# `openblas` FetchContent dependency (a dummy local source tree, no network),
# and the unprefixed `ENABLE_TESTS` that BLASius used to read. It also sets
# BLASIUS_TESTS=ON and BLASIUS_ENABLE_LINT=ON: both must be ignored with one
# Warning.
#
# Install modes (driven by tests/subproject/install_check.cmake):
#   PARENT_INSTALL=ON  the parent installs parent_app, rpath $ORIGIN/../lib (@loader_path/../lib on macOS), so
#                      what BLASius installs beside it (BLASius_Runtime) is all
#                      the executable needs to run
#   BLASIUS_FIND_PIN   FetchContent_Declare(... FIND_PACKAGE_ARGS NAMES BLASius <pin>):
#                      an installed BLASius on CMAKE_PREFIX_PATH is used and
#                      nothing is built; with
#                      FETCHCONTENT_TRY_FIND_PACKAGE_MODE=NEVER it builds in place
cmake_minimum_required(VERSION 3.24)
project(blasius_subproject_parent LANGUAGES C)

set(BLASIUS_FROM "subdir" CACHE STRING "subdir | fetch")
set(BLASIUS_SRC "" CACHE PATH "BLASius source tree")
set(BLASIUS_FIND_PIN "" CACHE STRING "FIND_PACKAGE_ARGS version for the fetch form; empty: no FIND_PACKAGE_ARGS")
option(PARENT_INSTALL "install parent_app (rpath to ../lib)" OFF)

set(ENABLE_TESTS ON CACHE BOOL "the parent's own option, unrelated to BLASius")
set(BLASIUS_TESTS ON CACHE BOOL "a development-only option, ignored in a subproject")
set(BLASIUS_ENABLE_LINT ON CACHE BOOL "a development-only option, ignored in a subproject")

# The parent's own `docs` target: BLASius must not define one (or fail on it).
add_custom_target(docs COMMAND ${CMAKE_COMMAND} -E echo "parent docs target" VERBATIM)

# The parent's own `openblas` dependency, declared before BLASius so that a
# name clash would hand BLASius this dummy tree.
include(FetchContent)
include(GNUInstallDirs)
FetchContent_Declare(openblas SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/openblas_dummy)
FetchContent_MakeAvailable(openblas)

if(BLASIUS_FROM STREQUAL "subdir")
    add_subdirectory(${BLASIUS_SRC} blasius EXCLUDE_FROM_ALL)
elseif(BLASIUS_FROM STREQUAL "fetch")
    # EXCLUDE_FROM_ALL also drops BLASius's install() rules from the parent's
    # install, so a parent that installs BLASius's Runtime component leaves it out.
    if(PARENT_INSTALL)
        set(_exclude "")
    else()
        set(_exclude EXCLUDE_FROM_ALL)
    endif()
    if(BLASIUS_FIND_PIN)
        FetchContent_Declare(blasius SOURCE_DIR ${BLASIUS_SRC} ${_exclude}
                             FIND_PACKAGE_ARGS NAMES BLASius ${BLASIUS_FIND_PIN})
    else()
        FetchContent_Declare(blasius SOURCE_DIR ${BLASIUS_SRC} ${_exclude})
    endif()
    FetchContent_MakeAvailable(blasius)
else()
    message(FATAL_ERROR "BLASIUS_FROM must be subdir or fetch")
endif()

add_executable(parent_app main.c)
target_link_libraries(parent_app PRIVATE BLASius::blasius)

if(PARENT_INSTALL)
    set(_origin "$ORIGIN")
    if(APPLE)
        set(_origin "@loader_path")
    endif()
    set_target_properties(parent_app PROPERTIES INSTALL_RPATH "${_origin}/../${CMAKE_INSTALL_LIBDIR}")
    install(TARGETS parent_app RUNTIME DESTINATION bin)
endif()

enable_testing()
add_test(NAME parent_own_test COMMAND parent_app)
