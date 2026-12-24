# SPDX-License-Identifier: Apache-2.0
# In-tree examples: link the `blasius` library target directly.
#
#   target_link_libraries(my_app PRIVATE blasius)
#
# is the whole integration story, for the C API and for the header-only C++
# wrapper (<blasius/blasius.hpp>) alike: the target carries the public include
# directory and libblasius (shared unless BLASIUS_SHARED=OFF). The wrapper calls
# only libblasius's exported C functions, so no example links anything internal.

# 1. Zero-configuration dispatch, both index widths.
add_executable(example_dense_dispatch dense_dispatch.c)
target_link_libraries(example_dense_dispatch PRIVATE blasius)

# 2. Provider selection from code, through the C++ wrapper.
add_executable(example_programmatic_provider programmatic_provider.cpp)
target_link_libraries(example_programmatic_provider PRIVATE BLASius::blasius)

# 3. BLASius-owned sparse surface.
add_executable(example_sparse_csr sparse_csr.c)
target_link_libraries(example_sparse_csr PRIVATE blasius)

if(UNIX AND NOT APPLE)
    target_link_libraries(example_dense_dispatch PRIVATE m)
    target_link_libraries(example_sparse_csr PRIVATE m)
endif()

# 4. Link-time override: a strong cblas_* definition resolved before BLASius's
#    standard-name trampolines removes BLASius from the call path entirely (no
#    dlopen, no indirection). The source asks for the standard names
#    (BLASIUS_COMPAT) and the link line decides who answers them: the provider
#    must precede BLASius::compat, which then supplies only the names the
#    provider does not define (here the _64 spellings, never called under
#    --lp64). Link order is what does it.
find_library(EXAMPLE_SYSTEM_BLAS NAMES openblas cblas blas)
if(EXAMPLE_SYSTEM_BLAS)
    add_executable(example_strong_link dense_dispatch.c)
    target_compile_definitions(example_strong_link PRIVATE BLASIUS_COMPAT)
    target_link_libraries(example_strong_link PRIVATE ${EXAMPLE_SYSTEM_BLAS} BLASius::compat BLASius::blasius)
    if(UNIX AND NOT APPLE)
        target_link_libraries(example_strong_link PRIVATE m)
    endif()
    message(STATUS "examples: strong-link demo against ${EXAMPLE_SYSTEM_BLAS}")
else()
    message(STATUS "examples: no system BLAS found, skipping the strong-link demo")
endif()

# 5. LD_PRELOAD override. BLASIUS_COMPAT again asks for the standard name, and
#    BLASius::override (libblasius_override.so) leaves it as a dynamic
#    reference: preloaded objects precede DT_NEEDED libraries in the loader's
#    search scope, so a preloaded provider answers and BLASius is bypassed;
#    without one the weak forwarder sends the call through dispatch.
#
#    Needs the shared libblasius: against a static one there is no stub for a
#    shared forwarder library to call.
if(TARGET BLASius::override)
    add_executable(example_preload_client preload_client.c)
    target_link_libraries(example_preload_client PRIVATE BLASius::override BLASius::blasius)
else()
    message(STATUS "examples: BLASIUS_SHARED=OFF, skipping the LD_PRELOAD demo")
endif()

# 6. A provider that wraps another one and counts the calls to each routine.
#    To BLASius it is an ordinary provider library, opened at run time, so the
#    client does not link it. It calls back into the program's libblasius for
#    the wrapped provider, which therefore has to be the shared one.
if(TARGET BLASius::override)
    find_package(Threads REQUIRED)
    add_library(example_counting_provider MODULE counting_provider.cpp)
    set_target_properties(example_counting_provider PROPERTIES CXX_VISIBILITY_PRESET hidden)
    target_link_libraries(example_counting_provider PRIVATE BLASius::blasius)
    add_executable(example_counting_client counting_client.cpp)
    target_link_libraries(example_counting_client PRIVATE BLASius::blasius Threads::Threads)
else()
    message(STATUS "examples: BLASIUS_SHARED=OFF, skipping the counting provider")
endif()

# Tests: every self-contained example runs under CTest (label: example), so an
# example that stops compiling or stops working fails the default workflow.
#
# They need a provider. With the Shipped baseline linked (the default) the
# registry finds it and both widths run. Without it (BLASIUS_BASELINE_LINK=none)
# a system BLAS stands in through BLASIUS_BLAS_LIB, LP64 only; with neither, the
# runs are not registered and only the build check remains.
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    set(_ex_args_both "")
    set(_ex_env "")
    set(_ex_run TRUE)
    if(BLASIUS_BASELINE_LINK STREQUAL "none")
        if(EXAMPLE_SYSTEM_BLAS)
            set(_ex_args_both "--lp64")
            set(_ex_env "BLASIUS_BLAS_LIB=${EXAMPLE_SYSTEM_BLAS}")
        else()
            set(_ex_run FALSE)
            message(STATUS "examples: no baseline and no system BLAS, example tests not registered")
        endif()
    endif()

    function(blasius_add_example_test name target)
        add_test(NAME example_${name} COMMAND $<TARGET_FILE:${target}> ${ARGN})
        set_tests_properties(example_${name} PROPERTIES LABELS example TIMEOUT 60)
        if(_ex_env)
            set_property(TEST example_${name} PROPERTY ENVIRONMENT "${_ex_env}")
        endif()
    endfunction()

    # Needs no provider.
    blasius_add_example_test(sparse_csr example_sparse_csr)
    if(TARGET example_strong_link)
        # The provider is on the link line; LP64 only (the _64 spellings are
        # BLASius::compat's, which has no provider to call).
        add_test(NAME example_strong_link COMMAND example_strong_link --lp64)
        set_tests_properties(example_strong_link PROPERTIES LABELS example TIMEOUT 60)
    endif()
    if(_ex_run)
        blasius_add_example_test(dense_dispatch example_dense_dispatch ${_ex_args_both})
        blasius_add_example_test(programmatic_provider example_programmatic_provider)
        if(TARGET example_preload_client)
            blasius_add_example_test(preload_client example_preload_client)
        endif()
        if(TARGET example_counting_provider)
            set(_ex_counting $<TARGET_FILE:example_counting_provider>)
            set(_ex_counted "")
            if(BLASIUS_BASELINE_LINK STREQUAL "none")
                set(_ex_counted "BLASIUS_COUNTED_LP64_PROVIDER=${EXAMPLE_SYSTEM_BLAS}")
            endif()
            # Exact counts from several threads.
            blasius_add_example_test(counting_provider example_counting_client ${_ex_counting} ${_ex_args_both})
            set_property(TEST example_counting_provider APPEND PROPERTY ENVIRONMENT ${_ex_counted})
            # The report of a program that knows nothing of it, selected by environment alone. With
            # `nancheck` set, a Swap calls the provider's LAPACKE_set_nancheck, which must not deadlock.
            add_test(NAME example_counting_report COMMAND example_dense_dispatch --lp64)
            set_tests_properties(example_counting_report PROPERTIES LABELS example TIMEOUT 60
                ENVIRONMENT "BLASIUS_DENSE_LP64_PROVIDER=${_ex_counting};BLASIUS_NANCHECK=on;${_ex_counted}"
                PASS_REGULAR_EXPRESSION "counting provider: cblas_dgemm 1\n")
        endif()
    endif()
endif()
