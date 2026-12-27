# SPDX-License-Identifier: Apache-2.0
#
#   cmake -B build -DCMAKE_Fortran_COMPILER=flang \
#       -DBLASius_DIR="$(python -c 'import blasius; print(blasius.get_cmake_dir())')"
#   cmake --build build
#   ./build/gaussian_process

cmake_minimum_required(VERSION 3.24)
project(gaussian_process LANGUAGES Fortran)

find_package(BLASius REQUIRED)
blasius_add_fortran_modules(blasius_modules)

add_executable(gaussian_process gaussian_process.f90)
target_link_libraries(gaussian_process PRIVATE blasius_modules BLASius::fortran)
