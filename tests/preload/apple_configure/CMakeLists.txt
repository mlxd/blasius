# SPDX-License-Identifier: Apache-2.0
#
# A project that declares BLASIUS_PRELOAD_SOURCES exactly as the main build does
# (cmake/BlasiusPreloadSources.cmake), configured by apple_configure_check.cmake
# with CMAKE_SYSTEM_NAME=Darwin so the check runs as in an Apple-targeted
# configure without an Apple toolchain (LANGUAGES NONE).
cmake_minimum_required(VERSION 3.24)
project(blasius_preload_sources_check LANGUAGES NONE)

if(NOT BLASIUS_SOURCE_DIR)
    message(FATAL_ERROR "set BLASIUS_SOURCE_DIR to the BLASius source tree")
endif()
include(${BLASIUS_SOURCE_DIR}/cmake/BlasiusPreloadSources.cmake)
blasius_preload_sources_option()
message(STATUS "APPLE=${APPLE} BLASIUS_PRELOAD_SOURCES=${BLASIUS_PRELOAD_SOURCES}")
