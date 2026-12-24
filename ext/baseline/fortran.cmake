# SPDX-License-Identifier: Apache-2.0
#
# LAPACK flavour and Fortran compiler of the Shipped baseline (ADR 0006,
# ADR 0011). Included by CMakeLists.txt.
#
#   BLASIUS_LAPACK_FLAVOUR    C (OpenBLAS's C_LAPACK) | Fortran
#   BLASIUS_FORTRAN_COMPILER  gfortran | flang (LLVM Flang) | empty
#
# Both default per platform from lapack/platform_defaults.txt (unlisted: C, and
# gfortran for a Fortran build; Linux: Fortran with LLVM Flang, ADR 0011). An
# explicit compiler, CMAKE_Fortran_COMPILER or FC, is an alternative to
# BLASIUS_FORTRAN_COMPILER: its kind comes from its compiler ID, and a
# BLASIUS_FORTRAN_COMPILER that names another kind is an error. The Fortran
# compiler of a build directory is fixed by its first configure, so changing
# its kind needs a fresh build directory; a new version of the same compiler is
# picked up in place (_blasius_compiler_identity below).
#
# No silent fallback: a missing or too old Flang is a
# configure error naming the escapes, BLASIUS_FORTRAN_COMPILER=gfortran and
# BLASIUS_LAPACK_FLAVOUR=C. Nothing switches compiler or flavour by itself.
#
# Defines:
#   _blasius_enable_fortran()   macro: picks the compiler, enables Fortran, and
#                               sets _blasius_fc_kind (gfortran | flang).
#   _blasius_nested_fortran_toolchain(<out-var>)
#                               toolchain file for the nested OpenBLAS builds.
#   _blasius_nested_gfortran_flags(<ilp64> <c-var> <fortran-var>)
#                               the gfortran flags passed to OpenBLAS by
#                               compiler ID, not file name.
#   _blasius_compiler_identity(<out-var>)
#                               the compilers that build the baseline, as one
#                               string (a change rebuilds it).
#
# What the build chose is readable after add_subdirectory (CMakeLists.txt):
# the INTERNAL cache entries BLASIUS_BASELINE_LAPACK (C | Fortran) and
# BLASIUS_BASELINE_FORTRAN_COMPILER (gfortran | flang | empty), and the same
# as the target properties BLASIUS_LAPACK_FLAVOUR and BLASIUS_FORTRAN_COMPILER
# on each blasius_openblas_<width> library target.

## Platform defaults ---------------------------------------------------------

string(TOLOWER "${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}" _platform_id)
set(_default_flavour C)
set(_default_fc gfortran)
set(_platform_defaults ${CMAKE_CURRENT_LIST_DIR}/lapack/platform_defaults.txt)
file(STRINGS ${_platform_defaults} _lines REGEX "^[ \t]*[^# \t]")
foreach(_l IN LISTS _lines)
    separate_arguments(_f UNIX_COMMAND "${_l}")
    list(GET _f 0 _p)
    if(NOT _p STREQUAL _platform_id)
        continue()
    endif()
    list(LENGTH _f _n)
    if(_n GREATER 1)
        list(GET _f 1 _default_flavour)
    endif()
    if(_n GREATER 2)
        list(GET _f 2 _default_fc)
    endif()
    if(_n LESS 2 OR _n GREATER 3 OR NOT _default_flavour MATCHES "^(C|Fortran)$"
       OR NOT _default_fc MATCHES "^(gfortran|flang)$")
        message(FATAL_ERROR "${_platform_defaults}: bad line for ${_platform_id}: '${_l}'")
    endif()
endforeach()

## LLVM Flang version floor ---------------------------------------------------

# The oldest LLVM Flang major the Shipped baseline accepts:
# the lowest major that builds both widths and passes the LAPACK gate with
# lapack/known_failures/linux-x86_64/fortran_flang.txt. tools/ci/baseline.py
# reads this line. Evidence (2026-11-27, OpenBLAS 0.3.34, both widths, the
# full gate: 94 driver runs per width; x86_64):
#   flang 19.1.7 (Debian trixie flang-19, gcc 14, debian:trixie-slim): LP64
#     passes; ILP64 fails 12 runs beyond the list: ?SYGV/?SPGV/?HEGV/?HPGV
#     return INFO 5-6 (xeigtst{s,d,c,z}_*sg), SPTEQR INFO 19 (xeigtst{s,c}_
#     sep/se2), and xlintst{s,d,c,z} threshold failures (CGB 9/28938).
#   flang 20.1.8 (apt.llvm.org flang-20, gcc 14, same container): passes.
#   flang 23.1.1 (Arch, the host, gcc 16): passes.
# Majors below 19 were not tried: a floor under a failing major would admit it.
set(_blasius_flang_floor 20)

