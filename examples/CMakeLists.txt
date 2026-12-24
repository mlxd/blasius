# SPDX-License-Identifier: Apache-2.0
# Examples — internal consumption.
#
# "Internal" means the examples are part of the BLASius build tree and link the
# in-tree targets. There are two ways to get here:
#
#   from the top level    cmake -B build -DBLASIUS_EXAMPLES=ON && cmake --build build
#   standalone            cmake -B build -S examples && cmake --build build
#
# The standalone form pulls the parent project in via add_subdirectory, which is
# the same thing a downstream project vendoring BLASius as a submodule would do.
#
# For the *external* (installed + find_package) form see external/.

cmake_minimum_required(VERSION 3.24)

if(NOT TARGET blasius)
    project(blasius_examples LANGUAGES C CXX)
    # Vendored-subproject consumption: point add_subdirectory at the checkout.
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/.. ${CMAKE_CURRENT_BINARY_DIR}/blasius)
endif()

add_subdirectory(internal)
add_subdirectory(bench)
