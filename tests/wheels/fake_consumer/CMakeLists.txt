# SPDX-License-Identifier: Apache-2.0
#
# The fake Consumer's extension: C, the Python stable ABI, and libblasius linked
# dynamically from the `blasius` wheel. The cmake.root entry point `blasius`
# reaches find_package(BLASius) as BLASIUS_ROOT, which CMake reads under policy
# CMP0144 (3.27): hence the policy range.
cmake_minimum_required(VERSION 3.24...3.31)
project(blasius_fake_consumer LANGUAGES C)

find_package(Python 3.12 REQUIRED COMPONENTS Interpreter Development.SABIModule)
find_package(BLASius REQUIRED)
message(STATUS "BLASIUS_FOUND_AT=[${BLASius_DIR}]")

Python_add_library(_core MODULE USE_SABI 3.12 WITH_SOABI src/_core.c)
target_link_libraries(_core PRIVATE BLASius::blasius ${CMAKE_DL_LIBS})
# Installed at site-packages/blasius_fake_consumer/: $ORIGIN/../blasius/lib.
blasius_wheel_rpath(_core INSTALL_DIR blasius_fake_consumer)
install(TARGETS _core LIBRARY DESTINATION blasius_fake_consumer)
