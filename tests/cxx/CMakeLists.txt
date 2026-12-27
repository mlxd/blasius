# SPDX-License-Identifier: Apache-2.0
#
# The header-only C++ wrapper, include/blasius/blasius.hpp,
# against the real libblasius:
#
#   ctest -L cxx
#
#   cxx_config_* / cxx_runtime_*  the cases of tests/capi through
#                                 the wrapper, on the same fixture providers
#   cxx_sparse_raii               the RAII sparse handle (run it under asan too)
#   cxx_int64_ptr_*               the 64-bit pointer overloads, per header switch
#   cxx_lapack_info_cxx20/23      lapack_info_result, on each expected
#   cxx_consumer_*                every wrapper function in one Consumer TU,
#                                 -fno-exceptions, gcc and clang, C++20 and C++23:
#                                 links libblasius alone, and nm finds only
#                                 exported C functions referenced
#
# Every test target is built with -fno-exceptions and links only BLASius::blasius
# (plus the thread and dl libraries the tests themselves use).

find_package(Threads REQUIRED)

set(_cxx_defs SWAP_PROVIDER_A="$<TARGET_FILE:test_swap_provider_a>"
              OMP_PROVIDER_A="$<TARGET_FILE:test_provider_omp_a>"
              OMP_PROVIDER_B="$<TARGET_FILE:test_provider_omp_b>"
              SWAP_PROVIDER_B="$<TARGET_FILE:test_swap_provider_b>"
              COVERAGE_PROVIDER="$<TARGET_FILE:test_capi_coverage_provider>"
              GAP_BASELINE_LIB="$<TARGET_FILE:test_gap_provider_baseline>")

function(blasius_cxx_test_target name src)
    add_executable(${name} ${src})
    target_compile_options(${name} PRIVATE -fno-exceptions -Wall -Wextra -Werror)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(${name} PRIVATE BLASius::blasius)
endfunction()

blasius_cxx_test_target(blasius_cxx_test_wrapper_config test_wrapper_config.cpp)
blasius_cxx_test_target(blasius_cxx_test_wrapper_runtime test_wrapper_runtime.cpp)
foreach(_t blasius_cxx_test_wrapper_config blasius_cxx_test_wrapper_runtime)
    target_compile_definitions(${_t} PRIVATE ${_cxx_defs})
    target_link_libraries(${_t} PRIVATE Threads::Threads)
    add_dependencies(${_t} test_provider_omp_a test_provider_omp_b test_swap_provider_a test_swap_provider_b test_capi_coverage_provider test_gap_provider_baseline)
endforeach()
# The out-of-range cases (static_cast<blasius::nancheck>(7), ...) cast to the C enums; with
# -fstrict-enums a compiler may assume an enum holds only its enumerators' range. Every public C
# enum has the fixed type int under C++, so every int is in range and they
# still return bad_value.
target_compile_options(blasius_cxx_test_wrapper_config PRIVATE -fstrict-enums)
# blasius_private_attribute_next, the private C entry point the Python module uses.
target_include_directories(blasius_cxx_test_wrapper_config PRIVATE ${PROJECT_SOURCE_DIR}/src/capi)

foreach(_case IN ITEMS fields consumer swap invalid config_text config_after_call buffer attribution status_names status_split
                       spec_text log_sink)
    add_test(NAME cxx_config_${_case} COMMAND blasius_cxx_test_wrapper_config ${_case})
    set_tests_properties(cxx_config_${_case} PROPERTIES LABELS "cxx")
endforeach()

set(_cxx_runtime_cases introspect build_info lookup named raw coverage load_all load_none threads threads_unsupported)
target_compile_definitions(blasius_cxx_test_wrapper_runtime PRIVATE ${BLASIUS_BUILD_INFO_EXPECTED})
target_compile_definitions(blasius_cxx_test_wrapper_config PRIVATE ${BLASIUS_BUILD_INFO_EXPECTED})
if(TARGET test_fortran_provider_a)
    target_compile_definitions(blasius_cxx_test_wrapper_runtime PRIVATE FORTRAN_PROVIDER_A="$<TARGET_FILE:test_fortran_provider_a>"
        ADAPTER_PIN_SLOTS=${BLASIUS_ADAPTER_PIN_SLOTS})
    add_dependencies(blasius_cxx_test_wrapper_runtime test_fortran_provider_a)
    list(APPEND _cxx_runtime_cases adapter)
endif()
foreach(_case IN LISTS _cxx_runtime_cases)
    add_test(NAME cxx_runtime_${_case} COMMAND blasius_cxx_test_wrapper_runtime ${_case})
    set_tests_properties(cxx_runtime_${_case} PROPERTIES LABELS "cxx")
endforeach()
# get_bypasses, on the fixtures of tests/bypass.
if(TARGET bypass_cons_override)
    set(_bypass_cons bypass_cons_override)
    set(_bypass_env "LD_PRELOAD=$<TARGET_FILE:bypass_fakeprov>")
    if(APPLE) # a preload takes no two-level reference: the Consumer linked to the fake
        set(_bypass_cons bypass_cons_direct)
        set(_bypass_env "")
    endif()
    target_compile_definitions(blasius_cxx_test_wrapper_runtime PRIVATE
        BYPASS_CONSUMER="$<TARGET_FILE:${_bypass_cons}>"
        BYPASS_OBJECT="$<TARGET_FILE:bypass_fakeprov>")
    target_link_libraries(blasius_cxx_test_wrapper_runtime PRIVATE ${CMAKE_DL_LIBS})
    add_dependencies(blasius_cxx_test_wrapper_runtime ${_bypass_cons} bypass_fakeprov)
    add_test(NAME cxx_runtime_bypass COMMAND blasius_cxx_test_wrapper_runtime bypass)
    set_tests_properties(cxx_runtime_bypass PROPERTIES LABELS "cxx;bypass"
                         ENVIRONMENT "${_bypass_env}")
