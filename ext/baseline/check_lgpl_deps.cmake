# SPDX-License-Identifier: Apache-2.0
#
# Test (cmake -P): BLASIUS_LGPL_DEPS at configure time, on ext/baseline
# configured standalone in a fresh directory, and the
# closure scan of the same files.
#
# Variables:
#   SOURCE_DIR    ext/baseline
#   WORK_DIR      scratch directory (emptied first)
#   GENERATOR     CMake generator for the configure
#   CC            C compiler for the stand-in libraries
#   CASE          which Shipped baseline is configured:
#                   fake-prebuilt   a prebuilt Fortran baseline (gfortran) whose
#                                   files need libquadmath.so.0, a stand-in
#                                   library, as one linked with libgfortran from
#                                   GCC 12 would
#                   fake-gfortran   a baseline built from source with a gfortran
#                                   whose runtime needs libquadmath.so.0 (a
#                                   wrapper that adds the stand-in to each link)
#                   c-lapack        built from source as C_LAPACK
#                   flang           built from source as Fortran with LLVM Flang
#   LGPL_POLICY        warn | quiet | refuse (BLASIUS_LGPL_DEPS)
#   OPENBLAS_SRC  OpenBLAS source tree (FETCHCONTENT_SOURCE_DIR_BLASIUS_OPENBLAS), so a
#                 configure that goes on to populate needn't download it; the
#                 test prints BLASIUS_SKIP when it needs one and has none
#   REAL_BASELINE_DIR  optional: a real prebuilt baseline (lib/blasius), for
#                 the c-lapack closure check
#
# Expected, by CASE and LGPL_POLICY:
#   fake-*   warn    configure passes and prints the note; the closure scan
#                    passes and reports libquadmath
#            quiet   configure passes, no note; the scan passes and reports it
#            refuse  configure fails with the Flang / C_LAPACK hint; the scan fails
#   c-lapack, flang   no note under any LGPL_POLICY, and the scan finds nothing

cmake_minimum_required(VERSION 3.18)

foreach(_v SOURCE_DIR WORK_DIR GENERATOR CC CASE LGPL_POLICY)
    if(NOT ${_v})
        message(FATAL_ERROR "check_lgpl_deps.cmake: ${_v} is required")
    endif()
endforeach()
set(_closure ${CMAKE_CURRENT_LIST_DIR}/closure.cmake)

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/stub")
unset(ENV{FC})

# Only a configure that goes on to populate OpenBLAS needs its source.
set(_populates ON)
if(CASE STREQUAL "fake-prebuilt" OR LGPL_POLICY STREQUAL "refuse" AND CASE MATCHES "^fake-")
    set(_populates OFF)
endif()
if(_populates AND NOT OPENBLAS_SRC)
    message("BLASIUS_SKIP: no OpenBLAS source tree to configure against (pass -DOPENBLAS_SRC=...)")
    return()
endif()

# A stand-in for libquadmath.so.0: an empty library, not the LGPL one.
function(_make_stub)
    file(WRITE "${WORK_DIR}/stub/q.c" "int blasius_quadmath_stub(void) { return 0; }\n")
    execute_process(COMMAND ${CC} -shared -fPIC -Wl,-soname,libquadmath.so.0
                            "${WORK_DIR}/stub/q.c" -o "${WORK_DIR}/stub/libquadmath.so.0"
                    RESULT_VARIABLE _rc ERROR_VARIABLE _err)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "check_lgpl_deps.cmake: building the stand-in libquadmath failed: ${_err}")
    endif()
    file(CREATE_LINK libquadmath.so.0 "${WORK_DIR}/stub/libquadmath.so" SYMBOLIC)
endfunction()

