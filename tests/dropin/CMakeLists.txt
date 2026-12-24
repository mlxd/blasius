# SPDX-License-Identifier: Apache-2.0
#
# The drop-in libraries (src/compat/dropin.c, ADR 0017 and 0018), `ctest -L dropin`:
#
#   dropin.exports.<library>  each exports exactly its names of the generated tables
#   dropin.calls              the scipy_ names reach the Active provider of their width, follow a
#                             Swap, and are neither a Bypass nor accepted as a provider
#   dropin.bypass             a real Bypass is still reported with the libraries loaded
#   dropin.scan               blasius_scan_bypasses() names the modules that call another BLAS,
#                             although they don't depend on BLASius
#   dropin.system.<case>      the same for libblas.so.3 and the others with a distribution's names,
#                             and what goes with a name that real libraries have too: a provider
#                             found by it, or one that needs it (test_system_names.c)
#   dropin.system.program     a program linked with another libblas.so.3 is served
#   dropin.system.no_name     one that calls a name BLASius lacks ends with the loader's message
#
#   dropin.system.<program>   an installed program (a distribution's NumPy, Octave, Julia) gives the
#                             same results through them as without (check_programs.py)
#
# The reference BLAS and LAPACK programs through them: dropin.blas_testing.* and
# dropin.lapack_testing.* (tests/fortran). With the NumPy and SciPy wheels: python.dropin_* and
# dropin.suite.* (tests/python). The aarch64 run is tests/dropin/run_aarch64_qemu.sh.

function(_dropin_exports name library sets)
    blasius_add_pytest(dropin.exports.${name} ${CMAKE_CURRENT_SOURCE_DIR}/check_exports.py
                       --nm ${CMAKE_NM} --library $<TARGET_FILE:${library}> --sets ${sets}
                       --tables ${BLASIUS_GENERATED_DIR}/include/blasius --tables ${PROJECT_SOURCE_DIR}/include/blasius ${ARGN})
    set_tests_properties(dropin.exports.${name} PROPERTIES LABELS dropin)
endfunction()
_dropin_exports(scipy_lp64 blasius_scipy_lp64 BLAS,CBLAS,LAPACK,LAPACKE --prefix scipy_)
_dropin_exports(scipy_ilp64 blasius_scipy_ilp64 BLAS,CBLAS,LAPACK,LAPACKE --prefix scipy_ --c-suffix 64_ --fortran-suffix _64_)
foreach(_family IN ITEMS "" 64 64_)
    set(_spelling "")
    if(_family STREQUAL "64_")
        set(_spelling --c-suffix 64_ --fortran-suffix _64_)
    endif()
    _dropin_exports(libblas${_family} blasius_dropin_blas${_family} BLAS,CBLAS ${_spelling})
    _dropin_exports(libcblas${_family} blasius_dropin_cblas${_family} CBLAS ${_spelling})
    _dropin_exports(liblapack${_family} blasius_dropin_lapack${_family} LAPACK ${_spelling})
    _dropin_exports(liblapacke${_family} blasius_dropin_lapacke${_family} LAPACKE ${_spelling})
endforeach()

function(_dropin_test_program target)
    add_executable(${target} ${ARGN})
    set_target_properties(${target} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror)
endfunction()

_dropin_test_program(blasius_dropin_test test_dropin.c)
target_include_directories(blasius_dropin_test PRIVATE ${PROJECT_SOURCE_DIR}/tests/capi)
target_compile_definitions(blasius_dropin_test PRIVATE
    DROPIN_LP64="$<TARGET_FILE:blasius_scipy_lp64>"
    DROPIN_ILP64="$<TARGET_FILE:blasius_scipy_ilp64>"
    PROVIDER_1="$<TARGET_FILE:test_fortran_names_provider_1>"
    PROVIDER_2="$<TARGET_FILE:test_fortran_names_provider_2>"
    CONSUMER="$<TARGET_FILE:bypass_cons_override>")
target_link_libraries(blasius_dropin_test PRIVATE BLASius::blasius ${CMAKE_DL_LIBS})
add_dependencies(blasius_dropin_test blasius_scipy_lp64 blasius_scipy_ilp64 test_fortran_names_provider_1
                 test_fortran_names_provider_2 bypass_cons_override bypass_fakeprov)

add_test(NAME dropin.calls COMMAND blasius_dropin_test)
add_test(NAME dropin.bypass COMMAND blasius_dropin_test bypassed)
set_tests_properties(dropin.bypass PROPERTIES ENVIRONMENT "LD_PRELOAD=$<TARGET_FILE:bypass_fakeprov>")