endif()

# The RAII sparse handle; it interposes the create/destroy C calls (dlsym). The
# test defines those functions itself and finds the real ones in the shared
# libblasius. With a static one, the program would define each of them twice.
if(BLASIUS_SHARED)
    blasius_cxx_test_target(blasius_cxx_test_wrapper_sparse test_wrapper_sparse.cpp)
    target_link_libraries(blasius_cxx_test_wrapper_sparse PRIVATE ${CMAKE_DL_LIBS})
    add_test(NAME cxx_sparse_raii COMMAND blasius_cxx_test_wrapper_sparse)
    set_tests_properties(cxx_sparse_raii PROPERTIES LABELS "cxx")
endif()

# lapack_info_result: C++20 on BLASius's own expected, and C++23
# on std::expected where the compiler supports it, both with -fno-exceptions.
set(_lapack_info_stds 20)
if("cxx_std_23" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
    list(APPEND _lapack_info_stds 23)
endif()
foreach(_std IN LISTS _lapack_info_stds)
    blasius_cxx_test_target(blasius_cxx_test_lapack_info_cxx${_std} test_lapack_info.cpp)
    set_target_properties(blasius_cxx_test_lapack_info_cxx${_std} PROPERTIES
                          CXX_STANDARD ${_std} CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_definitions(blasius_cxx_test_lapack_info_cxx${_std} PRIVATE TEST_CXX_STD=${_std})
    add_test(NAME cxx_lapack_info_cxx${_std} COMMAND blasius_cxx_test_lapack_info_cxx${_std})
    set_tests_properties(cxx_lapack_info_cxx${_std} PROPERTIES LABELS "cxx")
endforeach()

# The 64-bit pointer overloads solve on the Shipped baseline, so they run only
# when the build has one. On macOS, where int64_t is long long, the default
# configuration has a test of its own (label macos-release).
if(NOT BLASIUS_BASELINE_LINK STREQUAL "none")
    set(_int64_configs
        "default|"
        "ilp64|BLASIUS_ILP64"
        "int64_long_long|BLASIUS_INT64=long long"
        "prefixed|BLASIUS_PREFIXED"
        "name_macros|BLASIUS_FORCE_NAME_MACROS|BLASIUS_ILP64")
    foreach(_cfg IN LISTS _int64_configs)
        string(REPLACE "|" ";" _parts "${_cfg}")
        list(POP_FRONT _parts _name)
        set(_defs ${_parts})
        blasius_cxx_test_target(blasius_cxx_test_int64_ptr_${_name} test_int64_ptr.cpp)
        target_compile_definitions(blasius_cxx_test_int64_ptr_${_name} PRIVATE TEST_CONFIG="${_name}" ${_defs})
        if(APPLE AND _name STREQUAL "default")
            add_test(NAME cxx_int64_ptr_macos COMMAND blasius_cxx_test_int64_ptr_${_name})
            set_tests_properties(cxx_int64_ptr_macos PROPERTIES LABELS "macos-release")
        else()
            add_test(NAME cxx_int64_ptr_${_name} COMMAND blasius_cxx_test_int64_ptr_${_name})
            set_tests_properties(cxx_int64_ptr_${_name} PROPERTIES LABELS "cxx")
        endif()
    endforeach()
    set(_have_baseline 1)
else()
    set(_have_baseline 0)
endif()

# One Consumer TU using every wrapper function, built outside this project by
# each compiler at each standard with -fno-exceptions, and checked with nm. A
# sanitizer build checks only its own compiler, with its flags.
if(BLASIUS_SHARED AND UNIX)
    if(CMAKE_CXX_FLAGS MATCHES "-fsanitize")
        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            set(_consumer_compilers "clang|${CMAKE_CXX_COMPILER}")
        else()
            set(_consumer_compilers "gcc|${CMAKE_CXX_COMPILER}")
        endif()
        set(_consumer_flags "${CMAKE_CXX_FLAGS}")
    else()
        set(_consumer_compilers "gcc|g++" "clang|clang++")
        set(_consumer_flags "")
    endif()
    foreach(_c IN LISTS _consumer_compilers)
        string(REPLACE "|" ";" _parts "${_c}")
        list(GET _parts 0 _id)
        list(GET _parts 1 _exe)
        foreach(_std IN ITEMS 20 23)
            add_test(NAME cxx_consumer_${_id}_cxx${_std}
                     COMMAND ${CMAKE_COMMAND}
                             -DSRC_DIR=${PROJECT_SOURCE_DIR}
                             -DGENERATED_DIR=${BLASIUS_GENERATED_DIR}
                             -DLIB=$<TARGET_FILE:blasius>
                             -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer-${_id}-cxx${_std}
                             -DSWAP_PROVIDER_A=$<TARGET_FILE:test_swap_provider_a>
                             -DCOMPILER=${_exe}
                             -DSTD=c++${_std}
                             -DHAVE_BASELINE=${_have_baseline}
                             "-DEXTRA_FLAGS=${_consumer_flags}"
                             -P ${CMAKE_CURRENT_SOURCE_DIR}/consumer_check.cmake)
            set_tests_properties(cxx_consumer_${_id}_cxx${_std} PROPERTIES
                                 LABELS "cxx" SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
        endforeach()
    endforeach()
endif()