## Options -------------------------------------------------------------------

# BLASIUS_OPENBLAS_FORTRAN=ON|OFF folded into BLASIUS_LAPACK_FLAVOUR.
if(DEFINED BLASIUS_OPENBLAS_FORTRAN)
    if(NOT DEFINED BLASIUS_LAPACK_FLAVOUR)
        if(BLASIUS_OPENBLAS_FORTRAN)
            set(BLASIUS_LAPACK_FLAVOUR Fortran CACHE STRING "")
        else()
            set(BLASIUS_LAPACK_FLAVOUR C CACHE STRING "")
        endif()
    endif()
    message(DEPRECATION "BLASIUS_OPENBLAS_FORTRAN is replaced by "
            "BLASIUS_LAPACK_FLAVOUR=C|Fortran (now ${BLASIUS_LAPACK_FLAVOUR}).")
    unset(BLASIUS_OPENBLAS_FORTRAN CACHE)
endif()

set(BLASIUS_LAPACK_FLAVOUR "${_default_flavour}" CACHE STRING
    "LAPACK flavour of the Shipped baseline: C (C_LAPACK) | Fortran (default per platform, lapack/platform_defaults.txt)")
set_property(CACHE BLASIUS_LAPACK_FLAVOUR PROPERTY STRINGS C Fortran)
set(BLASIUS_FORTRAN_COMPILER "" CACHE STRING
    "Fortran compiler: gfortran | flang (LLVM Flang). Empty: CMAKE_Fortran_COMPILER or FC if given, else the platform default")
set_property(CACHE BLASIUS_FORTRAN_COMPILER PROPERTY STRINGS "" gfortran flang)

string(TOLOWER "${BLASIUS_LAPACK_FLAVOUR}" _flavour_lc)
if(_flavour_lc STREQUAL "c")
    set(_lapack_flavour C)
elseif(_flavour_lc STREQUAL "fortran")
    set(_lapack_flavour Fortran)
else()
    message(FATAL_ERROR "BLASIUS_LAPACK_FLAVOUR must be C or Fortran, got '${BLASIUS_LAPACK_FLAVOUR}'.")
endif()
if(NOT BLASIUS_FORTRAN_COMPILER MATCHES "^(gfortran|flang|)$")
    message(FATAL_ERROR "BLASIUS_FORTRAN_COMPILER must be gfortran, flang or empty, "
            "got '${BLASIUS_FORTRAN_COMPILER}'.")
endif()

## Compiler ------------------------------------------------------------------

# The first line of `<compiler> --version`, the compiler's full version string
# (empty if it doesn't answer).
function(_blasius_version_line compiler out)
    execute_process(COMMAND "${compiler}" --version
                    OUTPUT_VARIABLE _o ERROR_QUIET RESULT_VARIABLE _rc)
    string(REGEX MATCH "^[^\n]*" _line "${_o}")
    string(STRIP "${_line}" _line)
    set(${out} "${_line}" PARENT_SCOPE)
endfunction()

# The one message for a Flang that is missing or below the floor: it names the
# install and both escapes, and nothing is chosen in their place.
function(_blasius_flang_error what)
    if(_lapack_flavour STREQUAL "C")
        # C_LAPACK needs Fortran only for the LAPACK gate's drivers.
        message(FATAL_ERROR "${what} The LAPACK gate (BLASIUS_LAPACK_TESTS) builds its "
                "drivers with LLVM Flang, the default Fortran compiler on ${_platform_id}. "
                "Install LLVM Flang ${_blasius_flang_floor} or newer (docs/USAGE.md lists "
                "the packages), or use -DBLASIUS_FORTRAN_COMPILER=gfortran.")
    endif()
    message(FATAL_ERROR "${what} The Shipped baseline on ${_platform_id} is Fortran LAPACK "
            "built with LLVM Flang (ADR 0011). Either install LLVM Flang "
            "${_blasius_flang_floor} or newer (docs/USAGE.md lists the packages), "
            "or choose another baseline explicitly: -DBLASIUS_FORTRAN_COMPILER=gfortran "
            "(Fortran LAPACK built with gfortran, the fallback for source builds) or "
            "-DBLASIUS_LAPACK_FLAVOUR=C (OpenBLAS's C_LAPACK). Nothing is chosen automatically.")
