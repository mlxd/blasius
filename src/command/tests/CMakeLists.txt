# SPDX-License-Identifier: Apache-2.0
#
# Tests of the `blasius` command, all in the default preset. Label `info`:
#
#   info.match           every Slot agrees with blasius_get_slot_info and
#                        blasius_explain in a program started the same way
#   info.missing         providers and a config file that aren't there: exit 0
#   info.crash           a provider that dies while loading: exit 0
#   info.usage           the command line of `blasius` and both subcommands
#
# Label `bench`:
#
#   bench unit tests     ranking, the 5% rule and the blasius.toml rewrite
#                        (test_bench_rank.cpp), with made-up timings
#   bench.smoke          both widths at minimal sizes against the Shipped
#                        baseline and fake providers, in a few seconds
#   bench.rank           fake providers of known speed: 5% rule, table order
#                        on a tie, below the Baseline provider dropped
#   bench.threads        one subprocess per provider, each with its family's
#                        thread variable, as the fakes report
#   bench.write          --write=PATH, no --write, and a read-only target
#   bench.install_hook   BLASIUS_BENCH_ON_INSTALL: runs at install; skipped
#                        with a Warning under DESTDIR and when cross-compiling

include(Catch)
add_executable(blasius_bench_rank_tests test_bench_rank.cpp ../bench_rank.cpp)
target_include_directories(blasius_bench_rank_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/.. ${PROJECT_SOURCE_DIR}/src/utils)
target_link_libraries(blasius_bench_rank_tests PRIVATE blasius_spec Catch2::Catch2WithMain)
catch_discover_tests(blasius_bench_rank_tests PROPERTIES LABELS bench)

if(NOT UNIX)
    return()
endif()

# The fake provider of known speed: plain LP64 names, and plain + MKL's _64.
add_library(bench_fake_provider MODULE bench_fake_provider.cpp)
add_library(bench_fake_provider64 MODULE bench_fake_provider.cpp)
target_compile_definitions(bench_fake_provider64 PRIVATE FAKE_WITH_64)
foreach(_fake IN ITEMS bench_fake_provider bench_fake_provider64)
    target_include_directories(${_fake} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../utils)
    target_link_libraries(${_fake} PRIVATE ${CMAKE_DL_LIBS})
endforeach()

set(_bench_modes smoke rank threads write)
if(APPLE)
    # rank, threads and write put two fakes under the file names of MKL and
    # AOCL, words that have no macOS preset.
    set(_bench_modes smoke)
    if(BLASIUS_BASELINE_LINK STREQUAL "none")
        set(_bench_modes "") # smoke compares with the Shipped baseline
    endif()
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    # The same three rank two vendor libraries against each other, and aarch64 has a word for one: armpl.
    set(_bench_modes smoke)
endif()
foreach(_mode IN LISTS _bench_modes)
    add_test(NAME bench.${_mode}
             COMMAND ${CMAKE_COMMAND}
                     -DBENCH=$<TARGET_FILE:blasius_command>
                     -DFAKE=$<TARGET_FILE:bench_fake_provider>
                     -DFAKE64=$<TARGET_FILE:bench_fake_provider64>
                     -DLIBDIR=$<TARGET_FILE_DIR:blasius>
                     -DWORK=${CMAKE_CURRENT_BINARY_DIR}/work_${_mode}
                     -DMODE=${_mode}
                     -DPROCESSOR=${CMAKE_SYSTEM_PROCESSOR}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/bench_e2e.cmake)
    set_tests_properties(bench.${_mode} PROPERTIES LABELS bench TIMEOUT 60)
endforeach()
# Timing runs: not beside each other, so the fakes' known speeds hold.
if("rank" IN_LIST _bench_modes)
    set_tests_properties(bench.rank bench.write PROPERTIES RESOURCE_LOCK blasius_bench_timing)
endif()

add_executable(info_probe info_probe.cpp)
target_link_libraries(info_probe PRIVATE BLASius::blasius)
target_compile_definitions(info_probe PRIVATE BLASIUS_PREFIXED)
foreach(_mode IN ITEMS match missing crash usage)
    add_test(NAME info.${_mode}
             COMMAND ${CMAKE_COMMAND}
                     -DBLASIUS=$<TARGET_FILE:blasius_command>
                     -DPROBE=$<TARGET_FILE:info_probe>
                     -DFAKE=$<TARGET_FILE:bench_fake_provider>
                     -DFAKE64=$<TARGET_FILE:bench_fake_provider64>
                     -DWORK=${CMAKE_CURRENT_BINARY_DIR}/work_info_${_mode}
                     -DMODE=${_mode}
                     -DPROCESSOR=${CMAKE_SYSTEM_PROCESSOR}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/info_e2e.cmake)
    set_tests_properties(info.${_mode} PROPERTIES LABELS info TIMEOUT 120)
endforeach()

add_test(NAME bench.install_hook
         COMMAND ${CMAKE_COMMAND} -DSRC=${PROJECT_SOURCE_DIR} -DWORK=${CMAKE_CURRENT_BINARY_DIR}/work_install_hook
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/install_hook.cmake)
set_tests_properties(bench.install_hook PROPERTIES LABELS bench TIMEOUT 120)
