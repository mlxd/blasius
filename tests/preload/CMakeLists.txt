# SPDX-License-Identifier: Apache-2.0
#
# The `preload` provider source: fake preloads against the
# real libblasius, with prefixed, compat and override Consumers (`ctest -L
# preload`). The aarch64 run is tests/preload/run_aarch64_qemu.sh.

# BLASIUS_PRELOAD_SOURCES at configure time, in an Apple-targeted configure too.
add_test(NAME preload_sources_configure
         COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${PROJECT_SOURCE_DIR} -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/configure-check
                 "-DGENERATOR=${CMAKE_GENERATOR}"
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/apple_configure_check.cmake)
set_tests_properties(preload_sources_configure PROPERTIES LABELS preload)

# Fake preloads (fake.c): `cblas_ddot(n)` answers FAKE_TAG * 1000 + n.
function(preload_fake target)
    add_library(${target} SHARED fake.c)
    target_compile_definitions(${target} PRIVATE ${ARGN})
endfunction()
preload_fake(preload_fake FAKE_TAG=4 FAKE_64)                        # LP64 plain names, plus `_64`
preload_fake(preload_fake_lp64 FAKE_TAG=4)                           # LP64 plain names only
preload_fake(preload_fake_ilp64_plain FAKE_TAG=5 "FAKE_INT=long long") # ILP64 under plain names
preload_fake(preload_fake_global64 FAKE_TAG=7 FAKE_PLAIN=0 FAKE_64)  # `_64` names only
preload_fake(preload_nodense FAKE_NONE)                              # no dense name
# Named as OpenBLAS objects, so the openblas preset recognises them: LP64
# libopenblas.so.0 (libopenblas.dylib on macOS), and ILP64 libopenblas64_.so.0 under plain names.
set(_preset_suffix ".so.0")
if(APPLE)
    set(_preset_suffix ".dylib")
endif()
preload_fake(preload_preset_lp64 FAKE_TAG=6)
preload_fake(preload_preset_ilp64 FAKE_TAG=8 "FAKE_INT=long long")
set_target_properties(preload_preset_lp64 PROPERTIES OUTPUT_NAME openblas)
set_target_properties(preload_preset_ilp64 PROPERTIES OUTPUT_NAME openblas64_)
set_target_properties(preload_preset_lp64 preload_preset_ilp64 PROPERTIES
    SUFFIX "${_preset_suffix}" NO_SONAME ON LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/preset)

# Consumers of each reference kind (the Consumer scan's, tests/bypass/consumer.c).
set(_consumer ${PROJECT_SOURCE_DIR}/tests/bypass/consumer.c)
add_library(preload_cons_compat SHARED ${_consumer})
target_link_libraries(preload_cons_compat PRIVATE BLASius::compat BLASius::blasius)
add_library(preload_cons_prefixed SHARED ${_consumer})
target_compile_definitions(preload_cons_prefixed PRIVATE CONSUMER_PREFIXED_ONLY)
target_link_libraries(preload_cons_prefixed PRIVATE BLASius::blasius)
add_library(preload_cons_override SHARED ${_consumer})
target_compile_definitions(preload_cons_override PRIVATE CONSUMER_LP64_ONLY)
target_link_libraries(preload_cons_override PRIVATE BLASius::override BLASius::blasius)

