# SPDX-License-Identifier: Apache-2.0
#
#   cmake -B build -DCMAKE_PREFIX_PATH=<where BLASius is installed>
#   cmake --build build
#   ./build/gaussian_process

cmake_minimum_required(VERSION 3.24)
project(gaussian_process LANGUAGES C)

find_package(BLASius 0.2 REQUIRED)

add_executable(gaussian_process gaussian_process.c)
target_link_libraries(gaussian_process PRIVATE BLASius::blasius m)
