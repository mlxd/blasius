# SPDX-License-Identifier: Apache-2.0
#
# Test-only allocator infrastructure: the in-tree interposing test
# allocator, its unit tests, and the allocator test matrix. Nothing here is
# installed. See docs/ALLOCATOR_TESTING.md.

option(BLASIUS_ALLOC_MATRIX
       "Fetch and build mimalloc, jemalloc and tcmalloc for the allocator test matrix" OFF)
set(BLASIUS_ALLOC_DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/alloc-downloads" CACHE PATH
    "Where the pinned allocator source archives are downloaded (reuse across build trees)")

set(BLASIUS_ALLOC_ENABLED ON)
set(BLASIUS_ALLOC_SKIP_REASON "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(BLASIUS_ALLOC_ENABLED OFF)
    set(BLASIUS_ALLOC_SKIP_REASON "LD_PRELOAD interposition is Linux-only for now")
endif()
# Allocator preloads do not combine with sanitizers: sanitized builds get
# their own build trees and run no allocator tests.
foreach(_v CMAKE_C_FLAGS CMAKE_CXX_FLAGS CMAKE_EXE_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS
           CMAKE_C_FLAGS_${CMAKE_BUILD_TYPE} CMAKE_CXX_FLAGS_${CMAKE_BUILD_TYPE})
    if("${${_v}}" MATCHES "-fsanitize")
        set(BLASIUS_ALLOC_ENABLED OFF)
        set(BLASIUS_ALLOC_SKIP_REASON "sanitizer flags in ${_v}")
    endif()
endforeach()

# Defines blasius_add_alloc_matrix() even when disabled, so callers in other
# directories need no guard; it is then a no-op.
include(${CMAKE_CURRENT_LIST_DIR}/BlasiusAllocMatrix.cmake)
set_property(GLOBAL PROPERTY BLASIUS_ALLOC_ENABLED ${BLASIUS_ALLOC_ENABLED})

if(NOT BLASIUS_ALLOC_ENABLED)
    message(STATUS "Allocator tests disabled: ${BLASIUS_ALLOC_SKIP_REASON}")
    return()
endif()

# --- The in-tree test allocator -----------------------------------------
find_package(Threads REQUIRED)

add_library(blasius_test_alloc SHARED test_alloc.c)
target_compile_options(blasius_test_alloc PRIVATE
    -fno-builtin -fvisibility=hidden -ftls-model=initial-exec -O2 -Wall -Wextra)
target_link_options(blasius_test_alloc PRIVATE -Wl,-z,defs)
target_link_libraries(blasius_test_alloc PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
set_target_properties(blasius_test_alloc PROPERTIES
    C_STANDARD 11 LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

add_library(ta_helper SHARED probe_helper.c)
target_compile_options(ta_helper PRIVATE -O0 -fno-builtin -fno-optimize-sibling-calls)
set_target_properties(ta_helper PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

add_executable(ta_probe probe.c)
target_compile_options(ta_probe PRIVATE -O0 -fno-builtin -Wall -Wextra)
target_link_libraries(ta_probe PRIVATE ta_helper ${CMAKE_DL_LIBS} Threads::Threads)
set_target_properties(ta_probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

# --- Unit tests of the test allocator -----------------------------------
set(_ta "$<TARGET_FILE:blasius_test_alloc>")

# add_ta_test(<name> <env;...> <probe args...>)
function(add_ta_test name env)
    add_test(NAME alloc_unit.${name} COMMAND ta_probe ${ARGN})
    set(_env "LD_PRELOAD=${_ta}")
    if(env)
        list(APPEND _env ${env})
    endif()
    set_tests_properties(alloc_unit.${name} PROPERTIES LABELS alloc_unit ENVIRONMENT "${_env}")
endfunction()

add_ta_test(entry_points ""                                        api)
add_ta_test(counters_per_library ""                                counters)
add_ta_test(foreign_free_aborts ""                                 foreign-free)
add_ta_test(double_free_aborts ""                                  double-free)
add_ta_test(interior_free_aborts ""                                interior-free)
add_ta_test(usable_size_foreign_aborts ""                          foreign-usable-size)
add_ta_test(default_alignment ""                                   misalign 0)
add_ta_test(env_misalign "BLASIUS_TA_MISALIGN=16"                  misalign 16)
add_ta_test(env_misalign_48 "BLASIUS_TA_MISALIGN=48"               misalign 48)
add_ta_test(poison_off ""                                          poison 0)
add_ta_test(env_poison "BLASIUS_TA_POISON=1"                       poison 1)
foreach(_e malloc calloc realloc posix_memalign aligned_alloc)
    add_ta_test(env_fail_nth_${_e} "BLASIUS_TA_FAIL_NTH=2;BLASIUS_TA_FAIL_LIB=ta_helper" fail ${_e})
endforeach()
add_ta_test(fail_nth_api ""                                        fail-api)
add_ta_test(threads ""                                             threads)
add_ta_test(dlopen_reentrancy ""                                   dl $<TARGET_FILE:ta_helper>)

# Without the preload the probe must refuse to run the allocator scenarios.
add_test(NAME alloc_unit.not_preloaded COMMAND ta_probe api)
set_tests_properties(alloc_unit.not_preloaded PROPERTIES LABELS alloc_unit WILL_FAIL TRUE)

# --- Allocator matrix ----------------------------------------------------
blasius_register_allocator(glibc "" "libc.so")
blasius_register_allocator(testalloc "${_ta}" "blasius_test_alloc")

if(BLASIUS_ALLOC_MATRIX)
    include(${CMAKE_CURRENT_LIST_DIR}/FetchAllocators.cmake)
endif()

blasius_add_alloc_active_checks(ta_probe)