endfunction()

# LLVM Flang below the floor is a configure error. The version comes from
# `--version` (as in tools/ci/baseline.py), else from CMake's detection.
function(_blasius_check_flang_floor)
    if(_blasius_fc_version MATCHES "flang(-new)? version ([0-9]+)")
        set(_major ${CMAKE_MATCH_2})
    else()
        string(REGEX MATCH "^[0-9]+" _major "${CMAKE_Fortran_COMPILER_VERSION}")
    endif()
    if(_major AND _major LESS _blasius_flang_floor)
        _blasius_flang_error("${CMAKE_Fortran_COMPILER} is LLVM Flang ${_major} \
(${_blasius_fc_version}), below the floor of ${_blasius_flang_floor}.")
    endif()
endfunction()

# A Fortran compiler upgraded in place (same path, new version) keeps CMake's
# old detection (CMakeFiles/<version>/CMakeFortranCompiler.cmake: version,
# runtime libraries), so it is detected again when its --version changes.
function(_blasius_redetect_changed_fortran)
    set(_fc "${CMAKE_Fortran_COMPILER}")
    if(NOT _fc)
        set(_fc "$ENV{FC}")
    endif()
    if(NOT _fc)
        return()
    endif()
    separate_arguments(_fc_cmd UNIX_COMMAND "${_fc}")
    list(GET _fc_cmd 0 _fc)
    _blasius_version_line("${_fc}" _now)
    set(_detected ${CMAKE_PLATFORM_INFO_DIR}/CMakeFortranCompiler.cmake)
    if(EXISTS "${_detected}" AND DEFINED _BLASIUS_FC_DETECTED_VERSION
       AND NOT _now STREQUAL _BLASIUS_FC_DETECTED_VERSION)
        message(STATUS "Fortran compiler ${_fc} changed version "
                       "('${_BLASIUS_FC_DETECTED_VERSION}' -> '${_now}'): detecting it again")
        file(REMOVE "${_detected}")
    endif()
    set(_BLASIUS_FC_DETECTED_VERSION "${_now}" CACHE INTERNAL "")
endfunction()

# Must run at file scope (enable_language), hence a macro.
macro(_blasius_enable_fortran)
    if(NOT CMAKE_Fortran_COMPILER_LOADED)
        if(NOT CMAKE_Fortran_COMPILER AND "$ENV{FC}" STREQUAL "")
            # No explicit compiler: the chosen kind, else the platform default.
            if(BLASIUS_FORTRAN_COMPILER)
                set(_want_fc ${BLASIUS_FORTRAN_COMPILER})
            else()
                set(_want_fc ${_default_fc})
            endif()
            if(_want_fc STREQUAL "flang")
                find_program(BLASIUS_FLANG_EXECUTABLE NAMES flang flang-new)
                set(_found_fc "${BLASIUS_FLANG_EXECUTABLE}")
            else()
                find_program(BLASIUS_GFORTRAN_EXECUTABLE NAMES gfortran)
                set(_found_fc "${BLASIUS_GFORTRAN_EXECUTABLE}")
            endif()
            if(NOT _found_fc AND _want_fc STREQUAL "flang")
                _blasius_flang_error("LLVM Flang (flang or flang-new) was not found on PATH.")
            elseif(NOT _found_fc)
                message(FATAL_ERROR "The Fortran compiler gfortran was not found: install "
                        "gfortran, or name one with -DCMAKE_Fortran_COMPILER=<path>.")
            endif()
            set(CMAKE_Fortran_COMPILER "${_found_fc}" CACHE FILEPATH "Fortran compiler")
        endif()
        _blasius_redetect_changed_fortran()
        enable_language(Fortran)
    endif()
    # The kind comes from the compiler ID, whichever way the compiler was named.
    if(CMAKE_Fortran_COMPILER_ID STREQUAL "GNU")
        set(_blasius_fc_kind gfortran)
    elseif(CMAKE_Fortran_COMPILER_ID STREQUAL "LLVMFlang")
        set(_blasius_fc_kind flang)
    elseif(CMAKE_Fortran_COMPILER_ID STREQUAL "Flang")
        message(FATAL_ERROR "${CMAKE_Fortran_COMPILER} is classic Flang (or AOCC Flang, which "
                "is built on it), which the Shipped baseline doesn't support: use LLVM Flang "
                "(flang, flang-new). CMake older than 3.24 can't tell LLVM Flang from classic Flang.")
    else()
        message(FATAL_ERROR "${CMAKE_Fortran_COMPILER} (${CMAKE_Fortran_COMPILER_ID}) is not a "
                "supported Fortran compiler for the Shipped baseline: use gfortran or LLVM Flang.")
    endif()
    _blasius_version_line("${CMAKE_Fortran_COMPILER}" _blasius_fc_version)
    if(_blasius_fc_kind STREQUAL "flang")
        _blasius_check_flang_floor()
    endif()
    if(BLASIUS_FORTRAN_COMPILER AND NOT BLASIUS_FORTRAN_COMPILER STREQUAL _blasius_fc_kind)
        message(FATAL_ERROR "BLASIUS_FORTRAN_COMPILER=${BLASIUS_FORTRAN_COMPILER}, but the Fortran "
                "compiler is ${CMAKE_Fortran_COMPILER} (${_blasius_fc_kind}). Make them agree, or "
                "drop one of them. A build directory keeps the Fortran compiler of its first "
                "configure: to change it, use a fresh build directory.")
    endif()
