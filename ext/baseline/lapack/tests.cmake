# SPDX-License-Identifier: Apache-2.0
#
# LAPACK test suite gate for the Shipped baseline (ADR 0006). Included by
# ../tests.cmake when BLASIUS_LAPACK_TESTS is ON.
#
# Builds the netlib LAPACK testing drivers that ship in the pinned OpenBLAS
# source tree and runs them against each width of the baseline, one CTest test
# per driver and input file (label `lapack`). The drivers are Fortran, so this
# needs a Fortran compiler (gfortran or LLVM Flang); for a C_LAPACK baseline it
# is a build tool only, and its runtime is needed by the drivers alone.
#
# Each driver's code is rewritten to call the baseline's prefixed names; see
# link_driver.cmake. Reference TMGLIB (test matrix generators) is built from the
# netlib MATGEN sources to supply the generators the baseline lacks.
#
# Known limits of testing a localized library from outside (ADR 0006):
#   - the library's own internal ILAENV is the one in use, so the drivers'
#     block-size sweeps (XLAENV) reach their own calls but not the library's
#     internal blocking;
#   - XBLAS-based drivers (the *VXX paths) are not built, as the baseline has
#     no XBLAS.

if(NOT UNIX OR APPLE)
    message(FATAL_ERROR "BLASIUS_LAPACK_TESTS is Linux ELF only for now "
            "(it rewrites object files with GNU binutils).")
endif()

# The drivers' Fortran compiler is picked like the baseline's (fortran.cmake:
# BLASIUS_FORTRAN_COMPILER, CMAKE_Fortran_COMPILER or FC, else the platform
# default); a Fortran-flavour baseline built here shares it. Under C_LAPACK it
# is a build tool only: that baseline contains no Fortran.
_blasius_enable_fortran()
include(CheckFortranCompilerFlag)

set(BLASIUS_LAPACK_TEST_ENVIRONMENT "OPENBLAS_NUM_THREADS=1" CACHE STRING
    "Environment (NAME=VALUE list) for the LAPACK drivers; OPENBLAS_CORETYPE for emulated runs")
set(BLASIUS_LAPACK_TEST_TIMEOUT "3600" CACHE STRING "Timeout in seconds for each LAPACK driver run")

if(NOT _ob_src)
    _blasius_populate_openblas()
endif()
set(_testing ${_ob_src}/lapack-netlib/TESTING)
if(NOT EXISTS ${_testing}/LIN/CMakeLists.txt)
    message(FATAL_ERROR "No LAPACK TESTING tree in ${_ob_src}")
endif()

set(_lapack_dir ${CMAKE_CURRENT_SOURCE_DIR}/lapack)
set(_lapack_bin ${CMAKE_CURRENT_BINARY_DIR}/lapack)
file(MAKE_DIRECTORY ${_lapack_bin})

## Drivers and sources ------------------------------------------------------

execute_process(
    COMMAND ${CMAKE_COMMAND} -DTESTING_DIR=${_testing} -DOUTPUT=${_lapack_bin}/manifest.cmake
            -P ${_lapack_dir}/enumerate.cmake
    RESULT_VARIABLE _rc ERROR_VARIABLE _err)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "LAPACK driver enumeration failed: ${_err}")
endif()
include(${_lapack_bin}/manifest.cmake)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_lapack_dir}/enumerate.cmake)

# LIN and EIG each define their own xerbla_, ilaenv_ and xlaenv_, so each gets
# its own archive. A driver's PROGRAM unit is its main object; everything else
# is in the archive and pulled in only when needed.
set(_archive_srcs_LIN "")
set(_archive_srcs_EIG "")
set(_mains "")
foreach(_d IN LISTS BLASIUS_LAPACK_DRIVERS)
    foreach(_s IN LISTS BLASIUS_LAPACK_${_d}_SOURCES)
        if(_s MATCHES "^(LIN|EIG)/")
            set(_group ${CMAKE_MATCH_1})
        endif()
        file(STRINGS ${_testing}/${_s} _prog REGEX "^[ \t]*[Pp][Rr][Oo][Gg][Rr][Aa][Mm][ \t]" LIMIT_COUNT 1)
        if(_prog)
            list(APPEND _mains ${_s})
            set(_main_of_${_d} ${_s})
        else()
            list(APPEND _archive_srcs_${_group} ${_testing}/${_s})
        endif()
    endforeach()
    if(NOT _main_of_${_d})
        message(FATAL_ERROR "LAPACK driver ${_d} has no PROGRAM unit")
    endif()
    string(REGEX MATCH "^(LIN|EIG)/" _ "${_main_of_${_d}}")
    set(_group_of_${_d} ${CMAKE_MATCH_1})
