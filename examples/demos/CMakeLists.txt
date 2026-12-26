# SPDX-License-Identifier: Apache-2.0
#
#   cmake -B build -DBLASius_DIR="$(python -c 'import blasius; print(blasius.get_cmake_dir())')"
#   cmake --build build
#   ./build/fastest_per_step

cmake_minimum_required(VERSION 3.24)
project(blasius_demos LANGUAGES C)

find_package(BLASius REQUIRED)

add_executable(fastest_per_step fastest_per_step.c)
target_link_libraries(fastest_per_step PRIVATE BLASius::blasius m)
