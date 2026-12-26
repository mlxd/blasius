# SPDX-License-Identifier: Apache-2.0
#
# The `blasius-jax` package (python/addons/jax), with JAX from PyPI. Every test here runs pytest on
# one node of check_jax.py, which says what it does.
#
# Label `jax`, and `slow`, so that no default preset runs them: they download JAX in each version of
# jax_versions.txt, about 100 MB each, and use 2 GB of the build directory. They need the wheel of
# python.wheel_build. Offline, they report Skipped.
#
#   ctest --test-dir build/default -L jax

if(NOT TARGET blasius_scipy_ilp64 OR NOT TARGET blasius_fortran64 OR NOT EXISTS ${BLASIUS_VENV}/bin/python)
    return()
endif()

add_library(blasius_jax_test_provider MODULE provider.c)
find_program(BLASIUS_PYTHON_JAX NAMES python3.13 python3.12
             DOC "CPython 3.13 or 3.12, for the JAX versions without wheels for newer ones (optional)")
if(NOT BLASIUS_PYTHON_JAX)
    set(BLASIUS_PYTHON_JAX "")
endif()

set(_pytest ${BLASIUS_VENV}/bin/python ${BLASIUS_PYTEST_ARGS} -s)
set(_check ${CMAKE_CURRENT_SOURCE_DIR}/check_jax.py)
set(_opts --work ${CMAKE_CURRENT_BINARY_DIR}/work --wheel-work ${CMAKE_BINARY_DIR}/tests/python/work
          --provider $<TARGET_FILE:blasius_jax_test_provider> --readelf ${CMAKE_READELF}
          --other-python "${BLASIUS_PYTHON_JAX}")

add_test(NAME jax.wheel COMMAND ${_pytest} ${_check}::test_wheel ${_opts})
set_tests_properties(jax.wheel PROPERTIES FIXTURES_REQUIRED blasius_wheel FIXTURES_SETUP blasius_jax_wheel)
add_test(NAME jax.contents COMMAND ${_pytest} ${_check}::test_contents ${_opts})
add_test(NAME jax.offline COMMAND ${_pytest} ${_check}::test_offline ${_opts})
set_tests_properties(jax.contents jax.offline PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_jax_wheel")
set(_tests jax.wheel jax.contents jax.offline)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS jax_versions.txt jax_cases.py)
file(STRINGS jax_versions.txt _versions REGEX "^[0-9]")
file(STRINGS jax_cases.py _cases REGEX "^def test_")
foreach(_line IN LISTS _versions)
    string(REGEX MATCH "^[0-9.]+" _version "${_line}")
    add_test(NAME jax.${_version}.install COMMAND ${_pytest} "${_check}::test_install[${_version}]" ${_opts})
    set_tests_properties(jax.${_version}.install PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_jax_wheel"
                         FIXTURES_SETUP blasius_jax_${_version})
    list(APPEND _tests jax.${_version}.install)
    foreach(_case IN LISTS _cases)
        string(REGEX REPLACE "^def test_([a-z_]+)\\(.*" "\\1" _case "${_case}")
        add_test(NAME jax.${_version}.${_case}
                 COMMAND ${_pytest} "${_check}::test_jax[${_version}-${_case}]" ${_opts})
        set_tests_properties(jax.${_version}.${_case} PROPERTIES
                             FIXTURES_REQUIRED "blasius_wheel;blasius_jax_wheel;blasius_jax_${_version}")
        list(APPEND _tests jax.${_version}.${_case})
    endforeach()
endforeach()
set_tests_properties(${_tests} PROPERTIES LABELS "jax;slow" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 900)