endforeach()
list(REMOVE_DUPLICATES _archive_srcs_LIN)
list(REMOVE_DUPLICATES _archive_srcs_EIG)
list(REMOVE_DUPLICATES _mains)
file(GLOB _tmg_srcs ${_testing}/MATGEN/*.f)

set(_fflags -O1 -w)
# LLVM Flang rejects -frecursive; its locals are automatic already.
check_fortran_compiler_flag(-frecursive _have_frecursive)
if(_have_frecursive)
    list(APPEND _fflags -frecursive)
endif()
check_fortran_compiler_flag(-fallow-argument-mismatch _have_allow_mismatch)
if(_have_allow_mismatch)
    list(APPEND _fflags -fallow-argument-mismatch)
endif()

if(CMAKE_CROSSCOMPILING_EMULATOR)
    string(REPLACE ";" "|" _emulator "${CMAKE_CROSSCOMPILING_EMULATOR}")
else()
    set(_emulator "")
endif()

# Absent routines are expected to be the same for both widths and every run.
set(_known_absent ${_lapack_dir}/known_absent.txt)

# Known failures, per platform and per LAPACK flavour x Fortran compiler:
# known_failures/<platform>/<flavour>.txt, <flavour> being c_lapack or
# fortran_<compiler>. The gate fails only on a problem not listed there
# (run_driver.cmake). A combination with no list has no known failures.
# The flavour and compiler are the baseline's own (../CMakeLists.txt: this
# build's, or a prebuilt baseline's key.json). known_broken.txt lists C_LAPACK
# defects only.
if(_baseline_lapack STREQUAL "Fortran")
    set(_baseline_fortran ON)
    set(_flavour_key fortran_${_baseline_fc})
else()
    set(_baseline_fortran OFF)
    set(_flavour_key c_lapack)
endif()
set(BLASIUS_LAPACK_KNOWN_FAILURES "" CACHE FILEPATH
    "Known-failure list for the LAPACK gate (empty: known_failures/<platform>/<flavour>.txt)")
if(BLASIUS_LAPACK_KNOWN_FAILURES)
    set(_known_failures "${BLASIUS_LAPACK_KNOWN_FAILURES}")
else()
    set(_known_failures ${_lapack_dir}/known_failures/${_platform_id}/${_flavour_key}.txt)
endif()
if(EXISTS "${_known_failures}")
    message(STATUS "LAPACK gate known failures: ${_known_failures}")
else()
    message(STATUS "LAPACK gate known failures: none listed for ${_platform_id}/${_flavour_key}")
    set(_known_failures "")
endif()

# Routines the baseline has wrong, replaced by the shim for the drivers.
file(STRINGS ${_lapack_dir}/known_broken.txt _broken_lines REGEX "^[^#]")
set(_substitutes "")
foreach(_l IN LISTS _broken_lines)
    string(REGEX MATCH "^[^ ]+" _sym "${_l}")
    list(APPEND _substitutes ${_sym})
endforeach()

## Per width -----------------------------------------------------------------

foreach(width IN LISTS _widths)
    if(width STREQUAL "ilp64")
        set(_int_flags -fdefault-integer-8)
        set(_blasint "long long")
    else()
        set(_int_flags "")
        set(_blasint "int")
    endif()
    set(_wbin ${_lapack_bin}/${width})
    file(MAKE_DIRECTORY ${_wbin})

    function(_blasius_lapack_library target kind)
        add_library(${target} ${kind} ${ARGN})
        target_compile_options(${target} PRIVATE ${_fflags} ${_int_flags})
        set_target_properties(${target} PROPERTIES
            Fortran_MODULE_DIRECTORY ${_wbin}/mod/${target}
            ARCHIVE_OUTPUT_DIRECTORY ${_wbin}
            POSITION_INDEPENDENT_CODE OFF)
    endfunction()

    _blasius_lapack_library(blasius_lapack_${width}_lin STATIC ${_archive_srcs_LIN})
    _blasius_lapack_library(blasius_lapack_${width}_eig STATIC ${_archive_srcs_EIG})
    _blasius_lapack_library(blasius_lapack_${width}_tmg STATIC ${_tmg_srcs})
    foreach(_m IN LISTS _mains)
        get_filename_component(_stem ${_m} NAME_WE)
        _blasius_lapack_library(blasius_lapack_${width}_main_${_stem} OBJECT ${_testing}/${_m})
    endforeach()

    get_target_property(_lib_imported blasius_openblas_${width} IMPORTED)
    set(_driver_files "")
    set(_absent_files "")
    foreach(_d IN LISTS BLASIUS_LAPACK_DRIVERS)
        get_filename_component(_stem ${_main_of_${_d}} NAME_WE)
        set(_main_target blasius_lapack_${width}_main_${_stem})
        string(TOLOWER ${_group_of_${_d}} _g)
        set(_driver ${_wbin}/${_d})
        add_custom_command(OUTPUT ${_driver} ${_driver}.absent
            COMMAND ${CMAKE_COMMAND}
                -DFC=${CMAKE_Fortran_COMPILER}
                -DCC=${CMAKE_C_COMPILER}
                -DNM=${CMAKE_NM}
                -DOBJCOPY=${CMAKE_OBJCOPY}
                "-DMAIN_OBJECT=$<TARGET_OBJECTS:${_main_target}>"
                -DARCHIVE=$<TARGET_FILE:blasius_lapack_${width}_${_g}>
                -DTMG_ARCHIVE=$<TARGET_FILE:blasius_lapack_${width}_tmg>
                -DLIBRARY=$<TARGET_FILE:blasius_openblas_${width}>
                -DPREFIX=blasius_${width}_
                "-DBLASINT=${_blasint}"
                -DOUTPUT=${_driver}
                "-DSUBSTITUTES=${_substitutes}"
                -DSHIM_SOURCE=${_lapack_dir}/xerbla_shim.c
                -DWORK_DIR=${_wbin}/${_d}.link
                -P ${_lapack_dir}/link_driver.cmake
            DEPENDS ${_main_target} $<TARGET_OBJECTS:${_main_target}>
                    blasius_lapack_${width}_${_g} blasius_lapack_${width}_tmg
                    $<TARGET_FILE:blasius_openblas_${width}>
                    ${_lapack_dir}/link_driver.cmake ${_lapack_dir}/xerbla_shim.c
            COMMENT "Linking LAPACK driver ${_d} (${width}) against the baseline"
            VERBATIM)
        list(APPEND _driver_files ${_driver})
        list(APPEND _absent_files ${_driver}.absent)
    endforeach()
    string(REPLACE ";" "|" _absent_arg "${_absent_files}")
    add_custom_target(blasius_lapack_drivers_${width} ALL DEPENDS ${_driver_files})
    if(NOT _lib_imported)
        add_dependencies(blasius_lapack_drivers_${width} blasius_openblas_${width})
    endif()

    # One test per driver run.
    foreach(_r IN LISTS BLASIUS_LAPACK_RUNS)
        string(REPLACE "|" ";" _r "${_r}")
        list(GET _r 0 _d)
        list(GET _r 1 _in)
        get_filename_component(_in_stem ${_in} NAME_WE)
        set(_name blasius_lapack_${width}_${_d}_${_in_stem})
        add_test(NAME ${_name}
            COMMAND ${CMAKE_COMMAND}
                -DDRIVER=${_wbin}/${_d}
                -DINPUT=${_testing}/${_in}
                -DWORK_DIR=${_wbin}/run/${_d}_${_in_stem}
                -DNAME=${_name}
                -DRUN_KEY=${_d}_${_in_stem}
                "-DKNOWN=${_known_failures}"
                "-DEMULATOR=${_emulator}"
                -P ${_lapack_dir}/run_driver.cmake)
        set_tests_properties(${_name} PROPERTIES
            LABELS "lapack;lapack_${width}"
            TIMEOUT ${BLASIUS_LAPACK_TEST_TIMEOUT}
            ENVIRONMENT "${BLASIUS_LAPACK_TEST_ENVIRONMENT}")
    endforeach()

    # Each routine in known_broken.txt must still be broken (else drop it); those
    # are C_LAPACK defects, so a Fortran-flavour baseline has nothing to probe.
    if(NOT _baseline_fortran)
    add_executable(blasius_lapack_probe_${width} ${_lapack_dir}/probe_broken.c)
    target_compile_definitions(blasius_lapack_probe_${width} PRIVATE
        "BLASINT=${_blasint}" LSAMEN=blasius_${width}_lsamen_)
    target_link_libraries(blasius_lapack_probe_${width} PRIVATE blasius::openblas_${width})
    add_test(NAME blasius_lapack_${width}_broken COMMAND blasius_lapack_probe_${width})
    set_tests_properties(blasius_lapack_${width}_broken PROPERTIES
        LABELS "lapack;lapack_${width}" ENVIRONMENT "${BLASIUS_LAPACK_TEST_ENVIRONMENT}")
    endif()

    # Routines the drivers need that the baseline lacks, listed, not skipped.
    add_test(NAME blasius_lapack_${width}_absent
        COMMAND ${CMAKE_COMMAND} -DWIDTH=${width} -DKNOWN=${_known_absent}
                -DLIBRARY=$<TARGET_FILE:blasius_openblas_${width}> -DNM=${CMAKE_NM}
                -DPREFIX=blasius_${width}_ -DSRC_DIR=${_ob_src}/lapack-netlib/SRC
                "-DABSENT_FILES=${_absent_arg}" -P ${_lapack_dir}/check_absent.cmake)
    set_tests_properties(blasius_lapack_${width}_absent PROPERTIES LABELS "lapack;lapack_${width}")
endforeach()

message(STATUS "LAPACK test suite gate: ${_widths}, drivers: ${BLASIUS_LAPACK_DRIVERS}")
