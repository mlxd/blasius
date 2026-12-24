# SPDX-License-Identifier: Apache-2.0
#
# The read-only Consumer scan and the swapped_with_bypass Swap status:
# fake Consumers of each reference kind, against the real
# libblasius, with and without a preloaded provider (`ctest -L bypass`).
# The counting test of the scan skip is src/mgr/test_consumer_scan.cpp. The
# aarch64 run is tests/bypass/run_aarch64_qemu.sh.

# Fake providers of one standard name each, for LD_PRELOAD or a link line.
add_library(bypass_fakeprov SHARED fakeprov.c)
add_library(bypass_fakeprov64 SHARED fakeprov.c)
target_compile_definitions(bypass_fakeprov64 PRIVATE FAKE_ILP64)

# Fake Consumers. Every one depends on libblasius (it calls one prefixed stub).
add_library(bypass_cons_override SHARED consumer.c)
target_link_libraries(bypass_cons_override PRIVATE BLASius::override BLASius::blasius)

# direct: a shared provider ahead of compat, so the loader binds the name to
# it and compat contributes nothing (the provider has no `_64` name).
add_library(bypass_cons_direct SHARED consumer.c)
target_compile_definitions(bypass_cons_direct PRIVATE CONSUMER_LP64_ONLY)
target_link_libraries(bypass_cons_direct PRIVATE bypass_fakeprov BLASius::compat BLASius::blasius)

add_library(bypass_cons_compat SHARED consumer.c)
target_link_libraries(bypass_cons_compat PRIVATE BLASius::compat BLASius::blasius)

add_library(bypass_cons_prefixed SHARED consumer.c)
target_compile_definitions(bypass_cons_prefixed PRIVATE CONSUMER_PREFIXED_ONLY)
target_link_libraries(bypass_cons_prefixed PRIVATE BLASius::blasius)

add_executable(blasius_bypass_test test_bypass.c)
set_target_properties(blasius_bypass_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_options(blasius_bypass_test PRIVATE -Wall -Wextra -Werror)
target_include_directories(blasius_bypass_test PRIVATE ${PROJECT_SOURCE_DIR}/tests/capi)
target_compile_definitions(blasius_bypass_test PRIVATE
    SWAP_PROVIDER_A="$<TARGET_FILE:test_swap_provider_a>"
    SWAP_PROVIDER_B="$<TARGET_FILE:test_swap_provider_b>")
target_link_libraries(blasius_bypass_test PRIVATE BLASius::blasius ${CMAKE_DL_LIBS})
add_dependencies(blasius_bypass_test test_swap_provider_a test_swap_provider_b
                 bypass_fakeprov bypass_fakeprov64
                 bypass_cons_override bypass_cons_direct bypass_cons_compat bypass_cons_prefixed)

set(_fake $<TARGET_FILE:bypass_fakeprov>)
set(_fake64 $<TARGET_FILE:bypass_fakeprov64>)
set(_fake_name $<TARGET_FILE_NAME:bypass_fakeprov>)
set(_fake64_name $<TARGET_FILE_NAME:bypass_fakeprov64>)

# The variable that preloads a library, and the Consumer whose LP64 name the stress test finds
# bypassed. A two-level Mach-O reference names the library it binds to, so a preload takes over none
# of these Consumers there and only the direct one is bypassed.
if(APPLE)
    set(_preload_var DYLD_INSERT_LIBRARIES)
    set(_stress_consumer bypass_cons_direct)
    set(_stress_env "")
else()
    set(_preload_var LD_PRELOAD)
    set(_stress_consumer bypass_cons_override)
    set(_stress_env "LD_PRELOAD=${_fake}")
endif()

# name  consumer  bind  bypassed width  object  preload
set(_bypass_cases
    "override_no_preload\;bypass_cons_override\;now\;none\;-\;"
    "direct_now\;bypass_cons_direct\;now\;lp64\;${_fake_name}\;"
    "direct_lazy\;bypass_cons_direct\;lazy\;lp64\;${_fake_name}\;"
    "compat_preload\;bypass_cons_compat\;now\;none\;-\;${_fake}"
    "compat_preload_lazy\;bypass_cons_compat\;lazy\;none\;-\;${_fake}"
    "prefixed_preload\;bypass_cons_prefixed\;now\;none\;-\;${_fake}")
if(APPLE)
    list(APPEND _bypass_cases
        "override_preload_now\;bypass_cons_override\;now\;none\;-\;${_fake}"
        "override_preload64_now\;bypass_cons_override\;now\;none\;-\;${_fake64}")
else()
    list(APPEND _bypass_cases
        "override_preload_now\;bypass_cons_override\;now\;lp64\;${_fake_name}\;${_fake}"
        "override_preload_lazy\;bypass_cons_override\;lazy\;lp64\;${_fake_name}\;${_fake}"
        "override_preload64_now\;bypass_cons_override\;now\;ilp64\;${_fake64_name}\;${_fake64}"
        "override_preload64_lazy\;bypass_cons_override\;lazy\;ilp64\;${_fake64_name}\;${_fake64}")
endif()
# Concurrency: Swaps, list reads, and loads and unloads (tsan preset: races fail).
find_package(Threads REQUIRED)
add_executable(blasius_bypass_stress stress_bypass.c)
set_target_properties(blasius_bypass_stress PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_options(blasius_bypass_stress PRIVATE -Wall -Wextra -Werror)
target_include_directories(blasius_bypass_stress PRIVATE ${PROJECT_SOURCE_DIR}/tests/capi)
target_compile_definitions(blasius_bypass_stress PRIVATE
    SWAP_PROVIDER_A="$<TARGET_FILE:test_swap_provider_a>"
    SWAP_PROVIDER_B="$<TARGET_FILE:test_swap_provider_b>")
target_link_libraries(blasius_bypass_stress PRIVATE BLASius::blasius Threads::Threads ${CMAKE_DL_LIBS})
add_dependencies(blasius_bypass_stress test_swap_provider_a test_swap_provider_b test_provider
                 bypass_fakeprov ${_stress_consumer})
add_test(NAME bypass_stress
         COMMAND blasius_bypass_stress $<TARGET_FILE:${_stress_consumer}> $<TARGET_FILE:test_provider>)
set_tests_properties(bypass_stress PROPERTIES LABELS "bypass;swap" TIMEOUT 600
                     ENVIRONMENT "${_stress_env}")

foreach(_case IN LISTS _bypass_cases)
    list(GET _case 0 _name)
    list(GET _case 1 _cons)
    list(GET _case 2 _bind)
    list(GET _case 3 _width)
    list(GET _case 4 _object)
    list(GET _case 5 _preload)
    add_test(NAME bypass_${_name}
             COMMAND blasius_bypass_test $<TARGET_FILE:${_cons}> ${_bind} ${_width} ${_object})
    set_tests_properties(bypass_${_name} PROPERTIES LABELS "bypass;swap")
    if(_preload)
        set_tests_properties(bypass_${_name} PROPERTIES ENVIRONMENT "${_preload_var}=${_preload}")
    endif()
endforeach()
