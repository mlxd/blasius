# SPDX-License-Identifier: Apache-2.0
#
# meson and pkg-config Consumers of an installed BLASius (docs/CONSUMING.md,
# "Consume in meson"). CTest label `consumer`:
#
#   consumers.meson.install    stages `cmake --install` and checks the .pc files
#   consumers.meson.installed  dependency('blasius'): a prefixed routine
#   consumers.meson.compat     dependency('blasius-compat'): a standard name;
#                              also blasius-compat64 and blasius-override via cc
#
# meson and ninja come pinned from tools/ci/requirements-dev.txt in the tooling
# venv; pkg-config is the system pkgconf. Without them the tests are Skipped.
# Registered for a shared or a static libblasius; a static one (-DSHARED=OFF) is
# linked with `-Dprefer_static=true` / `pkg-config --static`.

if(NOT UNIX OR CMAKE_CROSSCOMPILING OR NOT BLASIUS_INSTALL OR BLASIUS_WHEEL_LAYOUT
   OR BLASIUS_BASELINE_LINK STREQUAL "none")
    return()
endif()

# The tooling venv, as tests/python finds it.
set(_venv "${BLASIUS_VENV}")
if(NOT _venv)
    set(_venv "$ENV{BLASIUS_VENV}")
endif()
if(NOT _venv)
    set(_venv "${PROJECT_SOURCE_DIR}/.venv")
endif()
find_program(BLASIUS_PKG_CONFIG NAMES pkg-config pkgconf DOC "pkg-config for the meson Consumer tests")

set(_args -DSRC_DIR=${PROJECT_SOURCE_DIR}
          -DBUILD_DIR=${PROJECT_BINARY_DIR}
          -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}
          -DVENV=${_venv}
          -DPKG_CONFIG=${BLASIUS_PKG_CONFIG}
          -DCC=${CMAKE_C_COMPILER}
          -DSHARED=${BLASIUS_SHARED}
          -DWIDTHS=${BLASIUS_BASELINE_WIDTHS}
          "-DCONSUMER_C_FLAGS=${CMAKE_C_FLAGS}"
          "-DCONSUMER_LINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}")
set(_script ${CMAKE_CURRENT_SOURCE_DIR}/meson_check.cmake)

foreach(_mode IN ITEMS install installed compat)
    add_test(NAME consumers.meson.${_mode} COMMAND ${CMAKE_COMMAND} ${_args} -DMODE=${_mode} -P ${_script})
    set_tests_properties(consumers.meson.${_mode} PROPERTIES LABELS consumer
                         SKIP_RETURN_CODE 77 SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
endforeach()
set_tests_properties(consumers.meson.install PROPERTIES FIXTURES_SETUP blasius_meson_prefix)
set_tests_properties(consumers.meson.installed consumers.meson.compat PROPERTIES
                     FIXTURES_REQUIRED blasius_meson_prefix)

# consumers.meson.subproject: a meson parent that builds BLASius from source
# through the root meson.build, a wrapper over this CMake build, when no
# installed copy is found, and takes the installed copy when one is
# (docs/CONSUMING.md, "Build from source in meson"). The subproject is a libblasius
# of the same kind as this build (default_library). The CMake build inside it
# takes a prebuilt shared Shipped baseline: the one a shared libblasius stages
# beside itself, or BLASIUS_BASELINE_DIR. A static build with an embedded
# baseline has neither, and building OpenBLAS inside a test is a full cold
# build, so the test is not registered there. It is a second BLASius build, so
# it runs alone with every physical core.
if(BLASIUS_SHARED AND BLASIUS_BASELINE_LINK STREQUAL "shared")
    set(_baseline_dir $<TARGET_FILE_DIR:blasius>/blasius)
else()
    set(_baseline_dir "${BLASIUS_BASELINE_DIR}")
endif()
if(_baseline_dir)
    cmake_host_system_information(RESULT _jobs QUERY NUMBER_OF_PHYSICAL_CORES)
    add_test(NAME consumers.meson.subproject
             COMMAND ${CMAKE_COMMAND} ${_args} -DMODE=subproject -DCXX=${CMAKE_CXX_COMPILER}
                     "-DCONSUMER_CXX_FLAGS=${CMAKE_CXX_FLAGS}" -DBASELINE_DIR=${_baseline_dir}
                     -DJOBS=${_jobs} -P ${_script})
    set_tests_properties(consumers.meson.subproject PROPERTIES LABELS consumer
                         SKIP_RETURN_CODE 77 SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP"
                         FIXTURES_REQUIRED blasius_meson_prefix RUN_SERIAL TRUE TIMEOUT 3600)
endif()
