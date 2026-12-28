# SPDX-License-Identifier: Apache-2.0
#
# The `blasius` Python package (ADR 0005).
#
# python.wheel_rpath_unit (label package) checks blasius_wheel_rpath's rpath
# computation for ELF and Mach-O; it needs nothing but CMake.
#
# Label `python` (not in the default test presets; `ctest --preset python`, or
# `-L python`): each test runs pytest on one node of wheel_check.py (or
# wheel_route.py), with -s so the build logs stream into the CTest output
# (cmake/Pytest.cmake). wheel_check.py builds the wheel with `pip wheel` from the repo
# tooling venv (BLASIUS_VENV, with the pinned scikit-build-core and nanobind),
# installs it into a fresh venv under <build>/tests/python/work and checks it.
# python.wheel_build is the fixture of the others. The wheel build reuses this
# build's Shipped baseline (or BLASIUS_BASELINE_DIR) when it has both widths;
# otherwise it builds OpenBLAS itself. It takes this build's Reference-LAPACK
# sources too. Nested builds use 8 jobs
# (BLASIUS_WHEEL_JOBS overrides). Without the tooling the tests report Skipped.
#
# python.dropin_*, python.run_* and dropin.suite.* run blasius.dropin with the NumPy and SciPy
# wheels from PyPI; see the end of this file.
#
# python.free_threaded builds and imports the free-threaded wheel with the
# interpreter in BLASIUS_PYTHON_FT (default: the first python3.14t or
# python3.13t on PATH); without one it reports Skipped.

add_test(NAME python.wheel_rpath_unit
         COMMAND ${CMAKE_COMMAND} -DMODULE=${PROJECT_SOURCE_DIR}/cmake/BLASiusWheelRpath.cmake
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/wheel_rpath_unit.cmake)
set_tests_properties(python.wheel_rpath_unit PROPERTIES LABELS package)

if(NOT UNIX OR NOT BLASIUS_SHARED)
    return()
endif()

find_program(BLASIUS_PYTHON_FT NAMES python3.14t python3.13t
             DOC "Free-threaded CPython for the python.free_threaded test (optional)")
if(NOT BLASIUS_PYTHON_FT)
    set(BLASIUS_PYTHON_FT "")
endif()

# The prebuilt Shipped baseline the wheel build reuses: this build's, or the one it was given.
if(BLASIUS_BASELINE_DIR)
    set(_wheel_baseline ${BLASIUS_BASELINE_DIR})
elseif(BLASIUS_BASELINE_LINK STREQUAL "shared")
    set(_wheel_baseline ${PROJECT_BINARY_DIR}/lib/blasius)
else()
    set(_wheel_baseline "")
endif()

# The tooling venv, as cmake/Licensing.cmake and cmake/Lint.cmake find it (this
# directory is configured before they run).
set(_venv "${BLASIUS_VENV}")
if(NOT _venv)
    set(_venv "$ENV{BLASIUS_VENV}")
endif()
if(NOT _venv)
    set(_venv "${PROJECT_SOURCE_DIR}/.venv")
endif()
set(_py ${_venv}/bin/python)
set(_work ${CMAKE_CURRENT_BINARY_DIR}/work)
set(_check ${CMAKE_CURRENT_SOURCE_DIR}/wheel_check.py)
set(_opts --src ${PROJECT_SOURCE_DIR} --work ${_work}
          --blasius-version ${BLASIUS_VERSION} --baseline-dir "${_wheel_baseline}"
          --cc ${CMAKE_C_COMPILER} --cxx ${CMAKE_CXX_COMPILER} --readelf ${CMAKE_READELF})
if(BLASIUS_FORTRAN_ADAPTERS)
    list(APPEND _opts --ref-lapack ${blasius_ref_lapack_SOURCE_DIR})
endif()