endmacro()

# OpenBLAS (0.3.34, cmake/f_check.cmake and fc.cmake) applies its gfortran
# settings only to a compiler whose file name is exactly gfortran, so
# aarch64-linux-gnu-gfortran or gfortran-14 would silently build ILP64 LAPACK
# with 32-bit INTEGER and LP64 LAPACK without -frecursive. BLASius therefore
# passes the settings itself, keyed on the compiler ID (_blasius_fc_kind),
# whatever the file name is. They are what OpenBLAS adds for the exact name, as
# seen in its build output:
#   C      -DF_INTERFACE_GFORT   the complex-return convention of gfortran
#                                (RETURN_BY_PACKED on x86_64)
#   Fortran -frecursive -fno-optimize-sibling-calls -fno-tree-vectorize
#           and, for ILP64, -fdefault-integer-8
# For the plain name OpenBLAS adds them as well; a repeated gfortran flag or
# -D is harmless, so nothing here depends on the name. LLVM Flang gets
# nothing: OpenBLAS keys it on its compiler ID already.
#
# _blasius_nested_gfortran_flags(<ilp64> <c-var> <fortran-var>) sets the two
# variables, in the caller's scope, to the flag strings (empty unless the
# Fortran compiler is gfortran). <ilp64> is 1 or 0.
function(_blasius_nested_gfortran_flags ilp64 c_var fortran_var)
    set(_c "")
    set(_f "")
    if(_blasius_fc_kind STREQUAL "gfortran")
        set(_c "-DF_INTERFACE_GFORT")
        set(_f "-frecursive -fno-optimize-sibling-calls -fno-tree-vectorize")
        if(ilp64)
            string(APPEND _f " -fdefault-integer-8")
        endif()
    endif()
    set(${c_var} "${_c}" PARENT_SCOPE)
    set(${fortran_var} "${_f}" PARENT_SCOPE)
endfunction()

# The toolchain file of the nested OpenBLAS builds: the original one, if any,
# then the Fortran compiler (a toolchain file that sets CMAKE_Fortran_COMPILER
# overrides a -D).
function(_blasius_nested_fortran_toolchain out)
    set(_dir ${CMAKE_CURRENT_BINARY_DIR}/fortran)
    set(_text "# Generated by ext/baseline/fortran.cmake for the nested OpenBLAS builds.\n")
    if(CMAKE_TOOLCHAIN_FILE)
        string(APPEND _text "include(\"${CMAKE_TOOLCHAIN_FILE}\")\n")
    endif()
    string(APPEND _text "set(CMAKE_Fortran_COMPILER \"${CMAKE_Fortran_COMPILER}\")\n")
    file(WRITE ${_dir}/toolchain.cmake "${_text}")
    set(${out} ${_dir}/toolchain.cmake PARENT_SCOPE)
endfunction()

