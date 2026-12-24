# SPDX-License-Identifier: Apache-2.0
# Toolchain for Linux aarch64 cross builds (Debian gcc-aarch64-linux-gnu),
# running test binaries under qemu-aarch64-static.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_Fortran_COMPILER aarch64-linux-gnu-gfortran)
set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
if(NOT CMAKE_CROSSCOMPILING_EMULATOR)
    find_program(_blasius_qemu NAMES qemu-aarch64-static qemu-aarch64
                 PATHS /qemu NO_CMAKE_FIND_ROOT_PATH)
    if(_blasius_qemu)
        set(CMAKE_CROSSCOMPILING_EMULATOR ${_blasius_qemu} -L /usr/aarch64-linux-gnu)
    endif()
endif()
