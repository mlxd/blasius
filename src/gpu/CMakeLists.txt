# SPDX-License-Identifier: Apache-2.0
#
# libblasius_gpu (ADR 0019): the experimental GPU Surface, a library beside libblasius that neither
# needs it nor changes it. Added only with BLASIUS_GPU, after the `blasius` target exists. It needs no
# CUDA toolkit to build: cublas.hpp declares what it calls, and the library is opened at run time.

add_library(blasius_gpu SHARED gpu_capi.cpp)
add_library(BLASius::gpu ALIAS blasius_gpu)
target_compile_features(blasius_gpu PRIVATE cxx_std_20)
target_compile_definitions(blasius_gpu PRIVATE BLASIUS_BUILDING)
target_include_directories(blasius_gpu
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${PROJECT_SOURCE_DIR}/src/mgr # dl.hpp, which is header-only
)
target_link_libraries(blasius_gpu PRIVATE ${CMAKE_DL_LIBS})
target_link_options(blasius_gpu PRIVATE "LINKER:--version-script=${PROJECT_SOURCE_DIR}/cmake/blasius_gpu.map")
set_target_properties(blasius_gpu PROPERTIES
    EXPORT_NAME gpu
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    LINK_DEPENDS ${PROJECT_SOURCE_DIR}/cmake/blasius_gpu.map
    VERSION ${BLASIUS_LIB_VERSION}
    SOVERSION ${BLASIUS_SOVERSION}
)

if(BLASIUS_INSTALL)
    install(TARGETS blasius_gpu
            EXPORT BLASiusTargets
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT BLASius_Runtime
                    ${_blasius_namelink}
    )
    install(FILES ${PROJECT_SOURCE_DIR}/include/blasius/blasius_gpu.h
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/blasius
            COMPONENT BLASius_Development
    )
    install(FILES ${PROJECT_SOURCE_DIR}/include/blasius/abi/gpu.hpp
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/blasius/abi
            COMPONENT BLASius_Development
    )
endif()

if(BLASIUS_TESTS)
    # A stand-in for cuBLAS in host memory: with both spellings of every routine, without the 64-bit
    # names (as before cuBLAS 12), and without trsm.
    foreach(_variant IN ITEMS "" _old _gap)
        add_library(test_fake_cublas${_variant} MODULE test_fake_cublas.cpp)
        target_compile_features(test_fake_cublas${_variant} PRIVATE cxx_std_20)
        target_include_directories(test_fake_cublas${_variant} PRIVATE ${PROJECT_SOURCE_DIR}/include)
        string(TOUPPER "FAKE_CUBLAS${_variant}" _definition)
        target_compile_definitions(test_fake_cublas${_variant} PRIVATE ${_definition})
        list(APPEND _fakes ${_definition}="$<TARGET_FILE:test_fake_cublas${_variant}>")
        list(APPEND _fake_targets test_fake_cublas${_variant})
    endforeach()

    # The real cuBLAS libraries to test, on the first GPU. Two versions check that they share a process.
    set(BLASIUS_TEST_CUBLAS "" CACHE STRING "cuBLAS libraries (a list of paths) for the GPU tests; empty skips the tests on a real GPU")
    list(JOIN BLASIUS_TEST_CUBLAS ":" _cublas)

    find_package(Threads REQUIRED)
    add_executable(blasius_gpu_tests test_gpu.cpp test_gpu_c.c)
    target_link_libraries(blasius_gpu_tests PRIVATE blasius_gpu Catch2::Catch2WithMain Threads::Threads ${CMAKE_DL_LIBS})
    target_include_directories(blasius_gpu_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/mgr) # dl.hpp
    target_compile_definitions(blasius_gpu_tests PRIVATE ${_fakes})
    add_dependencies(blasius_gpu_tests ${_fake_targets})
    include(${PROJECT_SOURCE_DIR}/cmake/BlasiusCatch.cmake)
    blasius_catch_discover_tests(blasius_gpu_tests TEST_SPEC "~[cuda]" LABELS gpu)
    blasius_catch_discover_tests(blasius_gpu_tests TEST_SPEC "[cuda]" LABELS gpu ENVIRONMENT "BLASIUS_TEST_CUBLAS=${_cublas}")
endif()
