# SPDX-License-Identifier: Apache-2.0
#
#   cmake -B build -DBLASius_DIR="$(python -c 'import blasius; print(blasius.get_cmake_dir())')"
#   cmake --build build
#   ./build/gaussian_process

cmake_minimum_required(VERSION 3.24)
project(gaussian_process LANGUAGES C)

find_package(BLASius REQUIRED)

add_executable(gaussian_process gaussian_process.c)
target_link_libraries(gaussian_process PRIVATE BLASius::blasius m)
