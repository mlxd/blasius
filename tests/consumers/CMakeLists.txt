# SPDX-License-Identifier: Apache-2.0
#
# Consumer-equivalence tests: stand-ins that consume an installed BLASius
# through the two binding patterns of docs/findings/consumer-call-patterns.md:
# `linked` (own prototypes, undefined blasius_ names bound at link time) and
# `loaded` (dlopen/dlsym at run time). See docs/CONSUMER_STANDINS.md. CTest
# label `consumer`.
#
# This file only registers tests. The stand-ins themselves are the out-of-tree
# projects linked/ and loaded/ (CMake route, here: consumers.*) and the
# hand-linked wheel route (wheel_route.py, registered in tests/python as
# python.consumers_*, labels python and consumer).
#
# BLASIUS_CONSUMER_COMPARE_LIB: the independent LP64 provider of the optional
# comparison (plain cblas_/LAPACKE_ names and Fortran ?heev_), default system
# OpenBLAS; when the file is absent the comparison is skipped.

set(BLASIUS_CONSUMER_COMPARE_LIB "/usr/lib/libopenblas.so.0" CACHE FILEPATH
    "Independent LP64 provider for the Consumer stand-ins' optional comparison (skipped when absent)")

# The meson and pkg-config route (consumers.meson.*, tests/consumers/meson). It
# takes a shared or a static libblasius, so it comes before the CMake route's
# shared-only guard below.
add_subdirectory(meson)

# The CMake route needs the shared library, the CMake install layout and a
# provider to compute with (the Shipped baseline).
if(NOT UNIX OR CMAKE_CROSSCOMPILING OR NOT BLASIUS_SHARED OR BLASIUS_WHEEL_LAYOUT
   OR BLASIUS_BASELINE_LINK STREQUAL "none")
    return()
endif()

# The stand-ins take the main build's flags, so a sanitised libblasius links.
# One check comes off: like real Consumers, the stand-ins declare the routines
# themselves (copied CBLAS enum parameters in `linked`, std::complex pointers
# through dlsym in `loaded`). Those declarations have the same ABI as
# libblasius's definitions but a different function type. When both sides are
# built with Clang's -fsanitize=function (part of `undefined`), every call
# through a pointer reports that mismatch, though the call is sound
# (docs/API_C.md "Declaring the routines yourself"). A real Consumer picks its
# own sanitizer flags; the stand-ins turn this check off and keep the rest, and
# consumers_check.cmake fails on any report that remains.
set(_consumer_c_flags "${CMAKE_C_FLAGS}")
set(_consumer_cxx_flags "${CMAKE_CXX_FLAGS}")
if(CMAKE_C_COMPILER_ID MATCHES "Clang" AND CMAKE_C_FLAGS MATCHES "-fsanitize=")
    string(APPEND _consumer_c_flags " -fno-sanitize=function")
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_FLAGS MATCHES "-fsanitize=")
    string(APPEND _consumer_cxx_flags " -fno-sanitize=function")
endif()

set(_prefix ${CMAKE_CURRENT_BINARY_DIR}/prefix)
set(_common -DSRC_DIR=${PROJECT_SOURCE_DIR}
            -DBUILD_DIR=${PROJECT_BINARY_DIR}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}
            -DPREFIX=${_prefix}
            -DEXPECT_SONAME=$<TARGET_SONAME_FILE_NAME:blasius>
            -DCOMPARE_LIB=${BLASIUS_CONSUMER_COMPARE_LIB}
            -DCC=${CMAKE_C_COMPILER} -DCXX=${CMAKE_CXX_COMPILER}
            "-DCONSUMER_C_FLAGS=${_consumer_c_flags}" "-DCONSUMER_CXX_FLAGS=${_consumer_cxx_flags}"
            "-DCONSUMER_LINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}")
set(_script ${CMAKE_CURRENT_SOURCE_DIR}/consumers_check.cmake)

add_test(NAME consumers.install COMMAND ${CMAKE_COMMAND} ${_common} -DMODE=install -P ${_script})
set_tests_properties(consumers.install PROPERTIES FIXTURES_SETUP blasius_consumers_prefix LABELS consumer)
foreach(_mode IN ITEMS linked loaded)
    add_test(NAME consumers.${_mode}_cmake COMMAND ${CMAKE_COMMAND} ${_common} -DMODE=${_mode} -P ${_script})
    set_tests_properties(consumers.${_mode}_cmake PROPERTIES
                         FIXTURES_REQUIRED blasius_consumers_prefix LABELS consumer)
endforeach()
