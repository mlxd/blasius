# SPDX-License-Identifier: Apache-2.0
#
# An opt-in provider test whose provider was not given at configure time:
# skipped, or a failure when BLASIUS_EXPECT_PROVIDER names the provider
# (docs/DEVELOPMENT.md).
#
#   cmake -DWHAT=<what is missing> -DWORD=<provider word> -P skip_or_fail.cmake
cmake_minimum_required(VERSION 3.24)

if("$ENV{BLASIUS_EXPECT_PROVIDER}" STREQUAL "${WORD}")
    message(FATAL_ERROR "BLASIUS_EXPECT_PROVIDER=${WORD} but this build has no ${WHAT}")
endif()
message("BLASIUS_SKIP: no ${WHAT}")
