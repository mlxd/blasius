# SPDX-License-Identifier: Apache-2.0
#
# A Fortran project that uses BLASius's modules, driven by check_modules.py.
#
#   BLASIUS_FROM=installed     find_package(BLASius), on CMAKE_PREFIX_PATH
#   BLASIUS_FROM=subdirectory  add_subdirectory(<BLASIUS_SRC>)
#   EXAMPLE                    the example program of docs/API_FORTRAN.md, as a file
#
# Every program is built twice, with a 32-bit and a 64-bit default INTEGER.
cmake_minimum_required(VERSION 3.24)
project(blasius_fortran_modules_consumer LANGUAGES Fortran)

set(BLASIUS_FROM "installed" CACHE STRING "installed | subdirectory")
if(BLASIUS_FROM STREQUAL "installed")
    find_package(BLASius 0.2 REQUIRED)
else()
    add_subdirectory(${BLASIUS_SRC} blasius EXCLUDE_FROM_ALL)
endif()

blasius_add_fortran_modules(blas)
blasius_add_fortran_modules(blas64 ILP64)

if(CMAKE_Fortran_COMPILER_ID STREQUAL "GNU")
    # -Wno-*: a comparison with an exact constant, and a workspace the test does not read.
    set(_strict -std=f2018 -Wall -Wextra -Werror -Wno-compare-reals -Wno-unused-dummy-argument)
    target_compile_options(blas PRIVATE ${_strict} -fcheck=all)
    target_compile_options(blas64 PRIVATE ${_strict} -fcheck=all)
endif()

# One module of checks per type, from one template. @REAL_ONLY@ and @COMPLEX_ONLY@ start a line that
# only those types have.
foreach(_type IN ITEMS s d c z)
    set(P ${_type})
    set(TYPE real)
    set(REAL_ONLY "")
    set(COMPLEX_ONLY "!")
    if(_type MATCHES "[cz]")
        set(TYPE complex)
        set(REAL_ONLY "!")
        set(COMPLEX_ONLY "")
    endif()
    set(ONE 1d0)
    if(_type MATCHES "[sc]")
        set(ONE 1e0)
    endif()
    configure_file(operations.f90.in operations_${_type}.f90 @ONLY)
    list(APPEND _operations ${CMAKE_CURRENT_BINARY_DIR}/operations_${_type}.f90)
endforeach()

if(TARGET BLASius::fortran)
    foreach(_module IN ITEMS blasius_lp64 blasius_ilp64)
        set(MODULE ${_module})
        set(KIND c_int)
        if(_module STREQUAL "blasius_ilp64")
            set(KIND c_int64_t)
        endif()
        configure_file(names.f90.in names_${_module}.f90 @ONLY)
    endforeach()
endif()

foreach(_lib IN ITEMS blas blas64)
    set(_programs example whole_arrays in_place refuses)
    add_executable(example_${_lib} ${EXAMPLE})
    foreach(_program IN ITEMS whole_arrays in_place refuses)
        add_executable(${_program}_${_lib} ${_program}.f90)
    endforeach()
    target_sources(whole_arrays_${_lib} PRIVATE ${_operations})
    if(TARGET BLASius::fortran)
        # Both width modules in each: their integers don't depend on the program's default INTEGER.
        foreach(_module IN ITEMS blasius_lp64 blasius_ilp64)
            add_executable(${_module}_${_lib} ${CMAKE_CURRENT_BINARY_DIR}/names_${_module}.f90)
            list(APPEND _programs ${_module})
        endforeach()
    endif()
    foreach(_program IN LISTS _programs)
        target_link_libraries(${_program}_${_lib} PRIVATE ${_lib})
        set_target_properties(${_program}_${_lib} PROPERTIES
            Fortran_MODULE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_program}_${_lib}_mod)
    endforeach()
endforeach()
