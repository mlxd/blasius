# SPDX-License-Identifier: Apache-2.0
#
# An out-of-tree Consumer of an installed BLASius built with the embedded
# Shipped baseline (BLASIUS_BASELINE_LINK=embedded). Driven by
# tests/embedded/embedded_check.cmake. Knows nothing about the BLASius source
# tree.
#
#   app          links BLASius::blasius directly
#   app_mid      links only `mid`, a static library that links
#                BLASius::blasius PUBLIC: with a static libblasius the
#                embedded baseline must still reach this final link
#   consumer_lib a shared library that links BLASius::blasius PRIVATE, with
#                default-hidden visibility; app_lib calls it
cmake_minimum_required(VERSION 3.24)
# CXX: a static libblasius is C++, so the final links use the C++ linker
# (its IMPORTED_LINK_INTERFACE_LANGUAGES).
project(blasius_embedded_consumer LANGUAGES C CXX)

find_package(BLASius 0.1 REQUIRED)

add_executable(app app.c checks.c)
target_link_libraries(app PRIVATE BLASius::blasius)

add_library(mid STATIC checks.c)
target_link_libraries(mid PUBLIC BLASius::blasius)
add_executable(app_mid app.c)
target_link_libraries(app_mid PRIVATE mid)

add_library(consumer_lib SHARED lib.c checks.c)
target_link_libraries(consumer_lib PRIVATE BLASius::blasius)
set_target_properties(consumer_lib PROPERTIES C_VISIBILITY_PRESET hidden)
add_executable(app_lib app_lib.c)
target_link_libraries(app_lib PRIVATE consumer_lib)
