# SPDX-License-Identifier: Apache-2.0
#
# A Consumer that asks for static registration on macOS, where configuring it must fail
# (tests/static_reg/refused_check.cmake).
#
#   WHAT           target       link BLASius::static_openblas_lp64
#                  pin_archive  blasius_add_adapter_pin_library(... STATIC)
#   BLASIUS_FROM   package      find_package of an installed BLASius
#                  subdir       add_subdirectory of the source tree BLASIUS_SRC
cmake_minimum_required(VERSION 3.24)
project(blasius_static_refused LANGUAGES C CXX)

if(BLASIUS_FROM STREQUAL "package")
    find_package(BLASius 0.2 REQUIRED)
else()
    add_subdirectory(${BLASIUS_SRC} blasius EXCLUDE_FROM_ALL)
endif()

file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/main.c "int main(void) { return 0; }\n")
add_executable(app ${CMAKE_CURRENT_BINARY_DIR}/main.c)
target_link_libraries(app PRIVATE BLASius::blasius)
if(WHAT STREQUAL "target")
    target_link_libraries(app PRIVATE BLASius::static_openblas_lp64)
elseif(WHAT STREQUAL "pin_archive")
    blasius_add_adapter_pin_library(pins STATIC)
endif()
