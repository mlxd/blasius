# SPDX-License-Identifier: Apache-2.0
#
# Fortran runtime probe, built at configure time by lgpl_deps.cmake
# (try_compile): a shared library linked by the Fortran compiler, as the
# Fortran-flavour Shipped baseline is, so its dependency closure is the
# closure the baseline gets from the Fortran runtime.

cmake_minimum_required(VERSION 3.18)
project(blasius_fortran_probe LANGUAGES Fortran)

add_library(blasius_fortran_probe SHARED probe.f90)
set_target_properties(blasius_fortran_probe PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out
    LINKER_LANGUAGE Fortran)