# Records the baseline's flavour, Fortran compiler, threading variant and
# OpenMP runtime family (_baseline_lapack, _baseline_fc, _baseline_threading,
# _baseline_omp) as INTERNAL cache entries, for code outside this directory.
function(_blasius_record_baseline_choice)
    set(BLASIUS_BASELINE_LAPACK "${_baseline_lapack}" CACHE INTERNAL
        "LAPACK flavour of the Shipped baseline in use: C | Fortran")
    set(BLASIUS_BASELINE_FORTRAN_COMPILER "${_baseline_fc}" CACHE INTERNAL
        "Fortran compiler of the Shipped baseline in use: gfortran | flang | empty (C)")
    set(BLASIUS_BASELINE_THREADING_BUILT "${_baseline_threading}" CACHE INTERNAL
        "Threading variant of the Shipped baseline in use: pthreads | openmp | serial | empty (no baseline)")
    set(BLASIUS_BASELINE_OPENMP_FAMILY "${_baseline_omp}" CACHE INTERNAL
        "OpenMP runtime family the Shipped baseline links: none | gnu | llvm | intel | empty (no baseline)")
endfunction()

# The compilers that build the baseline, as one string: the Fortran compiler's
# path and --version line (a Fortran build), and the C compiler's path, ID and
# version. CMakeLists.txt rebuilds the nested OpenBLAS builds when it changes,
# since neither CMake nor Ninja rebuilds objects for a new compiler binary.
function(_blasius_compiler_identity out)
    set(_id "C: ${CMAKE_C_COMPILER} ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION}")
    if(_baseline_fc)
        string(APPEND _id "\nFortran: ${CMAKE_Fortran_COMPILER} ${_blasius_fc_version}")
    endif()
    set(${out} "${_id}" PARENT_SCOPE)
endfunction()

# A JSON string literal for <value>.
function(_blasius_json_string out value)
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\"" "\\\"" value "${value}")
    string(REPLACE "\t" "\\t" value "${value}")
    set(${out} "\"${value}\"" PARENT_SCOPE)
endfunction()

# baseline-build.json, the build record of a baseline built here: what it was
# built from and with. Written at configure time to <path>.
#   openblas_version          BLASIUS_OPENBLAS_VERSION
#   lapack_flavour            C | Fortran
#   fortran_compiler          gfortran | flang | null (C)
#   fortran_compiler_version  the Fortran compiler's --version line | null (C)
#   c_compiler                the C compiler's CMake ID and version
#   threading                 pthreads | openmp | serial (BLASIUS_BASELINE_THREADING, default pthreads)
#   openmp_family             none | gnu | llvm | intel: the OpenMP runtime linked
#   target                    OpenBLAS TARGET (openblas_targets.txt), "" if none
#   num_threads               OpenBLAS NUM_THREADS, the thread cap
#   openblas_flags            every OpenBLAS flag passed beyond the pipeline-fixed
#                             ones (CMakeLists.txt _openblas_flags), one item per flag
#   widths                    the widths built
function(_blasius_write_build_record path)
    set(_j "{}")
    foreach(_pair "openblas_version|${BLASIUS_OPENBLAS_VERSION}"
                  "lapack_flavour|${_baseline_lapack}"
                  "c_compiler|${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION}"
                  "threading|${_baseline_threading}"
                  "openmp_family|${_baseline_omp}"
                  "target|${_target}"
                  "num_threads|${_blasius_openblas_num_threads}")
        string(FIND "${_pair}" "|" _bar)
        string(SUBSTRING "${_pair}" 0 ${_bar} _k)
        math(EXPR _bar "${_bar} + 1")
        string(SUBSTRING "${_pair}" ${_bar} -1 _v)
        _blasius_json_string(_v "${_v}")
        string(JSON _j SET "${_j}" ${_k} "${_v}")
    endforeach()
    if(_baseline_fc)
        _blasius_json_string(_kind "${_baseline_fc}")
        _blasius_json_string(_ver "${_blasius_fc_version}")
    else()
        set(_kind null)
        set(_ver null)
    endif()
    string(JSON _j SET "${_j}" fortran_compiler "${_kind}")
    string(JSON _j SET "${_j}" fortran_compiler_version "${_ver}")
    foreach(_list_key IN ITEMS openblas_flags widths)
        if(_list_key STREQUAL "widths")
            set(_items ${_widths})
        else()
            set(_items ${_openblas_flags})
        endif()
        set(_arr "[]")
        set(_i 0)
        foreach(_item IN LISTS _items)
            _blasius_json_string(_v "${_item}")
            string(JSON _arr SET "${_arr}" ${_i} "${_v}")
            math(EXPR _i "${_i} + 1")
        endforeach()
        string(JSON _j SET "${_j}" ${_list_key} "${_arr}")
    endforeach()
    file(CONFIGURE OUTPUT "${path}" CONTENT "${_j}\n" @ONLY)
endfunction()