# Modules that don't know BLASius, and the libraries they are linked to.
foreach(_lib IN ITEMS WHEEL PLAIN CPLAIN HELPER)
    string(TOLOWER ${_lib} _name)
    add_library(dropin_blas_${_name} SHARED module_blas.c)
    target_compile_definitions(dropin_blas_${_name} PRIVATE BLAS_${_lib})
endforeach()
target_link_libraries(dropin_blas_cplain PRIVATE dropin_blas_plain)
set(_scan_paths BLAS_WHEEL="$<TARGET_FILE:dropin_blas_wheel>" BLAS_PLAIN="$<TARGET_FILE:dropin_blas_plain>"
                BLAS_CPLAIN="$<TARGET_FILE:dropin_blas_cplain>")
# blasius_dropin_module(<id> <names> <library>...): one build of wheel_module.c.
macro(blasius_dropin_module id names)
    string(TOLOWER dropin_module_${id} _name)
    add_library(${_name} MODULE wheel_module.c)
    target_compile_definitions(${_name} PRIVATE MODULE_${names})
    target_link_libraries(${_name} PRIVATE ${ARGN})
    list(APPEND _scan_paths MODULE_${id}="$<TARGET_FILE:${_name}>")
    list(APPEND _scan_modules ${_name})
endmacro()
blasius_dropin_module(EARLY WHEEL dropin_blas_wheel)
blasius_dropin_module(LATE WHEEL dropin_blas_wheel)
blasius_dropin_module(NEW NEW dropin_blas_wheel dropin_blas_helper)
blasius_dropin_module(PLAIN PLAIN dropin_blas_cplain dropin_blas_plain)
_dropin_test_program(blasius_dropin_scan test_scan.c)
target_include_directories(blasius_dropin_scan PRIVATE ${PROJECT_SOURCE_DIR}/tests/capi)
target_compile_definitions(blasius_dropin_scan PRIVATE
    ${_scan_paths}
    DROPIN_LP64="$<TARGET_FILE:blasius_scipy_lp64>"
    DROPIN_ILP64="$<TARGET_FILE:blasius_scipy_ilp64>"
    PROVIDER="$<TARGET_FILE:test_fortran_names_provider_1>")
target_link_libraries(blasius_dropin_scan PRIVATE BLASius::blasius ${CMAKE_DL_LIBS})
add_dependencies(blasius_dropin_scan ${_scan_modules} blasius_scipy_lp64 blasius_scipy_ilp64 test_fortran_names_provider_1)
add_test(NAME dropin.scan COMMAND blasius_dropin_scan)
set_tests_properties(dropin.calls dropin.scan PROPERTIES LABELS dropin)
set_tests_properties(dropin.bypass PROPERTIES LABELS "dropin;bypass")

## The names of a distribution's libraries

# A libblas.so.3 that is not BLASius's, and a CBLAS library that needs one.
add_library(dropin_toy_blas SHARED toy_blas.c)
target_compile_definitions(dropin_toy_blas PRIVATE TOY_BLAS)
set_target_properties(dropin_toy_blas PROPERTIES OUTPUT_NAME blas SOVERSION 3
                      LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/toy)
add_library(dropin_toy_cblas SHARED toy_blas.c)
target_link_libraries(dropin_toy_cblas PRIVATE dropin_toy_blas)
# LD_LIBRARY_PATH comes before a RUNPATH and after an RPATH: distributions' libraries have neither.
target_link_options(dropin_toy_cblas PRIVATE LINKER:--enable-new-dtags)

_dropin_test_program(blasius_dropin_system_test test_system_names.c)
target_include_directories(blasius_dropin_system_test PRIVATE ${PROJECT_SOURCE_DIR}/tests/capi)
target_compile_definitions(blasius_dropin_system_test PRIVATE
    DROPIN_DIR="$<TARGET_FILE_DIR:blasius_dropin_blas>"
    PROVIDER_1="$<TARGET_FILE:test_fortran_names_provider_1>"
    PROVIDER_2="$<TARGET_FILE:test_fortran_names_provider_2>"
    TOY_BLAS="$<TARGET_FILE:dropin_toy_blas>"
    TOY_CBLAS="$<TARGET_FILE:dropin_toy_cblas>"
    CONSUMER="$<TARGET_FILE:bypass_cons_override>")
target_link_libraries(blasius_dropin_system_test PRIVATE BLASius::blasius ${CMAKE_DL_LIBS})
add_dependencies(blasius_dropin_system_test blasius_dropin test_fortran_names_provider_1 test_fortran_names_provider_2
                 dropin_toy_blas dropin_toy_cblas bypass_cons_override)

