# SPDX-License-Identifier: Apache-2.0
target_sources(blasius_objects PRIVATE
    aocl_adapter.cpp
    borrowed_arrays.cpp
    conversion.cpp
    mkl_adapter.cpp
    reference_provider.cpp
    sparse_api.cpp
    sparse_products.cpp
    sparse_slots.cpp
)
target_include_directories(blasius_objects PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)

if(BLASIUS_TESTS)
    add_executable(blasius_sparse_tests test_sparse.cpp)
    target_link_libraries(blasius_sparse_tests PRIVATE blasius_objects Catch2::Catch2WithMain)

    include(${PROJECT_SOURCE_DIR}/cmake/BlasiusCatch.cmake)
    catch_discover_tests(blasius_sparse_tests)
    blasius_add_alloc_matrix(TARGET blasius_sparse_tests)

    # The same matrix checks on the reference provider and two fakes.
    add_executable(blasius_sparse_matrix_tests test_sparse_matrix.cpp)
    target_link_libraries(blasius_sparse_matrix_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
    catch_discover_tests(blasius_sparse_matrix_tests)
    add_test(NAME sparse_configured_baseline COMMAND blasius_sparse_matrix_tests "[configured_baseline]")
    set_tests_properties(sparse_configured_baseline PROPERTIES ENVIRONMENT "BLASIUS_SPARSE_BASELINE=copying")

    # Every format, attribute, index base and pair of index widths, against a dense oracle.
    add_executable(blasius_sparse_format_tests test_sparse_formats.cpp)
    target_link_libraries(blasius_sparse_format_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
    catch_discover_tests(blasius_sparse_format_tests)

    # Products and sums of two sparse matrices, against the same oracle.
    add_executable(blasius_sparse_product_tests test_sparse_products.cpp)
    target_link_libraries(blasius_sparse_product_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
    catch_discover_tests(blasius_sparse_product_tests)

    # The same on the vendor libraries, skipped without them. BLASIUS_TEST_MKL_RT names oneMKL; without it,
    # and for AOCL-Sparse without the variable here, BLASIUS_TEST_MKL_LIB and BLASIUS_TEST_AOCL_SPARSE_LIB
    # in the environment do.
    set(BLASIUS_TEST_AOCL_SPARSE_LIB "" CACHE FILEPATH "AOCL-Sparse (libaoclsparse.so) for the sparse vendor tests")
    # The vendors' OpenMP threads spin between two calls, which takes minutes on a busy machine.
    # ThreadSanitizer cannot see into the vendors' own OpenMP runtimes, and reports races there.
    set(_vendor_env KMP_BLOCKTIME=0 "TSAN_OPTIONS=halt_on_error=1:ignore_noninstrumented_modules=1")
    if(EXISTS "${BLASIUS_TEST_MKL_RT}")
        list(APPEND _vendor_env "BLASIUS_TEST_MKL_LIB=${BLASIUS_TEST_MKL_RT}")
    endif()
    if(BLASIUS_TEST_AOCL_SPARSE_LIB)
        # The Python wheel's copy finds the libraries beside it only on the search path.
        get_filename_component(_aocl_sparse_dir "${BLASIUS_TEST_AOCL_SPARSE_LIB}" DIRECTORY)
        list(APPEND _vendor_env "BLASIUS_TEST_AOCL_SPARSE_LIB=${BLASIUS_TEST_AOCL_SPARSE_LIB}"
             "LD_LIBRARY_PATH=${_aocl_sparse_dir}")
    endif()
    add_executable(blasius_sparse_vendor_tests test_sparse_vendors.cpp)
    target_link_libraries(blasius_sparse_vendor_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
    set(_vendor_cases)
    if(APPLE)
        # AOCL has no macOS build, and oneMKL is supported on Linux only. The stand-ins (below, and in
        # blasius_sparse_mkl_tests) check the Adapters' own code.
        set(_vendor_cases TEST_SPEC "~[aocl]~[mkl]")
    endif()
    blasius_catch_discover_tests(blasius_sparse_vendor_tests ${_vendor_cases} ENVIRONMENT ${_vendor_env})

    # AOCL-Sparse comes in a build for each index width. A stand-in for either, which computes with the
    # reference provider's code, lets the same cases check the Adapter without the library.
    set(_reference reference_provider.cpp sparse_products.cpp borrowed_arrays.cpp)
    add_library(test_aocl_sparse_provider MODULE test_aocl_sparse_provider.cpp ${_reference})
    add_library(test_aocl_sparse_provider_64 MODULE test_aocl_sparse_provider_64.cpp ${_reference})
    foreach(_lib IN ITEMS test_aocl_sparse_provider test_aocl_sparse_provider_64)
        target_include_directories(${_lib} PRIVATE $<TARGET_PROPERTY:blasius_objects,INTERFACE_INCLUDE_DIRECTORIES>)
        target_compile_features(${_lib} PRIVATE cxx_std_20)
        add_test(NAME sparse_vendors.${_lib} COMMAND blasius_sparse_vendor_tests "[aocl]")
        set_tests_properties(sparse_vendors.${_lib} PROPERTIES
            ENVIRONMENT "BLASIUS_TEST_AOCL_SPARSE_LIB=$<TARGET_FILE:${_lib}>"
        )
    endforeach()
    add_dependencies(blasius_sparse_vendor_tests test_aocl_sparse_provider test_aocl_sparse_provider_64)

    add_executable(blasius_sparse_aocl_tests test_sparse_aocl.cpp)
    target_link_libraries(blasius_sparse_aocl_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
    target_compile_definitions(blasius_sparse_aocl_tests PRIVATE
        FAKE_AOCL_SPARSE="$<TARGET_FILE:test_aocl_sparse_provider>"
        FAKE_AOCL_SPARSE_64="$<TARGET_FILE:test_aocl_sparse_provider_64>"
    )
    add_dependencies(blasius_sparse_aocl_tests test_aocl_sparse_provider test_aocl_sparse_provider_64)
    catch_discover_tests(blasius_sparse_aocl_tests)

    # on_missing and sparse.on_missing, each scenario in a forked child.
    if(UNIX)
        add_executable(blasius_sparse_on_missing_tests test_sparse_on_missing.cpp)
        target_link_libraries(blasius_sparse_on_missing_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
        target_include_directories(blasius_sparse_on_missing_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
        catch_discover_tests(blasius_sparse_on_missing_tests)
    endif()

    # Injected allocation failures: its own executable, because it replaces operator new.
    add_executable(blasius_sparse_alloc_tests test_sparse_alloc.cpp)
    target_link_libraries(blasius_sparse_alloc_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
    # Clang's static TSan runtime defines operator new too, and the two clash at link time. The
    # test's definition wins over the shared runtime's, which is outside the loader's search path.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_FLAGS MATCHES "-fsanitize=[a-z,]*thread")
        target_link_options(blasius_sparse_alloc_tests PRIVATE -shared-libsan)
        # -frtlib-add-rpath misses the directory of Ubuntu's Clang 18, lib/linux.
        execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-runtime-dir
            OUTPUT_VARIABLE _runtime_dir OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
        set_property(TARGET blasius_sparse_alloc_tests APPEND PROPERTY BUILD_RPATH ${_runtime_dir})
    endif()
    catch_discover_tests(blasius_sparse_alloc_tests)

    # What the MKL Adapter asks of MKL, over a stand-in library, so it needs no oneMKL. The second
    # stand-in is an MKL from before the 64-bit names.
    add_library(test_mkl_sparse_provider MODULE test_mkl_sparse_provider.cpp test_mkl_sparse_provider_64.cpp)
    add_library(test_mkl_sparse_provider_lp64 MODULE test_mkl_sparse_provider.cpp)
    add_library(test_mkl_sparse_provider_old MODULE test_mkl_sparse_provider.cpp test_mkl_sparse_provider_64.cpp
                                                    test_mkl_sparse_provider_old.cpp)
    add_executable(blasius_sparse_mkl_tests test_sparse_mkl.cpp)
    target_link_libraries(blasius_sparse_mkl_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
    target_compile_definitions(blasius_sparse_mkl_tests PRIVATE
        FAKE_MKL_SPARSE="$<TARGET_FILE:test_mkl_sparse_provider>"
        FAKE_MKL_SPARSE_LP64="$<TARGET_FILE:test_mkl_sparse_provider_lp64>"
        FAKE_MKL_SPARSE_OLD="$<TARGET_FILE:test_mkl_sparse_provider_old>"
    )
    add_dependencies(blasius_sparse_mkl_tests test_mkl_sparse_provider test_mkl_sparse_provider_lp64
                     test_mkl_sparse_provider_old)
    catch_discover_tests(blasius_sparse_mkl_tests)

    # Sparse Slots and Swap, labelled `swap` so the `tsan` preset runs them:
    # `ctest --preset tsan -L swap`. Dense Swap fixtures come from src/mgr.
    find_package(Threads REQUIRED)
    add_executable(blasius_sparse_swap_tests test_sparse_swap.cpp)
    target_link_libraries(blasius_sparse_swap_tests PRIVATE blasius_objects Catch2::Catch2WithMain Threads::Threads)
    target_compile_definitions(blasius_sparse_swap_tests PRIVATE SWAP_PROVIDER_A="$<TARGET_FILE:test_swap_provider_a>")
    add_dependencies(blasius_sparse_swap_tests test_swap_provider_a)
    # Only the case with a real oneMKL gets the vendors' environment, which hides races from ThreadSanitizer.
    blasius_catch_discover_tests(blasius_sparse_swap_tests TEST_SPEC "~[system]" LABELS swap)
    if(NOT APPLE) # oneMKL is supported on Linux only
        blasius_catch_discover_tests(blasius_sparse_swap_tests TEST_SPEC "[system]" LABELS swap ENVIRONMENT ${_vendor_env})
    endif()
endif()