# The driver (test_preload.c), and a copy that links libblasius_override so its
# forwarders sit in global scope.
foreach(_exe blasius_preload_test blasius_preload_test_override)
    add_executable(${_exe} test_preload.c)
    set_target_properties(${_exe} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_compile_options(${_exe} PRIVATE -Wall -Wextra -Werror)
    target_include_directories(${_exe} PRIVATE ${PROJECT_SOURCE_DIR}/tests/capi)
    target_link_libraries(${_exe} PRIVATE BLASius::blasius ${CMAKE_DL_LIBS})
    add_dependencies(${_exe} test_swap_provider_a test_swap_provider_b preload_fake preload_fake_lp64 preload_fake_ilp64_plain
                     preload_fake_global64 preload_nodense preload_preset_lp64 preload_preset_ilp64 preload_cons_compat preload_cons_prefixed preload_cons_override)
endforeach()
target_link_libraries(blasius_preload_test_override PRIVATE BLASius::override)
if(NOT APPLE)
    target_link_options(blasius_preload_test_override PRIVATE -Wl,--no-as-needed)
endif()

set(_fx $<TARGET_FILE:test_swap_provider_a> $<TARGET_FILE:test_swap_provider_b>)
set(_fake $<TARGET_FILE:preload_fake>)
set(_fake_lp64 $<TARGET_FILE:preload_fake_lp64>)
set(_ilp64_plain $<TARGET_FILE:preload_fake_ilp64_plain>)
set(_global64 $<TARGET_FILE:preload_fake_global64>)

# name | executable | LD_PRELOAD | arguments after the fixtures, separated by ^
set(_preload_cases
    "serve|blasius_preload_test|$<TARGET_FILE:preload_nodense>:$<TARGET_FILE:BLASius::override>:${_fake}|serve^$<TARGET_FILE:preload_cons_compat>^$<TARGET_FILE:preload_cons_prefixed>^${_fake}"
    "refuse_all|blasius_preload_test|${_ilp64_plain}|refuse^all^${_ilp64_plain}"
    "refuse_widthless|blasius_preload_test|${_ilp64_plain}|refuse^widthless^${_ilp64_plain}"
    "refuse_ilp64_stated|blasius_preload_test|${_ilp64_plain}|refuse^ilp64^${_ilp64_plain}"
    "fallthrough_named_global|blasius_preload_test|${_fake_lp64}|fallthrough^named,global^${_global64}"
    "fallthrough_named|blasius_preload_test|${_fake_lp64}|fallthrough^named^${_global64}"
    "preset_lp64|blasius_preload_test|$<TARGET_FILE:preload_preset_lp64>|preset^lp64^$<TARGET_FILE:preload_preset_lp64>"
    "preset_ilp64|blasius_preload_test|$<TARGET_FILE:preload_preset_ilp64>|preset^ilp64^$<TARGET_FILE:preload_preset_ilp64>"
    "global_own|blasius_preload_test_override||global_own^none^${_fake_lp64}"
    "global_preloaded|blasius_preload_test_override|${_fake_lp64}|global_own^preloaded^${_fake_lp64}"
    "off_unselected|blasius_preload_test|${_fake_lp64}|off^unselected^$<TARGET_FILE:preload_cons_override>^${_fake_lp64}"
    "off_none|blasius_preload_test|${_fake_lp64}|off^none^$<TARGET_FILE:preload_cons_override>^${_fake_lp64}"
    "own|blasius_preload_test||own^$<TARGET_FILE:blasius>^$<TARGET_FILE:BLASius::override>"
    "own_preloaded|blasius_preload_test|$<TARGET_FILE:BLASius::override>|own^$<TARGET_FILE:blasius>^$<TARGET_FILE:BLASius::override>"
    "own_config|blasius_preload_test||own_config^$<TARGET_FILE:BLASius::override>"
    "swap|blasius_preload_test|${_fake_lp64}|swap^$<TARGET_FILE:preload_cons_override>^${_fake_lp64}")
set(_preload_var LD_PRELOAD)
if(APPLE)
    # The preload is DYLD_INSERT_LIBRARIES. Left out: `global`, which is not offered
    # there; the Consumers bound to the preload, because a two-level reference names
    # its library; and an ILP64 OpenBLAS, which has no file name in the macOS presets.
    set(_preload_var DYLD_INSERT_LIBRARIES)
    list(FILTER _preload_cases EXCLUDE REGEX "^(fallthrough_named_global|global_|off_|swap|preset_ilp64)")
endif()
foreach(_case IN LISTS _preload_cases)
    string(REPLACE "|" ";" _fields "${_case}")
    list(GET _fields 0 _name)
    list(GET _fields 1 _exe)
    list(GET _fields 2 _preload)
    list(GET _fields 3 _args)
    string(REPLACE "^" ";" _args "${_args}")
    list(POP_FRONT _args _scenario)
    add_test(NAME preload_${_name} COMMAND ${_exe} ${_scenario} ${_fx} ${_args})
    set_tests_properties(preload_${_name} PROPERTIES LABELS "preload;swap")
    if(_preload)
        set_tests_properties(preload_${_name} PROPERTIES ENVIRONMENT "${_preload_var}=${_preload}")
    endif()
endforeach()
if(APPLE)
    return() # what follows checks ELF rebinding
endif()

# Internals through the library objects: the rebinding rule (tests/isolation's
# pipeline fixtures: pp_p32 preloaded, pp_q32 by path) and a source that was
# not compiled in.
add_executable(blasius_preload_unit preload_unit.cpp)
target_link_libraries(blasius_preload_unit PRIVATE blasius_objects ${CMAKE_DL_LIBS})
target_compile_definitions(blasius_preload_unit PRIVATE PP_Q32="$<TARGET_FILE:pp_q32>")
add_dependencies(blasius_preload_unit pp_q32 pp_p32 test_swap_provider_a)
set(_unit_cases
    "rebind_with|$<TARGET_FILE:pp_p32>"
    "rebind_without|$<TARGET_FILE:pp_p32>"
    "rebind_unavailable|$<TARGET_FILE:pp_p32>"
    "rebind_unavailable_nothing_preloaded|"
    "prime_first|$<TARGET_FILE:pp_p32>"
    "uncompiled|")
foreach(_case IN LISTS _unit_cases)
    string(REPLACE "|" ";" _fields "${_case}")
    list(GET _fields 0 _name)
    list(LENGTH _fields _n)
    set(_scenario ${_name})
    if(_name STREQUAL "rebind_unavailable_nothing_preloaded")
        set(_scenario rebind_unavailable)
    endif()
    add_test(NAME preload_unit.${_name} COMMAND blasius_preload_unit ${_scenario} $<TARGET_FILE:test_swap_provider_a>)
    set_tests_properties(preload_unit.${_name} PROPERTIES LABELS "preload;isolation")
    if(_n GREATER 1)
        list(GET _fields 1 _preload)
        if(_preload)
            set_tests_properties(preload_unit.${_name} PROPERTIES ENVIRONMENT "LD_PRELOAD=${_preload}")
        endif()
    endif()
endforeach()