set(_args -DBLASIUS_LGPL_DEPS=${LGPL_POLICY})
set(_scan_files "")
set(_expect_note OFF)
if(CASE STREQUAL "fake-prebuilt")
    _make_stub()
    set(_lib_dir "${WORK_DIR}/prebuilt/lib/blasius")
    file(MAKE_DIRECTORY "${_lib_dir}")
    file(WRITE "${WORK_DIR}/stub/f.c" "int blasius_fake(void) { return 1; }\n")
    foreach(_w lp64 ilp64)
        execute_process(
            COMMAND ${CC} -shared -fPIC "${WORK_DIR}/stub/f.c" -o "${_lib_dir}/libblasius_openblas_${_w}.so"
                    -L${WORK_DIR}/stub -Wl,--no-as-needed -lquadmath -Wl,-rpath,${WORK_DIR}/stub
            RESULT_VARIABLE _rc ERROR_VARIABLE _err)
        if(NOT _rc EQUAL 0)
            message(FATAL_ERROR "check_lgpl_deps.cmake: building the fake baseline failed: ${_err}")
        endif()
        list(APPEND _scan_files "${_lib_dir}/libblasius_openblas_${_w}.so")
    endforeach()
    # What tools/ci/baseline.py records for a Fortran baseline.
    file(WRITE "${WORK_DIR}/prebuilt/key.json"
         "{\"inputs\": {\"lapack\": \"Fortran\", \"fortran_compiler\": \"gfortran\"}}\n")
    list(APPEND _args "-DBLASIUS_BASELINE_DIR=${_lib_dir}")
    set(_expect_note ON)
    set(_note_what "Fortran, gfortran, prebuilt")
