# SPDX-License-Identifier: Apache-2.0
# Examples — external consumption.
#
# A standalone project that knows nothing about the BLASius source tree: it
# finds an installed package and links the exported target.
#
#   cmake -B build -S .
#   cmake --build build && cmake --install build --prefix /tmp/blasius-prefix
#
#   cmake -B ext-build -S examples/external -DCMAKE_PREFIX_PATH=/tmp/blasius-prefix
#   cmake --build ext-build
#
# CMAKE_PREFIX_PATH is how find_package locates lib/cmake/BLASius/ in the
# install prefix.

cmake_minimum_required(VERSION 3.24)
project(blasius_external_example LANGUAGES CXX)

find_package(BLASius 0.2 REQUIRED)

add_executable(example_external_consumer consume_installed.cpp)
target_link_libraries(example_external_consumer PRIVATE BLASius::blasius)

message(STATUS "using installed blasius ${BLASius_VERSION}")
