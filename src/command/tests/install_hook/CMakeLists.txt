# SPDX-License-Identifier: Apache-2.0
#
# A stand-in project for bench.install_hook: it installs a script as
# bin/blasius and registers cmake/BLASiusBenchInstall.cmake's hook, so
# the hook's three outcomes (run, DESTDIR, cross-compiling) are checked without
# a second BLASius build. LANGUAGES NONE lets the aarch64 toolchain file
# configure with no cross compiler installed.
cmake_minimum_required(VERSION 3.24)
project(blasius_bench_install_hook LANGUAGES NONE)
include(${BLASIUS_SOURCE_DIR}/cmake/BLASiusBenchInstall.cmake)
install(PROGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/stand_in_bench.sh DESTINATION bin RENAME blasius)
blasius_bench_install_hook(PROGRAM bin/blasius ARGS --budget "1 2")
