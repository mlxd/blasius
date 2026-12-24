# SPDX-License-Identifier: Apache-2.0
#
# CBLAS Adapter: C++ wrappers generated from netlib CBLAS (pinned in
# ext/ref-lapack.pin, never compiled) by tools/gen_cblas_adapter.py,
# serving cblas_* over a provider's Fortran BLAS. See cblas_adapter.hpp.
#
# Compiled with hidden visibility, the wrappers with internal linkage, and
# added to libblasius as objects, so nothing of the Adapter is exported.
project(blasius_cblas_adapter LANGUAGES CXX)

add_library(blasius_cblas_adapter_cxx OBJECT cblas_adapter.cpp)
target_include_directories(blasius_cblas_adapter_cxx PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}>
)
# Not linked to blasius_objects (which takes these objects as sources): the
# include directories it needs are spelled out. The Fortran table is the
# LAPACKE Adapter's (src/lapacke_adapter).
target_include_directories(blasius_cblas_adapter_cxx PRIVATE
    ${blasius_SOURCE_DIR}/src
    ${blasius_SOURCE_DIR}/src/lapacke_adapter
    ${blasius_SOURCE_DIR}/include
    ${BLASIUS_GENERATED_INCLUDE_DIRS}
    ${BLASIUS_GENERATED_SOURCE_DIRS}
    ${blasius_SOURCE_DIR}/src/config
    ${blasius_SOURCE_DIR}/presets/generated
    ${blasius_SOURCE_DIR}/src/utils)
target_compile_features(blasius_cblas_adapter_cxx PUBLIC cxx_std_20)
set_target_properties(blasius_cblas_adapter_cxx PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    POSITION_INDEPENDENT_CODE ON
)
# Clang's function-type check (UBSan `function`) is off only where the
# wrappers call a provider's Fortran routine (FortranFn in
# cblas_adapter_support.hpp). Any other report from the Adapter halts
# under a UBSan build, so the tests that reach it fail instead of printing a
# report nobody reads. Without -fsanitize=function the flag does nothing.
target_compile_options(blasius_cblas_adapter_cxx PRIVATE
    $<$<CXX_COMPILER_ID:Clang>:-fno-sanitize-recover=function>)

set(_cblas_objects $<TARGET_OBJECTS:blasius_cblas_adapter_cxx>)
# Built into libblasius (hidden), as the LAPACKE Adapter's objects are.
set_property(GLOBAL APPEND PROPERTY BLASIUS_EXTRA_OBJECTS ${_cblas_objects})
target_sources(blasius_objects INTERFACE ${_cblas_objects})

if(BLASIUS_TESTS)
    add_executable(blasius_cblas_adapter_tests
        test_cblas_adapter_fake.cpp
        test_cblas_adapter_parity.cpp
    )
    # The tests link blasius_objects directly, which carries the Adapter's own
    # objects, so they reach the Adapter's hidden API.
    target_link_libraries(blasius_cblas_adapter_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
    target_include_directories(blasius_cblas_adapter_tests PRIVATE
        ${PROJECT_SOURCE_DIR} ${blasius_SOURCE_DIR}/src/lapacke_adapter ${blasius_SOURCE_DIR}/src)
    # Reference Fortran BLAS and native CBLAS per width: the LAPACKE Adapter's
    # libraries (the system OpenBLAS by default carries both).
    target_compile_definitions(blasius_cblas_adapter_tests PRIVATE
        BLASIUS_ADAPTER_REF_LP64="${BLASIUS_ADAPTER_REF_LP64}"
        BLASIUS_ADAPTER_REF_ILP64="${BLASIUS_ADAPTER_REF_ILP64}"
        BLASIUS_ADAPTER_NATIVE_LP64="${BLASIUS_ADAPTER_NATIVE_LP64}"
        BLASIUS_ADAPTER_NATIVE_ILP64="${BLASIUS_ADAPTER_NATIVE_ILP64}"
    )
    include(Catch)
    catch_discover_tests(blasius_cblas_adapter_tests
        PROPERTIES ENVIRONMENT "OPENBLAS_NUM_THREADS=1")

    # netlib's CBLAS test suite against the Adapter. Its drivers are Fortran:
    # without a Fortran compiler (or with one the baseline already enabled)
    # nothing else here needs one.
    if(NOT CMAKE_Fortran_COMPILER_LOADED)
        include(CheckLanguage)
        check_language(Fortran)
        if(CMAKE_Fortran_COMPILER)
            enable_language(Fortran)
        endif()
    endif()
    if(CMAKE_Fortran_COMPILER_LOADED)
        add_subdirectory(netlib)
    else()
        message(STATUS "CBLAS Adapter: no Fortran compiler, so netlib's CBLAS test suite is not built")
    endif()

    # The generator: deterministic, and a wrapper of unknown shape fails generation (pytest, cmake/Pytest.cmake).
    blasius_add_pytest(cblas_adapter_generator ${CMAKE_CURRENT_SOURCE_DIR}/test_generator.py
                       --ref-lapack ${blasius_ref_lapack_SOURCE_DIR})

    # Nothing of the Adapter may be exported from libblasius.
    if(BLASIUS_SHARED AND CMAKE_NM)
        add_test(NAME cblas_adapter_not_exported
            COMMAND ${CMAKE_COMMAND}
                -DLIB=$<TARGET_FILE:blasius>
                -DNM=${CMAKE_NM}
                -P ${PROJECT_SOURCE_DIR}/check_not_exported.cmake)
    endif()
endif()