set(_path LD_LIBRARY_PATH=$<TARGET_FILE_DIR:blasius_dropin_blas>)
set(_ours $<TARGET_FILE:blasius_dropin_blas>)
set(_real $<TARGET_FILE:dropin_toy_blas>)
# _dropin_system_test(<case> [ENV <variable>] ARGS <arg>...)
function(_dropin_system_test case)
    cmake_parse_arguments(PARSE_ARGV 1 T "" "ENV" "ARGS")
    add_test(NAME dropin.system.${case} COMMAND blasius_dropin_system_test ${T_ARGS})
    set_tests_properties(dropin.system.${case} PROPERTIES LABELS dropin TIMEOUT 120 ENVIRONMENT "${T_ENV}")
endfunction()
foreach(_family IN ITEMS lp64 plain64 suffix64)
    _dropin_system_test(calls.${_family} ARGS calls ${_family})
endforeach()
_dropin_system_test(search ENV ${_path} ARGS search)
_dropin_system_test(needs_dropin ENV ${_path} ARGS needs_dropin)
_dropin_system_test(needs_real ARGS needs_real)
_dropin_system_test(real_beside ARGS real_beside)
_dropin_system_test(bypass.dropin ENV LD_PRELOAD=${_ours} ARGS bypass 0)
_dropin_system_test(bypass.real ENV LD_PRELOAD=${_real} ARGS bypass 1)
_dropin_system_test(preload ENV LD_PRELOAD=${_ours}:${_real} ARGS preload)
_dropin_system_test(preload_none ENV LD_PRELOAD=${_ours} ARGS preload_none)

foreach(_case IN ITEMS program no_name)
    _dropin_test_program(dropin_${_case} program.c)
    target_link_libraries(dropin_${_case} PRIVATE dropin_toy_blas)
    target_link_options(dropin_${_case} PRIVATE LINKER:--enable-new-dtags)
    add_dependencies(dropin_${_case} blasius_dropin test_fortran_names_provider_1)
    add_test(NAME dropin.system.${_case} COMMAND dropin_${_case})
    set_tests_properties(dropin.system.${_case} PROPERTIES LABELS dropin ENVIRONMENT
        "${_path};BLASIUS_CONFIG=;BLASIUS_DENSE_LP64_PROVIDER=$<TARGET_FILE:test_fortran_names_provider_1>,prefix=fxn_")
endforeach()
target_compile_definitions(dropin_no_name PRIVATE NEEDS_EXTRA)
# The toy library's answer is 3200.
set_tests_properties(dropin.system.program PROPERTIES PASS_REGULAR_EXPRESSION "ddot 32\n")
set_tests_properties(dropin.system.no_name PROPERTIES PASS_REGULAR_EXPRESSION "undefined symbol: own_extra_")

# Installed programs, unchanged. Another interpreter's NumPy: -DBLASIUS_TEST_SYSTEM_PYTHON=<python3>.
set(BLASIUS_TEST_SYSTEM_PYTHON "/usr/bin/python3" CACHE FILEPATH
    "The interpreter whose NumPy uses the system's libblas.so.3, for the drop-in tests")
if(BLASIUS_BASELINE_LINK STREQUAL "shared" AND NOT CMAKE_CROSSCOMPILING AND NOT CMAKE_C_FLAGS MATCHES "-fsanitize")
    find_library(_openblas_lp64 NAMES openblas NO_CACHE)
    find_library(_openblas_ilp64 NAMES openblas64 openblas_64 NO_CACHE)
    foreach(_program IN ITEMS numpy octave julia)
        set(_exe ${_program})
        if(_program STREQUAL "numpy")
            set(_exe ${BLASIUS_TEST_SYSTEM_PYTHON})
        endif()
        blasius_add_pytest(dropin.system.${_program} ${CMAKE_CURRENT_SOURCE_DIR}/check_programs.py
                           --program ${_program} --exe ${_exe} --dropin $<TARGET_FILE_DIR:blasius_dropin_blas>
                           "--openblas-lp64=$<FILTER:${_openblas_lp64},EXCLUDE,NOTFOUND>"
                           "--openblas-ilp64=$<FILTER:${_openblas_ilp64},EXCLUDE,NOTFOUND>")
        set_tests_properties(dropin.system.${_program} PROPERTIES LABELS dropin SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP" TIMEOUT 1200)
    endforeach()
endif()