if(NOT EXISTS ${_py})
    # No tooling venv: one test that says so.
    add_test(NAME python.wheel_build COMMAND ${CMAKE_COMMAND} -E echo
             "BLASIUS_SKIP: no tooling venv at ${_venv}; run /usr/bin/python3 tools/ci/bootstrap.py")
    set_tests_properties(python.wheel_build PROPERTIES LABELS python SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
    return()
endif()

set(_pytest ${_py} ${BLASIUS_PYTEST_ARGS} -s)
add_test(NAME python.wheel_build COMMAND ${_pytest} ${_check}::test_build ${_opts})
set_tests_properties(python.wheel_build PROPERTIES FIXTURES_SETUP blasius_wheel
                     RESOURCE_LOCK blasius_wheel_build TIMEOUT 7200)
foreach(_test IN ITEMS contents import readelf consumers extension rpath pin-library info bench)
    string(REPLACE "-" "_" _node "${_test}")
    set(_name python.${_node})
    add_test(NAME ${_name} COMMAND ${_pytest} ${_check}::test_${_node} ${_opts})
    set_tests_properties(${_name} PROPERTIES FIXTURES_REQUIRED blasius_wheel)
endforeach()
# python.consumers writes the wheel's etc/blasius/blasius.toml for a moment, and
# python.extension makes a first BLASius call that reads it. The Consumer
# extension builds a wheel too.
set_tests_properties(python.consumers PROPERTIES RESOURCE_LOCK blasius_wheel_etc)
# python.info and python.bench read their settings through that file too.
set_tests_properties(python.info python.bench PROPERTIES RESOURCE_LOCK blasius_wheel_etc)
set_tests_properties(python.extension PROPERTIES RESOURCE_LOCK "blasius_wheel_build;blasius_wheel_etc" TIMEOUT 1200)

add_test(NAME python.free_threaded
         COMMAND ${_pytest} ${_check}::test_free_threaded ${_opts} --ft-python "${BLASIUS_PYTHON_FT}")
set_tests_properties(python.free_threaded PROPERTIES FIXTURES_SETUP blasius_wheel_ft
                     RESOURCE_LOCK blasius_wheel_build TIMEOUT 7200)

set_tests_properties(python.wheel_build python.contents python.import python.readelf python.consumers
                     python.extension python.rpath python.pin_library python.info python.bench python.free_threaded
                     PROPERTIES LABELS python SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")

# The documentation's Python side (docs/DEVELOPMENT.md, "Documentation"), on
# the installed wheel:
#   python.stub              the committed python/blasius/_blasius.pyi equals
#                            nanobind.stubgen's output for the built extension
#                            (tools/gen_python_stub.py); python.stub.planted
#                            checks that a hand-edited stub fails
#   python.doctest           every docstring and Markdown Python example runs
#                            (doctest_check.py); python.doctest.planted checks
#                            that a broken example and a reasonless +SKIP fail
foreach(_test IN ITEMS stub stub-planted doctest doctest-planted)
    string(REPLACE "-" "." _name "python.${_test}")
    string(REPLACE "-" "_" _node "${_test}")
    add_test(NAME ${_name} COMMAND ${_pytest} ${_check}::test_${_node} ${_opts})
    set_tests_properties(${_name} PROPERTIES FIXTURES_REQUIRED blasius_wheel LABELS python
                         SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
endforeach()
set_tests_properties(python.doctest python.doctest.planted PROPERTIES LABELS "docs;python")

# The bindings: tests/python/bindings_check.py, one case per process, in the
# installed wheel's venv, on the fixture providers of tests/capi and tests/cxx,
# with the same expected results. python.bindings_stress runs 16
# threads on the abi3 wheel; python.bindings_ft_stress the same on the
# free-threaded wheel with the GIL off (Skipped without one).
# python.bindings_scipy_openblas is opt-in: Skipped unless scipy-openblas32 is
# installed in the tooling venv.
set(_fixtures --fixture swap_a=$<TARGET_FILE:test_swap_provider_a>
              --fixture swap_b=$<TARGET_FILE:test_swap_provider_b>
              --fixture omp_a=$<TARGET_FILE:test_provider_omp_a>
              --fixture omp_b=$<TARGET_FILE:test_provider_omp_b>
              --fixture coverage=$<TARGET_FILE:test_capi_coverage_provider>
              --fixture gap_baseline=$<TARGET_FILE:test_gap_provider_baseline>)
set(_binding_cases fields consumer swap invalid config_text config_file config_after_call buffer attribution
                   status_names status_split spec_text errors explain_all
                   introspect build_info lookup named raw coverage load_all load_none threads threads_unsupported
                   eager eager_load_all lazy stress scipy_openblas
                   log_handler log_levels log_sink_set log_raise log_thread log_stress log_stderr info_helpers)
if(TARGET test_fortran_provider_a)
    list(APPEND _fixtures --fixture fortran_a=$<TARGET_FILE:test_fortran_provider_a>)
    list(APPEND _binding_cases adapter)
endif()
if(TARGET bypass_cons_override)
    list(APPEND _fixtures --fixture bypass_consumer=$<TARGET_FILE:bypass_cons_override>
                          --fixture bypass_object=$<TARGET_FILE:bypass_fakeprov>)
    list(APPEND _binding_cases bypass)
endif()
# oneMKL is a provider on Linux x86_64 only. A stand-in takes its place in a wheel that pip installs.
if(TARGET test_plain_provider AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    list(APPEND _fixtures --fixture plain=$<TARGET_FILE:test_plain_provider>)
    list(APPEND _binding_cases mkl_from_pip mkl_not_named mkl_root_first)
    add_test(NAME python.info_mkl COMMAND ${_pytest} ${_check}::test_info_mkl ${_opts} ${_fixtures})
    set_tests_properties(python.info_mkl PROPERTIES FIXTURES_REQUIRED blasius_wheel RESOURCE_LOCK blasius_wheel_etc
                         LABELS python SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
endif()
set(_binding_tests "")
foreach(_case IN LISTS _binding_cases)
    add_test(NAME python.bindings_${_case} COMMAND ${_pytest} "${_check}::test_bindings[${_case}]" ${_opts} ${_fixtures})
    set_tests_properties(python.bindings_${_case} PROPERTIES FIXTURES_REQUIRED blasius_wheel)
    list(APPEND _binding_tests python.bindings_${_case})
endforeach()
add_test(NAME python.bindings_ft_stress
         COMMAND ${_pytest} "${_check}::test_bindings[stress]" ${_opts} --kind ft ${_fixtures})
set_tests_properties(python.bindings_ft_stress PROPERTIES FIXTURES_REQUIRED blasius_wheel_ft)
# The log sink on the free-threaded wheel too: a record from a C thread that
# never touched Python, a sink that raises, replacement under load.
set(_ft_binding_tests python.bindings_ft_stress)
foreach(_case IN ITEMS log_thread log_raise log_sink_set log_stress log_handler)
    add_test(NAME python.bindings_ft_${_case}
             COMMAND ${_pytest} "${_check}::test_bindings[${_case}]" ${_opts} --kind ft ${_fixtures})
    set_tests_properties(python.bindings_ft_${_case} PROPERTIES FIXTURES_REQUIRED blasius_wheel_ft)
    list(APPEND _ft_binding_tests python.bindings_ft_${_case})
endforeach()
set_tests_properties(${_binding_tests} ${_ft_binding_tests}
                     PROPERTIES LABELS python SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 300)

# The Consumer stand-ins' wheel route (tests/consumers, docs/CONSUMER_STANDINS.md):
# the `linked` and `loaded` stand-ins over this wheel, installed into a fresh
# venv of their own (labels python and consumer). python.consumers_setup builds
# the stand-ins; the others need it. coexistence_numpy uses numpy, which is
# optional: taken from the tooling venv when it has one, Skipped when it is not
# importable or when BLASIUS_LGPL_DEPS is refuse (numpy's x86_64 wheel bundles
# libquadmath, LGPL without a runtime exception). The macos_* rows are
# registered only on macOS.
set(_route ${PROJECT_SOURCE_DIR}/tests/consumers/wheel_route.py)
set(_consumers --state ${_work}/abi3.json
               --work ${CMAKE_CURRENT_BINARY_DIR}/consumers --cxx ${CMAKE_CXX_COMPILER}
               --readelf ${CMAKE_READELF} --compare "${BLASIUS_CONSUMER_COMPARE_LIB}"
               --lgpl-deps "${BLASIUS_LGPL_DEPS}")
add_test(NAME python.consumers_setup COMMAND ${_pytest} ${_route}::test_setup ${_consumers})
set_tests_properties(python.consumers_setup PROPERTIES FIXTURES_REQUIRED blasius_wheel
                     FIXTURES_SETUP blasius_consumers_wheel)
set(_consumer_cases linked loaded coexistence coexistence_numpy)
if(APPLE)
    list(APPEND _consumer_cases macos_accelerate macos_tbd)
endif()
set(_consumer_tests python.consumers_setup)
foreach(_case IN LISTS _consumer_cases)
    add_test(NAME python.consumers_${_case} COMMAND ${_pytest} ${_route}::test_${_case} ${_consumers})
    set_tests_properties(python.consumers_${_case} PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_consumers_wheel")
    list(APPEND _consumer_tests python.consumers_${_case})
endforeach()
set_tests_properties(${_consumer_tests} PROPERTIES LABELS "python;consumer" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP"
                     TIMEOUT 600)
if(APPLE)
    set_tests_properties(python.consumers_macos_accelerate python.consumers_macos_tbd PROPERTIES
                         LABELS "python;consumer;macos-release")
endif()

# The threadpoolctl controller for libblasius (tests/python/threadpoolctl_check.py).
# Each version in threadpoolctl_versions.txt is fetched by python.threadpoolctl_install_<v> into a
# directory of its own under <work>/threadpoolctl (pip --target), so the versions never meet in one
# environment and the tooling venv is not touched; offline, the cases report Skipped. The latest
# version is also pinned in tools/ci/requirements-dev.txt. The cases run in the installed wheel's
# venv, one per process; `absent` runs with no threadpoolctl at all, `mkl` is opt-in
# (-DBLASIUS_TEST_MKL_RT), and `concurrent` runs on the free-threaded wheel too.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/threadpoolctl_versions.txt _tpc_versions REGEX "^[0-9]")
set(_tpc_cases lazy order info baseline no_provider limits scope)
set(_tpc_tests "")
set(_tpc_fx --fixture swap_a=$<TARGET_FILE:test_swap_provider_a>)
if(BLASIUS_TEST_MKL_RT)
    list(APPEND _tpc_fx --fixture mkl=${BLASIUS_TEST_MKL_RT})
endif()
add_test(NAME python.threadpoolctl_absent
         COMMAND ${_pytest} "${_check}::test_threadpoolctl[absent]" ${_opts} --tpc none)
set_tests_properties(python.threadpoolctl_absent PROPERTIES FIXTURES_REQUIRED blasius_wheel)
list(APPEND _tpc_tests python.threadpoolctl_absent)
set(_tpc_latest "")
foreach(_v IN LISTS _tpc_versions)
    set(_tpc_latest ${_v})
    string(REPLACE "." "_" _vn ${_v})
    add_test(NAME python.threadpoolctl_install_${_vn}
             COMMAND ${_pytest} ${_check}::test_threadpoolctl_install ${_opts} --tpc ${_v})
    set_tests_properties(python.threadpoolctl_install_${_vn} PROPERTIES FIXTURES_SETUP blasius_tpc_${_vn})
    list(APPEND _tpc_tests python.threadpoolctl_install_${_vn})
    set(_cases ${_tpc_cases})
    foreach(_case IN LISTS _cases)
        add_test(NAME python.threadpoolctl_${_vn}_${_case}
                 COMMAND ${_pytest} "${_check}::test_threadpoolctl[${_case}]" ${_opts} --tpc ${_v} ${_tpc_fx})
        set_tests_properties(python.threadpoolctl_${_vn}_${_case} PROPERTIES
                             FIXTURES_REQUIRED "blasius_wheel;blasius_tpc_${_vn}")
        list(APPEND _tpc_tests python.threadpoolctl_${_vn}_${_case})
    endforeach()
endforeach()
# The latest version only: the double listing with MKL, and the concurrent limits, on both wheels.
string(REPLACE "." "_" _vn ${_tpc_latest})
set(_tpc_last python.threadpoolctl_${_vn}_concurrent)
if(NOT APPLE) # oneMKL is supported on Linux only
    add_test(NAME python.threadpoolctl_${_vn}_mkl
             COMMAND ${_pytest} "${_check}::test_threadpoolctl[mkl]" ${_opts} --tpc ${_tpc_latest} ${_tpc_fx})
    list(APPEND _tpc_last python.threadpoolctl_${_vn}_mkl)
endif()
add_test(NAME python.threadpoolctl_${_vn}_concurrent
         COMMAND ${_pytest} "${_check}::test_threadpoolctl[concurrent]" ${_opts} --tpc ${_tpc_latest} ${_tpc_fx})
set_tests_properties(${_tpc_last}
                     PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_tpc_${_vn}")
add_test(NAME python.threadpoolctl_ft_${_vn}_concurrent
         COMMAND ${_pytest} "${_check}::test_threadpoolctl[concurrent]" ${_opts} --kind ft --tpc ${_tpc_latest}
                 ${_tpc_fx})
add_test(NAME python.threadpoolctl_ft_${_vn}_info
         COMMAND ${_pytest} "${_check}::test_threadpoolctl[info]" ${_opts} --kind ft --tpc ${_tpc_latest} ${_tpc_fx})
set_tests_properties(python.threadpoolctl_ft_${_vn}_concurrent python.threadpoolctl_ft_${_vn}_info
                     PROPERTIES FIXTURES_REQUIRED "blasius_wheel_ft;blasius_tpc_${_vn}")
list(APPEND _tpc_tests ${_tpc_last}
                       python.threadpoolctl_ft_${_vn}_concurrent python.threadpoolctl_ft_${_vn}_info)
set_tests_properties(${_tpc_tests} PROPERTIES LABELS python SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 300)

# blasius.dropin with the NumPy and SciPy wheels from PyPI (dropin_requirements.txt), which
# python.dropin_install fetches into <work>/dropin; offline, the tests report Skipped. The cases
# are the tests of dropin_check.py, one per process. dropin.suite.<provider> runs the linear
# algebra suites that ship in the two wheels through BLASius and compares them with
# dropin.suite.direct. They take minutes, so they carry `slow` and not `python`.
if(TARGET blasius_scipy_lp64)
    list(APPEND _opts --lgpl-deps ${BLASIUS_LGPL_DEPS})
    set(_dropin_fx --fixture fortran_1=$<TARGET_FILE:test_fortran_names_provider_1>
                   --fixture fortran_2=$<TARGET_FILE:test_fortran_names_provider_2>
                   --fixture plain_module=$<TARGET_FILE:dropin_module_plain>)
    if(BLASIUS_TEST_MKL_RT)
        list(APPEND _dropin_fx --fixture mkl=${BLASIUS_TEST_MKL_RT})
    endif()
    add_test(NAME python.dropin_install COMMAND ${_pytest} ${_check}::test_dropin_install ${_opts})
    set_tests_properties(python.dropin_install PROPERTIES FIXTURES_SETUP blasius_dropin LABELS "python;dropin"
                         SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 600)
    foreach(_case IN ITEMS alone late_numpy late_scipy absent results bindings swap bundled mkl threads pools
                           report report_plain)
        add_test(NAME python.dropin_${_case} COMMAND ${_pytest} "${_check}::test_dropin[${_case}]" ${_opts} ${_dropin_fx})
        set_tests_properties(python.dropin_${_case} PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_dropin"
                             LABELS "python;dropin" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 300)
    endforeach()
    # `python -m blasius run`: the tests of run_check.py.
    foreach(_case IN ITEMS same served pools warning usage)
        add_test(NAME python.run_${_case} COMMAND ${_pytest} "${_check}::test_run[${_case}]" ${_opts} ${_dropin_fx})
        set_tests_properties(python.run_${_case} PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_dropin"
                             LABELS "python;dropin" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 300)
    endforeach()
    # Not a drop-in test, but it needs the same SciPy: sparse products, sums and BSR of libblasius
    # beside SciPy's.
    add_test(NAME python.sparse_scipy COMMAND ${_pytest} ${PROJECT_SOURCE_DIR}/tests/sparse/check_scipy.py
             --library $<TARGET_FILE:blasius> --packages ${_work}/dropin/packages)
    set_tests_properties(python.sparse_scipy PROPERTIES FIXTURES_REQUIRED blasius_dropin LABELS "python;sparse"
                         SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 300)
    add_test(NAME dropin.suite.direct COMMAND ${_pytest} ${_check}::test_dropin_suite_direct ${_opts})
    set_tests_properties(dropin.suite.direct PROPERTIES FIXTURES_REQUIRED "blasius_wheel;blasius_dropin"
                         FIXTURES_SETUP blasius_dropin_direct)
    set(_suites dropin.suite.direct)
    foreach(_provider IN ITEMS baseline bundled mkl)
        set(_name dropin.suite.${_provider})
        add_test(NAME ${_name} COMMAND ${_pytest} "${_check}::test_dropin_suite[${_provider}]" ${_opts} ${_dropin_fx})
        set_tests_properties(${_name} PROPERTIES
                             FIXTURES_REQUIRED "blasius_wheel;blasius_dropin;blasius_dropin_direct")
        list(APPEND _suites ${_name})
    endforeach()
    set_tests_properties(${_suites} PROPERTIES LABELS "slow;dropin" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP"
                         PROCESSORS 2 TIMEOUT 3600)
endif()