elseif(CASE STREQUAL "fake-gfortran")
    find_program(_gfortran NAMES gfortran)
    if(NOT _gfortran)
        message("BLASIUS_SKIP: no gfortran on PATH")
        return()
    endif()
    _make_stub()
    # Named gfortran, so the baseline build takes it as is. Compile-only and query
    # calls pass through; a link gets the stand-in libquadmath.
    file(WRITE "${WORK_DIR}/wrap/gfortran"
        "#!/bin/sh\n"
        "for a in \"$@\"; do case \"$a\" in -c|-E|-S|--version|-v|-dumpversion) exec \"${_gfortran}\" \"$@\";; esac; done\n"
        "exec \"${_gfortran}\" \"$@\" -L${WORK_DIR}/stub -Wl,--no-as-needed -lquadmath -Wl,-rpath,${WORK_DIR}/stub\n")
    file(COPY "${WORK_DIR}/wrap/gfortran" DESTINATION "${WORK_DIR}/bin"
         FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    list(APPEND _args -DBLASIUS_LAPACK_FLAVOUR=Fortran -DBLASIUS_FORTRAN_COMPILER=gfortran
                      "-DCMAKE_Fortran_COMPILER=${WORK_DIR}/bin/gfortran")
    set(_expect_note ON)
    set(_note_what "Fortran, gfortran [0-9]+")
elseif(CASE STREQUAL "c-lapack")
    list(APPEND _args -DBLASIUS_LAPACK_FLAVOUR=C)
    if(REAL_BASELINE_DIR)
        file(GLOB _scan_files "${REAL_BASELINE_DIR}/libblasius_openblas_*.so")
    endif()
elseif(CASE STREQUAL "flang")
    find_program(_flang NAMES flang flang-new)
    if(NOT _flang)
        message("BLASIUS_SKIP: no LLVM Flang on PATH")
        return()
    endif()
    list(APPEND _args -DBLASIUS_LAPACK_FLAVOUR=Fortran -DBLASIUS_FORTRAN_COMPILER=flang
                      "-DCMAKE_Fortran_COMPILER=${_flang}")
else()
    message(FATAL_ERROR "check_lgpl_deps.cmake: unknown CASE '${CASE}'")
endif()
if(_populates)
    list(APPEND _args "-DFETCHCONTENT_SOURCE_DIR_OPENBLAS=${OPENBLAS_SRC}")
endif()

execute_process(
    COMMAND ${CMAKE_COMMAND} -S "${SOURCE_DIR}" -B "${WORK_DIR}/build" -G "${GENERATOR}" ${_args}
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
message("---- configure (exit ${_rc}) ----\n${_out}")
# Undo CMake's line wrapping of messages before matching.
string(REGEX REPLACE "\n  +" " " _flat "${_out}")
set(_note_re "Shipped baseline \\(${_note_what}\\) depends on libquadmath \\(LGPL-2.1-or-later, no runtime exception\\)")

if(_expect_note AND LGPL_POLICY STREQUAL "refuse")
    if(_rc EQUAL 0)
        message(FATAL_ERROR "check_lgpl_deps.cmake: the configure succeeded under refuse")
    endif()
    foreach(_hint "BLASIUS_LGPL_DEPS=refuse" "LLVM Flang" "C_LAPACK" "libquadmath")
        if(NOT _flat MATCHES "${_hint}")
            message(FATAL_ERROR "check_lgpl_deps.cmake: the refusal does not mention '${_hint}'")
        endif()
    endforeach()
elseif(NOT _rc EQUAL 0)
    message(FATAL_ERROR "check_lgpl_deps.cmake: the configure failed")
elseif(_expect_note AND LGPL_POLICY STREQUAL "warn")
    if(NOT _flat MATCHES "${_note_re}; BLASIUS_LGPL_DEPS=warn")
        message(FATAL_ERROR "check_lgpl_deps.cmake: no note matching '${_note_re}; BLASIUS_LGPL_DEPS=warn'")
    endif()
elseif(_flat MATCHES "libquadmath")
    message(FATAL_ERROR "check_lgpl_deps.cmake: a note about libquadmath under ${LGPL_POLICY} for ${CASE}, expected none")
endif()
if(NOT _expect_note AND _flat MATCHES "depends on")
    message(FATAL_ERROR "check_lgpl_deps.cmake: a dependency note under ${LGPL_POLICY} for ${CASE}, expected none")
endif()

# The closure scan of the same files (what licensing.closure runs over the built
# baseline). The from-source Fortran cases scan the probe library the configure
# linked with the compiler's runtime.
if(CASE STREQUAL "fake-gfortran" OR CASE STREQUAL "flang")
    file(GLOB _scan_files "${WORK_DIR}/build/fortran/probe/out/*blasius_fortran_probe*")
    if(NOT _scan_files AND NOT (CASE STREQUAL "fake-gfortran" AND LGPL_POLICY STREQUAL "refuse"))
        message(FATAL_ERROR "check_lgpl_deps.cmake: no Fortran runtime probe library under ${WORK_DIR}/build")
    endif()
endif()
if(_scan_files)
    string(REPLACE ";" "|" _libs "${_scan_files}")
    execute_process(
        COMMAND ${CMAKE_COMMAND} "-DLIBRARIES=${_libs}" -DLGPL_POLICY=${LGPL_POLICY} "-DWHAT=${CASE}"
                -P ${_closure}
        RESULT_VARIABLE _src OUTPUT_VARIABLE _sout ERROR_VARIABLE _sout)
    message("---- closure scan (exit ${_src}) ----\n${_sout}")
    if(_expect_note)
        if(NOT _sout MATCHES "deny-listed: libquadmath \\(LGPL-2.1-or-later, no runtime exception\\)")
            message(FATAL_ERROR "check_lgpl_deps.cmake: the scan did not report libquadmath")
        endif()
        if(LGPL_POLICY STREQUAL "refuse" AND _src EQUAL 0)
            message(FATAL_ERROR "check_lgpl_deps.cmake: the scan passed under refuse")
        elseif(NOT LGPL_POLICY STREQUAL "refuse" AND NOT _src EQUAL 0)
            message(FATAL_ERROR "check_lgpl_deps.cmake: the scan failed under ${LGPL_POLICY}")
        endif()
    else()
        if(NOT _src EQUAL 0 OR NOT _sout MATCHES "no deny-listed library in the closure")
            message(FATAL_ERROR "check_lgpl_deps.cmake: the scan found something or failed under ${LGPL_POLICY}")
        endif()
    endif()
endif()
file(REMOVE_RECURSE "${WORK_DIR}")
