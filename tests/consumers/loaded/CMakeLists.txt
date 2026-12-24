# SPDX-License-Identifier: Apache-2.0
#
# The `loaded` stand-in, CMake route: an out-of-tree project built only against
# an installed BLASius (find_package; CMAKE_PREFIX_PATH names the install).
# Driven by tests/consumers/consumers_check.cmake.
#
#   CONSUMER_BLAS_SONAME  the libblasius SONAME the loader opens when given no
#                         path (a runtime-load Consumer hard-codes its
#                         library's file name the same way)
cmake_minimum_required(VERSION 3.24)
project(blasius_consumer_loaded LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(BLASius 0.1 REQUIRED)

set(CONSUMER_BLAS_SONAME "" CACHE STRING "libblasius SONAME for the bare-name dlopen")
if(NOT CONSUMER_BLAS_SONAME)
    message(FATAL_ERROR "set CONSUMER_BLAS_SONAME (e.g. libblasius.so.0.1)")
endif()

# The runtime-load binding: links no BLAS; a RUNPATH into the installed package
# serves the bare-SONAME dlopen, as a Consumer wheel's rpath does.
add_library(loaded_standin SHARED loader.cpp)
target_compile_definitions(loaded_standin PRIVATE "CONSUMER_BLAS_SONAME=\"${CONSUMER_BLAS_SONAME}\"")
target_link_libraries(loaded_standin PRIVATE ${CMAKE_DL_LIBS})
if(NOT APPLE)
    target_link_options(loaded_standin PRIVATE LINKER:--enable-new-dtags)
endif()
set_target_properties(loaded_standin PROPERTIES BUILD_RPATH "$<TARGET_FILE_DIR:BLASius::blasius>")
add_executable(loaded_runner runner.cpp)
target_link_libraries(loaded_runner PRIVATE loaded_standin)

# The opt-in CBLAS path: stock names through BLASius::compat.
add_executable(loaded_blas blas_path.cpp)
target_link_libraries(loaded_blas PRIVATE BLASius::compat BLASius::blasius)
