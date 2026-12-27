# SPDX-License-Identifier: Apache-2.0
#
# The `blasius` command: `blasius info` reports the providers and where each
# setting came from; `blasius bench` (ADR 0007) ranks the providers a machine
# has and, with --write, writes an `auto` configuration. It links libblasius like
# any Consumer and is installed with it (bin/, component BLASius_Runtime), so
# the wheel carries it too (site-packages/blasius/bin, run through the
# `blasius` console script). Its rpath reaches libblasius in ../lib.

# The target can't be named `blasius`: that is the library.
add_executable(blasius_command blasius.cpp command.cpp info.cpp bench.cpp bench_worker.cpp bench_rank.cpp)
set_target_properties(blasius_command PROPERTIES OUTPUT_NAME blasius)
# blasius_spec: the blasius.toml line-preserving writer, compiled in.
# blasius_presets: the provider words and their thread-control facts.
# dladdr is in libdl before glibc 2.34 (manylinux_2_28 wheels).
target_link_libraries(blasius_command PRIVATE BLASius::blasius blasius_spec blasius_presets ${CMAKE_DL_LIBS})
# blasius_private.h: the discovery dirs of pip-installed providers the Python wrapper hands on.
# build_config.hpp: the directory of this build's configuration file.
target_include_directories(blasius_command PRIVATE ${PROJECT_SOURCE_DIR}/src/capi ${PROJECT_SOURCE_DIR}/src/utils
                           ${PROJECT_BINARY_DIR}/src/config)
# Only the prefixed names: the bench calls blasius_cblas_dgemm and friends.
target_compile_definitions(blasius_command PRIVATE BLASIUS_PREFIXED)
if(APPLE)
    set(_command_rpath "@loader_path/../${CMAKE_INSTALL_LIBDIR}")
else()
    set(_command_rpath "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif()
set_target_properties(blasius_command PROPERTIES INSTALL_RPATH "${_command_rpath}")
if(BLASIUS_INSTALL)
    install(TARGETS blasius_command RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT BLASius_Runtime)
endif()

if(BLASIUS_TESTS)
    add_subdirectory(tests)
endif()
