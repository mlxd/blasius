# SPDX-License-Identifier: Apache-2.0
#
# Out-of-tree CMake Consumer of the installed `blasius` wheel: configured with
# CMAKE_PREFIX_PATH=<blasius.get_cmake_dir()> by tests/python/wheel_check.py.
cmake_minimum_required(VERSION 3.24)
project(blasius_wheel_cmake_consumer LANGUAGES C)

find_package(BLASius REQUIRED)
message(STATUS "BLASIUS_FOUND_AT=[${BLASius_DIR}]")

add_executable(consumer ${CMAKE_CURRENT_SOURCE_DIR}/../consumer.c)
target_link_libraries(consumer PRIVATE BLASius::blasius)
