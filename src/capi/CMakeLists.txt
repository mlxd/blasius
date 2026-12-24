# SPDX-License-Identifier: Apache-2.0
#
# The C ABI over the internals (ADR 0005): include/blasius/blasius_config.h,
# blasius_runtime.h, blasius_status.h and blasius_lapack_info.h, plus the private entry points of
# blasius_private.h (exported, never installed). Its tests live in tests/capi.
target_sources(blasius_objects PRIVATE config_capi.cpp lapack_info.cpp runtime_capi.cpp status.cpp)
target_include_directories(blasius_objects PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)
