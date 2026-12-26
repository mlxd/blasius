# SPDX-License-Identifier: Apache-2.0
#
# libblasius_torch.so: each name of names.txt as one jump to libblasius (forward.S).
#
# PyTorch from PyPI is linked with oneMKL, but calls dgemm_ and the others through the loader, which
# takes the first definition in the process. _blasius_torch puts this library there just before
# PyTorch is loaded.
cmake_minimum_required(VERSION 3.24...3.31)
project(blasius_torch LANGUAGES C ASM)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    message(FATAL_ERROR "blasius-torch is for Linux on x86_64. On ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}, "
                        "PyTorch calls another BLAS, in another way.")
endif()

find_package(BLASius REQUIRED)

file(STRINGS names.txt _names REGEX "^[a-z]")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS names.txt)
list(TRANSFORM _names PREPEND "forward ")
list(JOIN _names "\n" _names)
file(CONFIGURE OUTPUT names.inc CONTENT "@_names@\n" @ONLY)

add_library(blasius_torch SHARED forward.S)
set_target_properties(blasius_torch PROPERTIES LINKER_LANGUAGE C) # there is no C source
target_include_directories(blasius_torch PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(blasius_torch PRIVATE BLASius::blasius)
target_link_options(blasius_torch PRIVATE LINKER:-z,defs LINKER:-z,now)
# Installed at site-packages/_blasius_torch/: $ORIGIN/../blasius/lib.
blasius_wheel_rpath(blasius_torch INSTALL_DIR _blasius_torch)
install(TARGETS blasius_torch LIBRARY DESTINATION _blasius_torch)
