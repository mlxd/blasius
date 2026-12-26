# SPDX-License-Identifier: Apache-2.0
#
# Fake providers and the tests that rebind them. Every fixture set is a fresh
# copy of the same names, so one test process can rebind each set once.

set(_fx ${CMAKE_CURRENT_SOURCE_DIR}/fixtures)

# Calls through PLT/GOT even with optimisation, and the GOT inside RELRO.
# Never sanitizer-instrumented, like real providers: the fixtures define the
# same globals on purpose, which ASan would report as an ODR violation.
function(blasius_fake_object target source)
    add_library(${target} SHARED ${source})
    target_compile_options(${target} PRIVATE -O2 -fsemantic-interposition -fno-sanitize=all)
    set_target_properties(${target} PROPERTIES C_VISIBILITY_PRESET default)
endfunction()

blasius_fake_object(blasius_fake_intruder ${_fx}/fake_intruder.c)

function(blasius_fake_set suffix)
    blasius_fake_object(blasius_fake_core_${suffix} ${_fx}/fake_core.c)
    target_link_options(blasius_fake_core_${suffix} PRIVATE -Wl,-z,relro,-z,now)

    blasius_fake_object(blasius_fake_provider_${suffix} ${_fx}/fake_provider.c)
    target_link_libraries(blasius_fake_provider_${suffix} PRIVATE blasius_fake_core_${suffix})
    target_link_options(blasius_fake_provider_${suffix} PRIVATE -Wl,-z,relro,-z,now)

    blasius_fake_object(blasius_fake_lazy_${suffix} ${_fx}/fake_lazy.c)
    target_link_options(blasius_fake_lazy_${suffix} PRIVATE -Wl,-z,lazy)

    blasius_fake_object(blasius_fake_versioned_${suffix} ${_fx}/fake_versioned.c)
    target_sources(blasius_fake_versioned_${suffix} PRIVATE ${_fx}/fake_hidden_v1.S)
    target_link_options(blasius_fake_versioned_${suffix} PRIVATE
        -Wl,-z,relro,-z,now -Wl,--version-script=${_fx}/fake_versioned.map)
    set_property(TARGET blasius_fake_versioned_${suffix} APPEND PROPERTY
        LINK_DEPENDS ${_fx}/fake_versioned.map)
endfunction()

blasius_fake_set(main)
blasius_fake_set(oracle)
blasius_fake_set(owned)

# A Consumer's own library, loaded while a provider opens: one copy
# beside the fake providers, one in another directory.
blasius_fake_object(blasius_fake_bystander_here ${_fx}/fake_bystander.c)
blasius_fake_object(blasius_fake_bystander_elsewhere ${_fx}/fake_bystander.c)
set_target_properties(blasius_fake_bystander_elsewhere PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/elsewhere)

add_executable(blasius_isolation_tests test_elf_rebind.cpp prototype_oracle.c)
target_include_directories(blasius_isolation_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# The prototype header is test-only reference code; keep its warnings quiet.
set_source_files_properties(prototype_oracle.c PROPERTIES COMPILE_OPTIONS "-w"
                            COMPILE_DEFINITIONS _GNU_SOURCE) # dlinfo, dl_iterate_phdr
target_link_libraries(blasius_isolation_tests PRIVATE
    blasius_isolation Catch2::Catch2WithMain ${CMAKE_DL_LIBS})
target_compile_definitions(blasius_isolation_tests PRIVATE
    FAKE_INTRUDER="$<TARGET_FILE:blasius_fake_intruder>"
    FAKE_PROVIDER_MAIN="$<TARGET_FILE:blasius_fake_provider_main>"
    FAKE_LAZY_MAIN="$<TARGET_FILE:blasius_fake_lazy_main>"
    FAKE_VERSIONED_MAIN="$<TARGET_FILE:blasius_fake_versioned_main>"
    FAKE_PROVIDER_ORACLE="$<TARGET_FILE:blasius_fake_provider_oracle>"
    FAKE_LAZY_ORACLE="$<TARGET_FILE:blasius_fake_lazy_oracle>"
    FAKE_VERSIONED_ORACLE="$<TARGET_FILE:blasius_fake_versioned_oracle>"
    FAKE_PROVIDER_OWNED="$<TARGET_FILE:blasius_fake_provider_owned>"
    FAKE_BYSTANDER_HERE="$<TARGET_FILE:blasius_fake_bystander_here>"
    FAKE_BYSTANDER_ELSEWHERE="$<TARGET_FILE:blasius_fake_bystander_elsewhere>"
)
add_dependencies(blasius_isolation_tests
    blasius_fake_intruder
    blasius_fake_provider_main blasius_fake_lazy_main blasius_fake_versioned_main
    blasius_fake_provider_oracle blasius_fake_lazy_oracle blasius_fake_versioned_oracle
    blasius_fake_provider_owned blasius_fake_bystander_here blasius_fake_bystander_elsewhere)

include(Catch)
catch_discover_tests(blasius_isolation_tests TEST_PREFIX "isolation: ")

# Stand-in for BLASius's plain names in global scope: every CBLAS/LAPACKE name,
# plain and _64, prints INTRUDED <name> and exits 42.
add_library(blasius_fake_stubs SHARED fixtures/fake_stubs.c)
target_include_directories(blasius_fake_stubs PRIVATE ${blasius_SOURCE_DIR}/include/blasius ${BLASIUS_GENERATED_DIR}/include/blasius)

# Opt-in MKL timing check on BLASIUS_TEST_MKL_RT. Skips when that file is absent;
# BLASIUS_EXPECT_PROVIDER=mkl turns the skip into a failure.
add_executable(blasius_isolation_mkl_bench test_mkl_rebind.cpp prototype_oracle.c)
target_include_directories(blasius_isolation_mkl_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(blasius_isolation_mkl_bench PRIVATE
    blasius_isolation Catch2::Catch2WithMain ${CMAKE_DL_LIBS})
# The MKL preset's layer names (presets/providers.toml), so the test checks the owned set the
# preset gives.
target_include_directories(blasius_isolation_mkl_bench PRIVATE ${blasius_SOURCE_DIR}/presets/generated)
target_compile_definitions(blasius_isolation_mkl_bench PRIVATE
    BLASIUS_TEST_MKL_RT="${BLASIUS_TEST_MKL_RT}"
    FAKE_STUBS="$<TARGET_FILE:blasius_fake_stubs>")
add_dependencies(blasius_isolation_mkl_bench blasius_fake_stubs)
catch_discover_tests(blasius_isolation_mkl_bench TEST_PREFIX "isolation: "
    PROPERTIES SKIP_RETURN_CODE 4)
