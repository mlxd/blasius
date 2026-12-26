# SPDX-License-Identifier: Apache-2.0
#
# Out-of-tree consumer of an installed BLASius, driven by
# tests/package_check.cmake. Knows nothing about the BLASius source tree.
#
#   CONSUMER_VERSION  version passed to find_package(BLASius <ver> REQUIRED)
#   CONSUMER_MODE     exe (default) | sharedlib
cmake_minimum_required(VERSION 3.24)
project(blasius_consumer LANGUAGES C)

set(CONSUMER_VERSION "0.2" CACHE STRING "version requested from find_package")
set(CONSUMER_MODE "exe" CACHE STRING "exe | sharedlib")
set(CONSUMER_TEST_INCLUDE "" CACHE PATH "directory holding blasius_test_nocore.h")

find_package(BLASius ${CONSUMER_VERSION} REQUIRED)

if(CONSUMER_MODE STREQUAL "sharedlib")
    # A shared library that links BLASius: with a static libblasius it must not
    # re-export any BLASius symbol.
    add_library(consumer_lib SHARED lib.c)
    target_link_libraries(consumer_lib PRIVATE BLASius::blasius)
    set_target_properties(consumer_lib PROPERTIES C_VISIBILITY_PRESET hidden)
    # The same through the compat trampolines (standard names, settled at static
    # link time): no BLASius or standard name leaves the library either.
    add_library(consumer_compat_lib SHARED lib_compat.c)
    target_link_libraries(consumer_compat_lib PRIVATE BLASius::compat BLASius::blasius)
    set_target_properties(consumer_compat_lib PROPERTIES C_VISIBILITY_PRESET hidden)
    # A C program that dispatches: libblasius is C++, and a C link has no C++ runtime of its
    # own, so the package has to pass it on. Linking is the check.
    add_executable(consumer_c_program dot.c)
    target_link_libraries(consumer_c_program PRIVATE BLASius::blasius)
else()
    add_executable(consumer main.c)
    target_link_libraries(consumer PRIVATE BLASius::blasius)
    target_compile_definitions(consumer PRIVATE CONSUMER_EXPECTED_VERSION="${BLASIUS_VERSION_FULL}")
    # Source says cblas_ddot; the object must reference blasius_cblas_ddot.
    add_executable(consumer_dot dot.c)
    target_link_libraries(consumer_dot PRIVATE BLASius::blasius)
    # First call with nothing configured: dgemm at both widths.
    add_executable(consumer_first_call first_call.c)
    target_link_libraries(consumer_first_call PRIVATE BLASius::blasius)
    target_include_directories(consumer_first_call PRIVATE ${CONSUMER_TEST_INCLUDE})
    # The GPU library, where the package has it: a target of its own, without libblasius.
    if(TARGET BLASius::gpu)
        add_executable(consumer_gpu gpu.c)
        target_link_libraries(consumer_gpu PRIVATE BLASius::gpu)
    endif()
endif()
