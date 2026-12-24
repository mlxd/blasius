# SPDX-License-Identifier: Apache-2.0
#
# The C ABI against the real libblasius: configuration and
# the run-time half, introspection, lookups, coverage and eager load:
#
#   ctest -L capi                 every case, the export check and the stress tests
#   ctest -L runtime              the run-time half only
#   ctest --preset tsan -L capi   the same under ThreadSanitizer
#
# The tests are C11 translation units with no C++ in them. Each case of
# test_config_c and test_runtime_c runs in its own process, because
# configuration resolves once per process.

find_package(Threads REQUIRED)

set(_capi_cases fields consumer swap invalid config_text config_after_call buffer attribution status_names)
set(_capi_defs SWAP_PROVIDER_A="$<TARGET_FILE:test_swap_provider_a>"
               OMP_PROVIDER_A="$<TARGET_FILE:test_provider_omp_a>"
               OMP_PROVIDER_B="$<TARGET_FILE:test_provider_omp_b>"
               SWAP_PROVIDER_B="$<TARGET_FILE:test_swap_provider_b>")
# An _ALL Swap whose second width fails needs a prepare hook, so it is a C++
# case: src/mgr/test_shipped_baseline.cpp.

# Coverage fixture: every dense routine but two (coverage_provider.c).
add_library(test_capi_coverage_provider MODULE coverage_provider.c)
target_include_directories(test_capi_coverage_provider PRIVATE ${PROJECT_SOURCE_DIR}/include ${BLASIUS_GENERATED_INCLUDE_DIRS})
list(APPEND _capi_defs COVERAGE_PROVIDER="$<TARGET_FILE:test_capi_coverage_provider>"
                       GAP_BASELINE_LIB="$<TARGET_FILE:test_gap_provider_baseline>")

foreach(_exe IN ITEMS test_config_c stress_config_c test_runtime_c stress_runtime_c test_log_sink_c)
    add_executable(blasius_capi_${_exe} ${_exe}.c)
    set_target_properties(blasius_capi_${_exe} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_compile_options(blasius_capi_${_exe} PRIVATE -Wall -Wextra -Werror)
    target_include_directories(blasius_capi_${_exe} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src/capi)
    target_compile_definitions(blasius_capi_${_exe} PRIVATE ${_capi_defs})
    target_link_libraries(blasius_capi_${_exe} PRIVATE BLASius::blasius Threads::Threads)
    add_dependencies(blasius_capi_${_exe} test_provider_omp_a test_provider_omp_b test_swap_provider_a test_swap_provider_b
                     test_capi_coverage_provider test_gap_provider_baseline)
endforeach()

foreach(_case IN LISTS _capi_cases)
    add_test(NAME capi_config_${_case} COMMAND blasius_capi_test_config_c ${_case})
    set_tests_properties(capi_config_${_case} PROPERTIES LABELS "capi;config")
endforeach()

# The log sink. reentrant and swap_stress are the
# deadlock and replacement checks; run them under the tsan preset too.
foreach(_case IN ITEMS substituted tiers after_resolution level reentrant swap_stress)
    add_test(NAME capi_log_sink_${_case} COMMAND blasius_capi_test_log_sink_c ${_case})
    set_tests_properties(capi_log_sink_${_case} PROPERTIES LABELS "capi;config;log_sink" TIMEOUT 600)
endforeach()

add_test(NAME capi_config_stress COMMAND blasius_capi_stress_config_c)
set_tests_properties(capi_config_stress PROPERTIES LABELS "capi;config;swap" TIMEOUT 600)

set(_runtime_cases introspect lookup lapack_info lapack_info_classify named raw coverage build_info load_all load_none threads threads_unsupported)
target_compile_definitions(blasius_capi_test_runtime_c PRIVATE ${BLASIUS_BUILD_INFO_EXPECTED})
target_compile_definitions(blasius_capi_test_config_c PRIVATE ${BLASIUS_BUILD_INFO_EXPECTED})
# A LAPACKE routine on the Adapter route needs a Fortran-only provider.
if(TARGET test_fortran_provider_a)
    target_compile_definitions(blasius_capi_test_runtime_c PRIVATE FORTRAN_PROVIDER_A="$<TARGET_FILE:test_fortran_provider_a>"
        ADAPTER_PIN_SLOTS=${BLASIUS_ADAPTER_PIN_SLOTS})
    add_dependencies(blasius_capi_test_runtime_c test_fortran_provider_a)
    list(APPEND _runtime_cases adapter)
endif()
foreach(_case IN LISTS _runtime_cases)
    add_test(NAME capi_runtime_${_case} COMMAND blasius_capi_test_runtime_c ${_case})
    set_tests_properties(capi_runtime_${_case} PROPERTIES LABELS "capi;runtime")
endforeach()

add_test(NAME capi_runtime_stress COMMAND blasius_capi_stress_runtime_c)
set_tests_properties(capi_runtime_stress PROPERTIES LABELS "capi;runtime;swap" TIMEOUT 900)

# Every name libblasius exports carries the blasius_ prefix.
if(BLASIUS_SHARED AND UNIX)
    add_test(NAME capi_exports_prefixed
             COMMAND ${CMAKE_COMMAND} -DLIB=$<TARGET_FILE:blasius>
                     -DFORTRAN_TABLE=${PROJECT_SOURCE_DIR}/include/blasius/fortran_functions.inc
                     -DFORTRAN_NAMES=$<BOOL:${BLASIUS_HAVE_FORTRAN_NAMES}>
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/check_exports.cmake)
    set_tests_properties(capi_exports_prefixed PROPERTIES LABELS "capi")
endif()

# The Errors of a call that no provider can serve name the right settings. An
# embedded baseline always travels with the library, so there is none to miss.
if(BLASIUS_SHARED AND UNIX AND NOT BLASIUS_BASELINE_LINK STREQUAL "embedded")
    add_executable(blasius_capi_no_provider no_provider.c)
    set_target_properties(blasius_capi_no_provider PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
    target_link_libraries(blasius_capi_no_provider PRIVATE BLASius::blasius)
    foreach(_width IN ITEMS lp64 ilp64)
        add_test(NAME capi_no_provider_${_width}
                 COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:blasius_capi_no_provider> -DLIB=$<TARGET_FILE:blasius>
                         -DSONAME=$<TARGET_SONAME_FILE_NAME:blasius> -DWIDTH=${_width}
                         -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/no_provider_${_width}
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/no_provider_check.cmake)
        set_tests_properties(capi_no_provider_${_width} PROPERTIES LABELS "capi;config")
    endforeach()
endif()
