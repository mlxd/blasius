# SPDX-License-Identifier: Apache-2.0
#
# LAPACKE Adapter: netlib LAPACKE (fetched, pinned in ext/ref-lapack.pin)
# compiled over a provider's Fortran LAPACK. See lapacke_adapter.hpp.
#
# The C sources are compiled twice, once per lapack_int width, with the
# Adapter's lapacke_mangling.h renaming every symbol per width. Everything is
# compiled with hidden visibility and added to libblasius as objects, so
# nothing of the Adapter is exported from libblasius.
project(blasius_lapacke_adapter LANGUAGES C CXX)

set(_lpk_netlib ${blasius_ref_lapack_SOURCE_DIR}/LAPACKE)

file(GLOB _lpk_netlib_sources CONFIGURE_DEPENDS
    ${_lpk_netlib}/src/*.c
    ${_lpk_netlib}/utils/*.c
)
# Replaced by BLASius (adapter_support.c, lapacke_adapter.cpp) or unused; keep
# in sync with REPLACED in tools/gen_lapacke_adapter.py.
list(FILTER _lpk_netlib_sources EXCLUDE REGEX
    "/(lapacke_lsame|lapacke_xerbla|lapacke_nancheck|lapacke_make_complex_float|lapacke_make_complex_double)\\.c$")

set(_lpk_c_sources
    ${_lpk_netlib_sources}
    ${PROJECT_SOURCE_DIR}/fortran_thunks.c
    ${PROJECT_SOURCE_DIR}/adapter_support.c
)

foreach(_bits 32 64)
    set(_tgt blasius_lapacke_adapter_c${_bits})
    add_library(${_tgt} OBJECT ${_lpk_c_sources})
    # The Adapter's lapacke_mangling.h must win over any other on the path.
    target_include_directories(${_tgt} BEFORE PRIVATE
        ${PROJECT_SOURCE_DIR}/include
        ${PROJECT_SOURCE_DIR}
        ${BLASIUS_GENERATED_DIR}/src/lapacke_adapter
        ${_lpk_netlib}/include
    )
    if(_bits EQUAL 64)
        target_compile_definitions(${_tgt} PRIVATE LAPACK_ILP64)
    endif()
    set_target_properties(${_tgt} PROPERTIES
        C_STANDARD 99
        C_EXTENSIONS ON
        C_VISIBILITY_PRESET hidden
        POSITION_INDEPENDENT_CODE ON
    )
endforeach()

# netlib's code is compiled as shipped; its warnings are upstream's.
set_source_files_properties(${_lpk_netlib_sources}
    PROPERTIES COMPILE_OPTIONS "$<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-w>")

add_library(blasius_lapacke_adapter_cxx OBJECT lapacke_adapter.cpp)
# The BLAS slots of a Fortran table come from the CBLAS Adapter (cblas_adapter/generated).
target_include_directories(blasius_lapacke_adapter_cxx PRIVATE ${PROJECT_SOURCE_DIR}/include ${blasius_SOURCE_DIR}/src)
target_include_directories(blasius_lapacke_adapter_cxx PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}>
)
# Not linked to blasius_objects (which takes these objects as sources): the
# include directories it needs are spelled out.
target_include_directories(blasius_lapacke_adapter_cxx PRIVATE
    ${blasius_SOURCE_DIR}/include
    ${BLASIUS_GENERATED_INCLUDE_DIRS}
    ${BLASIUS_GENERATED_SOURCE_DIRS}
    ${blasius_SOURCE_DIR}/src/config
    ${blasius_SOURCE_DIR}/presets/generated
    ${blasius_SOURCE_DIR}/src/utils)
target_compile_features(blasius_lapacke_adapter_cxx PUBLIC cxx_std_20)
set_target_properties(blasius_lapacke_adapter_cxx PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    POSITION_INDEPENDENT_CODE ON
)

set(_lpk_objects
    $<TARGET_OBJECTS:blasius_lapacke_adapter_c32>
    $<TARGET_OBJECTS:blasius_lapacke_adapter_c64>
    $<TARGET_OBJECTS:blasius_lapacke_adapter_cxx>
)

# Built into libblasius (hidden). $<TARGET_OBJECTS> of an object library that
# is itself a source of blasius_objects is not carried through, so the top-level
# CMakeLists adds these to the blasius target (BLASIUS_EXTRA_OBJECTS).
set_property(GLOBAL APPEND PROPERTY BLASIUS_EXTRA_OBJECTS ${_lpk_objects})
# Dispatch (src/mgr/lapacke_composite.cpp) calls into the Adapter, so every
# executable that links blasius_objects directly (tests, internal examples)
# links these objects too.
target_sources(blasius_objects INTERFACE ${_lpk_objects})

if(BLASIUS_TESTS)
    # Reference Fortran LAPACK and native LAPACKE to compare against, per
    # width (dlopen names or paths). Any BSD reference LAPACK works; the
    # system OpenBLAS (BSD) carries both. Tests skip when they don't load.
    set(BLASIUS_ADAPTER_REF_LP64 "libopenblas.so.0" CACHE STRING
        "LP64 library with Fortran LAPACK (dgetrf_) for the Adapter parity tests")
    set(BLASIUS_ADAPTER_REF_ILP64 "libopenblas_64.so.0" CACHE STRING
        "ILP64 library with Fortran LAPACK (dgetrf_) for the Adapter parity tests")
    set(BLASIUS_ADAPTER_NATIVE_LP64 "${BLASIUS_ADAPTER_REF_LP64}" CACHE STRING
        "LP64 native LAPACKE (LAPACKE_dgetrf) compared against the Adapter")
    set(BLASIUS_ADAPTER_NATIVE_ILP64 "${BLASIUS_ADAPTER_REF_ILP64}" CACHE STRING
        "ILP64 native LAPACKE (LAPACKE_dgetrf, 64-bit) compared against the Adapter")

    add_executable(blasius_lapacke_adapter_tests
        test_fortran_mangling.cpp
        test_adapter_fake.cpp
        test_adapter_parity.cpp
    )
    # The tests link blasius_objects directly, which carries the Adapter's own
    # objects, so they reach the Adapter's hidden API.
    target_link_libraries(blasius_lapacke_adapter_tests PRIVATE blasius_objects Catch2::Catch2WithMain)
    target_include_directories(blasius_lapacke_adapter_tests PRIVATE ${PROJECT_SOURCE_DIR})
    target_compile_definitions(blasius_lapacke_adapter_tests PRIVATE
        BLASIUS_ADAPTER_REF_LP64="${BLASIUS_ADAPTER_REF_LP64}"
        BLASIUS_ADAPTER_REF_ILP64="${BLASIUS_ADAPTER_REF_ILP64}"
        BLASIUS_ADAPTER_NATIVE_LP64="${BLASIUS_ADAPTER_NATIVE_LP64}"
        BLASIUS_ADAPTER_NATIVE_ILP64="${BLASIUS_ADAPTER_NATIVE_ILP64}"
    )
    include(Catch)
    # One provider thread: identical inputs then give identical bits on both paths.
    catch_discover_tests(blasius_lapacke_adapter_tests
        PROPERTIES ENVIRONMENT "OPENBLAS_NUM_THREADS=1")

    # Nothing of the Adapter may be exported from libblasius.
    if(BLASIUS_SHARED AND CMAKE_NM)
        add_test(NAME lapacke_adapter_not_exported
            COMMAND ${CMAKE_COMMAND}
                -DLIB=$<TARGET_FILE:blasius>
                -DNM=${CMAKE_NM}
                -P ${PROJECT_SOURCE_DIR}/check_not_exported.cmake)
    endif()
endif()
