# SPDX-License-Identifier: Apache-2.0
#
# The `linked` stand-in, CMake route: an out-of-tree project built only against
# an installed BLASius (find_package; CMAKE_PREFIX_PATH names the install).
# Driven by tests/consumers/consumers_check.cmake. The wheel route builds the
# same sources by hand, the way a JIT compiler links a generated program
# (tests/consumers/wheel_route.py).
cmake_minimum_required(VERSION 3.24)
project(blasius_consumer_linked LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(BLASius 0.2 REQUIRED)

# The kernels library: its own prototypes under the blasius_ prefix macro; here
# linked to BLASius::blasius.
add_library(consumer_kernels SHARED kernels.cpp)
target_compile_definitions(consumer_kernels PRIVATE CONSUMER_SYMBOL_PREFIX=blasius_)
target_link_libraries(consumer_kernels PRIVATE BLASius::blasius)

# The program library (the oracle) and its driver.
add_library(consumer_program SHARED program.cpp)
target_link_libraries(consumer_program PRIVATE consumer_kernels ${CMAKE_DL_LIBS})
add_executable(linked_runner runner.cpp)
target_link_libraries(linked_runner PRIVATE consumer_program)
