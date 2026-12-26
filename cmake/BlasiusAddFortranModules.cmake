# SPDX-License-Identifier: Apache-2.0
#
# blasius_add_fortran_modules(<target> [ILP64]): compile BLASius's Fortran modules in your project.
#
#   find_package(BLASius 0.2 REQUIRED)            # or add_subdirectory(blasius)
#   blasius_add_fortran_modules(blas)
#   target_link_libraries(app PRIVATE blas)       # app: use blasius
#
# A compiled module (.mod) is readable by the compiler that wrote it and no other, so BLASius ships
# the modules as source and <target> is a static library of your own project, which brings
# BLASius::blasius along. libblasius itself needs no Fortran run-time library.
#
# The modules (<build>/generated/src/fortran/generated/ in a build, share/blasius/fortran/ installed):
#
#   blasius_config                 Provider choice, Swap, threads
#   blasius                        gemm, gesv and other calls on whole arrays; has blasius_config too
#   blasius_lp64, blasius_ilp64    dgemm, dgesv and every other Fortran name, one module per integer
#                                  width; only where libblasius has those names (BLASius::fortran), and
#                                  not from a build with BLASIUS_FORTRAN_ADAPTERS=OFF, unless it was
#                                  given BLASIUS_LAPACK_SRC
#
# ILP64 compiles the modules, and whatever links <target>, with a 64-bit default INTEGER: module
# blasius then calls the 64-bit routines. Without it they follow your project's own flags.
#
# The project must have Fortran enabled (project(... LANGUAGES Fortran)).

include_guard(GLOBAL)

function(blasius_add_fortran_modules target)
    cmake_parse_arguments(PARSE_ARGV 1 FM "ILP64" "" "")
    if(FM_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "blasius_add_fortran_modules: unknown arguments '${FM_UNPARSED_ARGUMENTS}' (usage: <target> [ILP64])")
    endif()
    # enable_language() inside a function would not reach the caller's compiler variables.
    get_property(_langs GLOBAL PROPERTY ENABLED_LANGUAGES)
    if(NOT "Fortran" IN_LIST _langs)
        message(FATAL_ERROR "blasius_add_fortran_modules: enable Fortran in your project, "
                "e.g. project(<name> LANGUAGES Fortran), before calling it")
    endif()
    get_property(_dir GLOBAL PROPERTY BLASIUS_FORTRAN_MODULE_DIR)
    if(NOT EXISTS ${_dir}/blasius_config.f90)
        message(FATAL_ERROR "blasius_add_fortran_modules: the modules are not at '${_dir}'. They come with the "
                "BLASius_Development install component.")
    endif()

    set(_modules blasius_config blasius)
    if(TARGET BLASius::fortran AND EXISTS ${_dir}/blasius_lp64.f90)
        list(APPEND _modules blasius_lp64 blasius_ilp64)
    endif()
    list(TRANSFORM _modules PREPEND ${_dir}/)
    list(TRANSFORM _modules APPEND .f90)
    add_library(${target} STATIC ${_modules})
    # One directory per target: two of them, of different widths, write files of the same names.
    set(_mod_dir ${CMAKE_CURRENT_BINARY_DIR}/${target}_modules)
    set_target_properties(${target} PROPERTIES
        Fortran_MODULE_DIRECTORY ${_mod_dir} Fortran_FORMAT FREE POSITION_INDEPENDENT_CODE ON)
    target_include_directories(${target} PUBLIC $<BUILD_INTERFACE:${_mod_dir}>)
    target_link_libraries(${target} PUBLIC BLASius::blasius)
    if(FM_ILP64)
        if(CMAKE_Fortran_COMPILER_ID MATCHES "^(Intel|IntelLLVM|NVHPC)$")
            set(_flag -i8)
        else()
            set(_flag -fdefault-integer-8)
        endif()
        target_compile_options(${target} PUBLIC $<$<COMPILE_LANGUAGE:Fortran>:${_flag}>)
    endif()
endfunction()
