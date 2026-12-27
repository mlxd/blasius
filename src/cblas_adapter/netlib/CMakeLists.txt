# SPDX-License-Identifier: Apache-2.0
#
# netlib's CBLAS test suite (CBLAS/testing of the Reference-LAPACK that
# ext/ref-lapack.pin pins, unmodified) against the CBLAS Adapter: levels 1-3, all four precisions,
# both layouts (the drivers' input asks for both), at both index widths.
#
# Each driver is netlib's Fortran program and C test files, linked with
# netlib_shim.cpp, whose cblas_* call the Adapter over a real Fortran BLAS
# loaded at run time (BLASIUS_NETLIB_FORTRAN_BLAS_LP64/_ILP64; the LAPACKE
# Adapter's reference libraries by default, the system OpenBLAS). A driver
# skips when its library won't load. A Fortran compiler is needed for the
# drivers only (CMakeLists.txt one level up enables it).
#
# The error-exit checks replace the library's xerbla_ with the driver's. On ELF
# any library allows that. On macOS the library must be linked with
# `-flat_namespace -interposable_list <a file with _xerbla_>`.
#
# The drivers link the Adapter's objects, not blasius_objects: those carry
# BLASius's own cblas_* dispatch stubs, which would clash with the shim's.

set(BLASIUS_NETLIB_FORTRAN_BLAS_LP64 "${BLASIUS_ADAPTER_REF_LP64}" CACHE STRING
    "LP64 Fortran BLAS (dgemm_) netlib's CBLAS test suite runs the CBLAS Adapter over")
set(BLASIUS_NETLIB_FORTRAN_BLAS_ILP64 "${BLASIUS_ADAPTER_REF_ILP64}" CACHE STRING
    "ILP64 Fortran BLAS (dgemm_, 64-bit integers) netlib's CBLAS test suite runs the CBLAS Adapter over")

set(_netlib ${blasius_ref_lapack_SOURCE_DIR}/CBLAS)

# The sanitizer presets' linker flags reach the Fortran compiler's probe, so
# gfortran reports GCC's sanitizer runtimes as implicit libraries. The drivers
# link with the C++ compiler, whose own runtime they'd clash with.
list(REMOVE_ITEM CMAKE_Fortran_IMPLICIT_LINK_LIBRARIES asan ubsan tsan lsan)

# The level 3 drivers also test ?gemmtr, which BLASius's CBLAS Surface does
# not carry: their input turns it off (the fetched files stay as they are).
foreach(_p s d c z)
    file(READ ${_netlib}/testing/${_p}in3 _in)
    string(REPLACE "cblas_${_p}gemmtr T" "cblas_${_p}gemmtr F" _in "${_in}")
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/${_p}in3 "${_in}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_netlib}/testing/${_p}in3)
endforeach()

set(_adapter_objects
    $<TARGET_OBJECTS:blasius_lapacke_adapter_c32>
    $<TARGET_OBJECTS:blasius_lapacke_adapter_c64>
    $<TARGET_OBJECTS:blasius_lapacke_adapter_cxx>
    $<TARGET_OBJECTS:blasius_cblas_adapter_cxx>
)

foreach(_bits 32 64)
    if(_bits EQUAL 32)
        set(_lib "${BLASIUS_NETLIB_FORTRAN_BLAS_LP64}")
    else()
        set(_lib "${BLASIUS_NETLIB_FORTRAN_BLAS_ILP64}")
    endif()
    set(_shim blasius_netlib_shim${_bits})
    add_library(${_shim} OBJECT netlib_shim.cpp netlib_xerbla.c)
    target_include_directories(${_shim} PRIVATE
        ${PROJECT_SOURCE_DIR}
        ${blasius_SOURCE_DIR}/src/lapacke_adapter
        ${blasius_SOURCE_DIR}/src/config
        ${blasius_SOURCE_DIR}/src/utils
        ${blasius_SOURCE_DIR}/presets/generated
        ${blasius_SOURCE_DIR}/include
        ${BLASIUS_GENERATED_INCLUDE_DIRS}
        ${BLASIUS_GENERATED_SOURCE_DIRS})
    target_compile_definitions(${_shim} PRIVATE BLASIUS_NETLIB_FORTRAN_BLAS="${_lib}"
        $<$<EQUAL:${_bits},64>:BLASIUS_NETLIB_ILP64>)
    target_compile_features(${_shim} PRIVATE cxx_std_20)

    foreach(_p s d c z)
        foreach(_level 1 2 3)
            set(_exe blasius_netlib_x${_p}cblat${_level}_${_bits})
            set(_c ${_netlib}/testing/c_${_p}blas${_level}.c)
            if(_level GREATER 1)
                list(APPEND _c ${_netlib}/testing/c_${_p}${_level}chke.c
                    ${_netlib}/testing/auxiliary.c ${_netlib}/testing/c_xerbla.c)
            endif()
            add_executable(${_exe} ${_netlib}/testing/c_${_p}blat${_level}.f ${_c}
                $<TARGET_OBJECTS:${_shim}> ${_adapter_objects})
            target_include_directories(${_exe} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${_netlib}/include)
            # WeirdNEC: netlib's switch for 64-bit CBLAS_INT in the C files.
            target_compile_definitions(${_exe} PRIVATE $<$<EQUAL:${_bits},64>:WeirdNEC>)
            target_compile_options(${_exe} PRIVATE
                $<$<COMPILE_LANGUAGE:C>:-w>
                $<$<COMPILE_LANGUAGE:Fortran>:-w>
                $<$<AND:$<COMPILE_LANGUAGE:Fortran>,$<EQUAL:${_bits},64>>:-fdefault-integer-8>)
            target_link_libraries(${_exe} PRIVATE blasius_resolver ${CMAKE_DL_LIBS} Threads::Threads)
            # The harness's xerbla_ must interpose the Fortran BLAS's own.
            set_target_properties(${_exe} PROPERTIES ENABLE_EXPORTS ON LINKER_LANGUAGE CXX)
            if(APPLE AND _level EQUAL 1)
                # The shim's weak reference: Apple's ld takes an undefined one only when told.
                target_link_options(${_exe} PRIVATE "LINKER:-U,_cblas_xerbla")
            endif()

            set(_args -DDRIVER=$<TARGET_FILE:${_exe}> -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/${_exe}.out)
            if(_level GREATER 1)
                if(_level EQUAL 2)
                    list(APPEND _args -DINPUT=${_netlib}/testing/${_p}in2)
                else()
                    list(APPEND _args -DINPUT=${CMAKE_CURRENT_BINARY_DIR}/${_p}in3)
                endif()
            endif()
            set(_test cblas_adapter_netlib_${_p}${_level}_${_bits})
            add_test(NAME ${_test}
                COMMAND ${CMAKE_COMMAND} ${_args} -P ${CMAKE_CURRENT_SOURCE_DIR}/run_driver.cmake)
            set_tests_properties(${_test} PROPERTIES
                ENVIRONMENT "OPENBLAS_NUM_THREADS=1"
                SKIP_REGULAR_EXPRESSION "netlib CBLAS suite skipped"
                LABELS "cblas_adapter;netlib")
        endforeach()
    endforeach()
endforeach()
