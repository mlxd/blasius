# SPDX-License-Identifier: Apache-2.0
#
# blasius_wheel_rpath() from an installed BLASius package (the wheel's, or the
# build tree's module): configured once per INSTALL_DIR by
# tests/python/wheel_check.py, which reads the INSTALL_RPATH printed below, or
# expects configure to fail for a directory that climbs out of site-packages.
cmake_minimum_required(VERSION 3.24)
project(blasius_wheel_rpath_probe LANGUAGES C)

find_package(BLASius REQUIRED)

file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/probe.c "int blasius_wheel_rpath_probe(void) { return 0; }\n")
add_library(probe MODULE ${CMAKE_CURRENT_BINARY_DIR}/probe.c)
blasius_wheel_rpath(probe INSTALL_DIR "${PROBE_INSTALL_DIR}")
get_target_property(_rpath probe INSTALL_RPATH)
message(STATUS "BLASIUS_WHEEL_RPATH=[${_rpath}]")
