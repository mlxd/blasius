# SPDX-License-Identifier: Apache-2.0
#
# The `blasius` wheels and sdist and the two Consumer wheels: the fake Consumer
# (scikit-build-core) and the meson-python Consumer.
# tests/wheels/wheels_check.py does the work; docs/WHEELS.md describes it. Each
# test wheels.<name> runs pytest on wheels_check.py::test_<name>, with -s so
# the build logs stream into the CTest output (cmake/Pytest.cmake).
#
# wheels.config (label package) is static and runs with the ordinary tests.
#
# The rest (label wheels) run only with BLASIUS_WHEEL_TESTS=ON, which the
# `wheels` workflow preset sets: `cmake --workflow --preset wheels`. They need
# docker (the manylinux_2_28 container builds, through cibuildwheel; limited to
# CPUs 0-7), the network (the image, the build tooling, the pinned OpenBLAS
# tarball, the pinned LLVM release) and `unshare -rn` (the offline sdist builds).
# The first run builds the Linux baseline in the stage (wheels.stage: the pinned
# LLVM release against a manylinux_2_28 sysroot, in an Ubuntu container; the
# time is dominated by the OpenBLAS build, about 40 minutes on 8 cores); the
# docker volume `blasius-wheel-cache` keeps the tools/ci/baseline.py cache that
# the wheel build reuses. Without docker or the tooling venv they report Skipped.

if(NOT UNIX OR APPLE)
    return()
endif()

# The tooling venv, as cmake/Licensing.cmake and cmake/Lint.cmake find it.
set(_venv "${BLASIUS_VENV}")
if(NOT _venv)
    set(_venv "$ENV{BLASIUS_VENV}")
endif()
if(NOT _venv)
    set(_venv "${PROJECT_SOURCE_DIR}/.venv")
endif()
set(_py ${_venv}/bin/python)
set(_check ${CMAKE_CURRENT_SOURCE_DIR}/wheels_check.py)
find_program(BLASIUS_READELF NAMES readelf DOC "readelf for the wheel checks")
set(_opts --src ${PROJECT_SOURCE_DIR} --work ${CMAKE_CURRENT_BINARY_DIR}/work
          --blasius-version ${BLASIUS_VERSION} --cc ${CMAKE_C_COMPILER} --cxx ${CMAKE_CXX_COMPILER}
          --readelf ${BLASIUS_READELF})
if(BLASIUS_FORTRAN_ADAPTERS)
    list(APPEND _opts --ref-lapack ${blasius_ref_lapack_SOURCE_DIR})
endif()
set(_pytest ${_py} ${BLASIUS_PYTEST_ARGS} -s)

if(NOT EXISTS ${_py})
    add_test(NAME wheels.config COMMAND ${CMAKE_COMMAND} -E echo
             "BLASIUS_SKIP: no tooling venv at ${_venv}; run /usr/bin/python3 tools/ci/bootstrap.py")
    set_tests_properties(wheels.config PROPERTIES LABELS package SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
    return()
endif()

add_test(NAME wheels.config COMMAND ${_pytest} ${_check}::test_config ${_opts})
set_tests_properties(wheels.config PROPERTIES LABELS package SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
# The glibc-floor check of the Linux baseline stage, tested on
# a library built with this host's own glibc: no docker needed.
add_test(NAME wheels.glibc_floor COMMAND ${_pytest} ${_check}::test_glibc_floor ${_opts})
set_tests_properties(wheels.glibc_floor PROPERTIES LABELS package SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")

if(NOT BLASIUS_WHEEL_TESTS)
    return()
endif()

# name             fixture it sets up      fixtures it needs              timeout (s)
set(_tests
    "stage           wheels_stage          -                              7200"
    "sdist           wheels_sdist          -                              600"
    "openblas-source wheels_openblas       -                              600"
    "cibuildwheel    wheels_blasius        wheels_sdist|wheels_stage      7200"
    "audit           -                     wheels_blasius                 600"
    "free-threaded   -                     wheels_blasius                 120"
    "consumer-build  wheels_consumer       wheels_blasius                 3600"
    "consumer        -                     wheels_consumer                600"
    "duplicate       -                     wheels_consumer                600"
    "meson-consumer-build wheels_meson_consumer wheels_blasius            1800"
    "meson-consumer  -                     wheels_meson_consumer          600"
    "sdist-offline   -                     wheels_sdist|wheels_openblas   7200"
    "sdist-sha       -                     wheels_sdist|wheels_openblas   900"
    "sdist-platform  -                     wheels_sdist                   900")
foreach(_row IN LISTS _tests)
    string(REGEX REPLACE " +" ";" _row "${_row}")
    list(GET _row 0 _cmd)
    list(GET _row 1 _setup)
    list(GET _row 2 _needs)
    list(GET _row 3 _timeout)
    string(REPLACE "-" "_" _name "${_cmd}")
    add_test(NAME wheels.${_name} COMMAND ${_pytest} ${_check}::test_${_name} ${_opts})
    set_tests_properties(wheels.${_name} PROPERTIES LABELS wheels TIMEOUT ${_timeout}
                         SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
    if(NOT _setup STREQUAL "-")
        set_tests_properties(wheels.${_name} PROPERTIES FIXTURES_SETUP ${_setup})
    endif()
    if(NOT _needs STREQUAL "-")
        string(REPLACE "|" ";" _needs "${_needs}")
        set_tests_properties(wheels.${_name} PROPERTIES FIXTURES_REQUIRED "${_needs}")
    endif()
endforeach()
# One heavy build at a time: each uses all eight cores.
set_tests_properties(wheels.stage wheels.cibuildwheel wheels.consumer_build wheels.meson_consumer_build
                     wheels.sdist_offline PROPERTIES RESOURCE_LOCK blasius_wheels_cpu)
