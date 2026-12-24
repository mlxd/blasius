# SPDX-License-Identifier: Apache-2.0
# The cmake.root entry point `blasius` reaches find_package(BLASius) as
# BLASIUS_ROOT, which CMake reads only under policy CMP0144 (3.27): hence the
# policy range. (With scikit-build-core's default search.site-packages=true,
# CMAKE_PREFIX_PATH finds it at any policy level as well.)
cmake_minimum_required(VERSION 3.24...3.31)
project(blasius_consumer_probe LANGUAGES CXX)

# The header-only C++ wrapper needs C++20.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Python 3.12 REQUIRED COMPONENTS Interpreter Development.Module ${SKBUILD_SABI_COMPONENT})
execute_process(COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
                OUTPUT_VARIABLE nanobind_ROOT OUTPUT_STRIP_TRAILING_WHITESPACE)
find_package(nanobind CONFIG REQUIRED)

# From the blasius wheel, through its cmake.root entry point.
find_package(BLASius REQUIRED)
message(STATUS "BLASIUS_FOUND_AT=[${BLASius_DIR}]")

nanobind_add_module(_probe STABLE_ABI FREE_THREADED NB_STATIC probe.cpp)
target_link_libraries(_probe PRIVATE BLASius::blasius)
# Installed at site-packages/blasius_consumer_probe/: $ORIGIN/../blasius/lib.
blasius_wheel_rpath(_probe INSTALL_DIR blasius_consumer_probe)
install(TARGETS _probe LIBRARY DESTINATION blasius_consumer_probe)
