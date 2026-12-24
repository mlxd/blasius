# SPDX-License-Identifier: Apache-2.0
#
# Shipped baseline build.
#
# Pipeline, per index width:
#   pinned OpenBLAS source, corrected (openblas_fixes.cmake)
#     -> nested static build (ExternalProject)
#     -> rename and localize (rename.cmake: API names get the width's mangling
#        preset, everything else becomes local)
#     -> final shared link: libblasius_openblas_<width>, exporting only
#        blasius_<width>_* API names (BLASIUS_BASELINE_LINK=shared);
#     or -> embedded (BLASIUS_BASELINE_LINK=embedded): merged with the width's
#        registration object (ADR 0003) into one relocatable object whose only
#        global is an anchor libblasius references, linked into libblasius
#        itself (embed.cmake).
#
# Works as a subdirectory of BLASius and as a top-level project (that is how
# tools/ci/baseline.py builds the cached artefact).

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.18)
    project(blasius_baseline LANGUAGES C)
    include(GNUInstallDirs)
    # Defined by BLASius's root CMakeLists.txt; standalone (tools/ci/baseline.py)
    # the install is the artefact, so it is on.
    option(BLASIUS_INSTALL "Register the Shipped baseline's install() rules" ON)
    set(_blasius_baseline_top_level ON)
elseif(CMAKE_VERSION VERSION_LESS 3.18)
    message(FATAL_ERROR "The Shipped baseline build needs CMake >= 3.18 "
                        "(or configure with -DBLASIUS_BASELINE_LINK=none).")
endif()

## Options ------------------------------------------------------------------

# Default: embedded for a static libblasius, which has no file of its own to
# find shared baseline files from, unless BLASIUS_BASELINE_DIR names them;
# shared otherwise (ADR 0006).
if(NOT _blasius_baseline_top_level)
    if(DEFINED BLASIUS_SHARED)
        set(_libblasius_shared ${BLASIUS_SHARED})
    else()
        set(_libblasius_shared ${BUILD_SHARED_LIBS})
    endif()
endif()
if(NOT _blasius_baseline_top_level AND NOT _libblasius_shared AND NOT BLASIUS_BASELINE_DIR)
    set(_link_default embedded)
else()
    set(_link_default shared)
endif()
set(BLASIUS_BASELINE_LINK "${_link_default}" CACHE STRING
    "How the Shipped baseline is delivered: shared | embedded | none (default: embedded for a static libblasius, else shared)")
set_property(CACHE BLASIUS_BASELINE_LINK PROPERTY STRINGS shared embedded none)

set(BLASIUS_BASELINE_IMPL "openblas" CACHE STRING
    "Implementation the Shipped baseline is built from: openblas")
set(BLASIUS_BASELINE_WIDTHS "both" CACHE STRING
    "Index widths of the Shipped baseline to build: lp64 | ilp64 | both")
set_property(CACHE BLASIUS_BASELINE_WIDTHS PROPERTY STRINGS lp64 ilp64 both)
set(BLASIUS_BASELINE_DIR "" CACHE PATH
    "Directory holding a prebuilt Shipped baseline (skips the OpenBLAS build)")

# The pinned OpenBLAS flag set, the same for every
# build (wheel, sdist, CMake install):
#   - pipeline-fixed: DYNAMIC_ARCH, the LAPACK flavour, INTERFACE64, static-only, PIC;
#   - TARGET, the ISA floor of the common code, per processor from
#     openblas_targets.txt (NEHALEM on x86_64, ARMV8 on arm64);
#   - NUM_THREADS=64 everywhere, cross builds included. It is a cap, not a
#     count, and never the build host's core count (OpenBLAS's ProcessorCount
#     default), which would cap every user at the build machine's cores and
#     make a cross build single-threaded;
#   - USE_OPENMP, USE_THREAD and USE_LOCKING, owned by BLASIUS_BASELINE_THREADING;
#   - everything else: BLASIUS_OPENBLAS_FLAGS below, the expert override. A
#     list-valued flag separates its items with '|', e.g. DYNAMIC_LIST=ARMV8|NEOVERSEN1.
set(_blasius_openblas_num_threads 64)
# Empty means pthreads for a build from source, and a prebuilt baseline's own
# variant for BLASIUS_BASELINE_DIR.
set(BLASIUS_BASELINE_THREADING "" CACHE STRING
    "Threading of the Shipped baseline's OpenBLAS: pthreads | openmp | serial (empty: pthreads, or a prebuilt baseline's own)")
set_property(CACHE BLASIUS_BASELINE_THREADING PROPERTY STRINGS "" pthreads openmp serial)
# A build directory configured before the threading option existed cached the
# old default,
# which set USE_OPENMP and USE_LOCKING; those now belong to the threading
# option, so that value gives way to the new default.
if(BLASIUS_OPENBLAS_FLAGS STREQUAL
   "USE_OPENMP=OFF;BUILD_LAPACK_DEPRECATED=ON;BUILD_RELAPACK=OFF;DYNAMIC_OLDER=OFF;USE_LOCKING=OFF;NO_AFFINITY=ON;NO_WARMUP=ON")
    unset(BLASIUS_OPENBLAS_FLAGS CACHE)
endif()
set(BLASIUS_OPENBLAS_FLAGS
    "BUILD_LAPACK_DEPRECATED=ON;BUILD_RELAPACK=OFF;DYNAMIC_OLDER=OFF;NO_AFFINITY=ON;NO_WARMUP=ON"
    CACHE STRING "Extra OpenBLAS CMake flags (NAME=VALUE list) for the Shipped baseline")
# LAPACK flavour (BLASIUS_LAPACK_FLAVOUR=C|Fortran) and Fortran compiler
# (BLASIUS_FORTRAN_COMPILER=gfortran|flang). Both flavours are supported and
# gated by the LAPACK test suite (lapack/tests.cmake);
# defaults per platform come from lapack/platform_defaults.txt, which
# tools/ci/baseline.py reads too.
include(${CMAKE_CURRENT_SOURCE_DIR}/fortran.cmake)
# BLASIUS_LGPL_DEPS=warn|quiet|refuse: the build's policy on libquadmath in the
# baseline's dependency closure (lgpl_deps.cmake).
include(${CMAKE_CURRENT_SOURCE_DIR}/lgpl_deps.cmake)
set(BLASIUS_BASELINE_JOBS "8" CACHE STRING
    "Parallel jobs for each nested OpenBLAS build (never derived from nproc)")

# FetchContent dependency name: prefixed so a parent project's own `openblas`
# dependency never collides with it.
# FETCHCONTENT_SOURCE_DIR_BLASIUS_OPENBLAS points it at local source.
set(BLASIUS_OPENBLAS_DEP blasius_openblas)

## Build-tree staging ------------------------------------------------------

# libblasius finds the Shipped baseline in <its own directory>/blasius/ (the
# install layout, found through dladdr). A build tree has no install step, so
# this puts the same layout next to a built module: a POST_BUILD step that
# links each baseline library into <target dir>/blasius/. Call it from the
# directory that defines `target`. A no-op when there is no baseline.
#
# Several targets can share one output directory (src/mgr has three), so their
# POST_BUILD steps may stage the same link at the same moment. Each step
# therefore creates the link under a name unique to its target, then renames it
# over the final path: rename(2) replaces atomically, so concurrent steps and
# rebuilds with the links already present all succeed.
function(blasius_stage_baseline target)
    foreach(_w IN ITEMS lp64 ilp64)
        if(NOT TARGET blasius_openblas_${_w})
            continue()
        endif()
        get_target_property(_imported blasius_openblas_${_w} IMPORTED)
        if(NOT _imported)
            add_dependencies(${target} blasius_openblas_${_w})
        endif()
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/blasius"
            COMMAND ${CMAKE_COMMAND} -E create_symlink
                    "$<TARGET_FILE:blasius_openblas_${_w}>"
                    "$<TARGET_FILE_DIR:${target}>/blasius/$<TARGET_FILE_NAME:blasius_openblas_${_w}>.${target}.tmp"
            COMMAND ${CMAKE_COMMAND} -E rename
                    "$<TARGET_FILE_DIR:${target}>/blasius/$<TARGET_FILE_NAME:blasius_openblas_${_w}>.${target}.tmp"
                    "$<TARGET_FILE_DIR:${target}>/blasius/$<TARGET_FILE_NAME:blasius_openblas_${_w}>"
            VERBATIM)
    endforeach()
endfunction()

## Validation ---------------------------------------------------------------

if(NOT BLASIUS_BASELINE_LINK MATCHES "^(shared|embedded|none)$")
    message(FATAL_ERROR "BLASIUS_BASELINE_LINK must be shared, embedded or none, "
            "got '${BLASIUS_BASELINE_LINK}'.")
endif()
if(BLASIUS_BASELINE_LINK STREQUAL "embedded")
    if(_blasius_baseline_top_level)
        message(FATAL_ERROR "BLASIUS_BASELINE_LINK=embedded links the baseline into "
                "libblasius, so it needs the BLASius build, not ext/baseline alone.")
    endif()
    if(BLASIUS_BASELINE_DIR)
        message(FATAL_ERROR "BLASIUS_BASELINE_DIR holds prebuilt shared baseline libraries, "
                "which cannot be embedded. Use BLASIUS_BASELINE_LINK=shared with it, or "
                "drop it to build the embedded baseline from source.")
    endif()
    if(WIN32)
        message(FATAL_ERROR "BLASIUS_BASELINE_LINK=embedded is supported on Linux and macOS only.")
    endif()
endif()

if(BLASIUS_BASELINE_LINK STREQUAL "none")
    if(BLASIUS_LAPACK_TESTS)
        message(FATAL_ERROR "BLASIUS_LAPACK_TESTS gates the Shipped baseline, "
                "which BLASIUS_BASELINE_LINK=none leaves out.")
    endif()
    set(_baseline_lapack "")
    set(_baseline_fc "")
    set(_baseline_omp "")
    set(_baseline_threading "")
    _blasius_record_baseline_choice()
    message(STATUS "Shipped baseline: none (no guaranteed provider; one must be configured)")
    return()
endif()

if(BLASIUS_BASELINE_IMPL STREQUAL "netlib")
    message(FATAL_ERROR "BLASIUS_BASELINE_IMPL=netlib is not supported by this "
            "build yet (it needs Fortran). Use openblas, or reach netlib at run "
            "time with baseline=netlib.")
elseif(NOT BLASIUS_BASELINE_IMPL STREQUAL "openblas")
    message(FATAL_ERROR "BLASIUS_BASELINE_IMPL must be openblas, got '${BLASIUS_BASELINE_IMPL}'.")
endif()

if(BLASIUS_BASELINE_WIDTHS STREQUAL "both")
    set(_widths lp64 ilp64)
elseif(BLASIUS_BASELINE_WIDTHS MATCHES "^(lp64|ilp64)$")
    set(_widths ${BLASIUS_BASELINE_WIDTHS})
else()
    message(FATAL_ERROR "BLASIUS_BASELINE_WIDTHS must be lp64, ilp64 or both, "
            "got '${BLASIUS_BASELINE_WIDTHS}'.")
endif()

if(NOT BLASIUS_BASELINE_JOBS MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "BLASIUS_BASELINE_JOBS must be a positive integer.")
endif()

if(NOT BLASIUS_BASELINE_THREADING MATCHES "^(pthreads|openmp|serial|)$")
    message(FATAL_ERROR "BLASIUS_BASELINE_THREADING must be pthreads, openmp or serial, "
            "got '${BLASIUS_BASELINE_THREADING}'.")
endif()
# The threading option owns these: a second setting in the expert override
# fails rather than one of them silently winning.
foreach(_flag IN LISTS BLASIUS_OPENBLAS_FLAGS)
    string(REGEX MATCH "^[^=]*" _name "${_flag}")
    if(_name MATCHES "^(USE_OPENMP|USE_THREAD|USE_LOCKING|NUM_THREADS)$")
        message(FATAL_ERROR "BLASIUS_OPENBLAS_FLAGS sets ${_name}, which BLASIUS_BASELINE_THREADING "
                "owns (with USE_OPENMP, USE_THREAD, USE_LOCKING and NUM_THREADS=${_blasius_openblas_num_threads}). "
                "Remove '${_flag}' and choose the threading with "
                "-DBLASIUS_BASELINE_THREADING=pthreads|openmp|serial.")
    endif()
endforeach()

# A static libblasius has no way to find shared baseline files next to itself.
if(NOT _blasius_baseline_top_level AND BLASIUS_BASELINE_LINK STREQUAL "shared"
   AND NOT _libblasius_shared AND NOT BLASIUS_BASELINE_DIR)
    message(FATAL_ERROR "A static libblasius with BLASIUS_BASELINE_LINK=shared "
            "cannot locate the baseline libraries. Use BLASIUS_BASELINE_LINK=embedded "
            "(the default for a static libblasius), give BLASIUS_BASELINE_DIR, or use "
            "BLASIUS_BASELINE_LINK=none.")
endif()

set(_baseline_dest ${CMAKE_INSTALL_LIBDIR}/blasius)
if(APPLE)
    set(_format MACHO)
else()
    set(_format ELF)
endif()

set(_lib_prefix ${CMAKE_SHARED_LIBRARY_PREFIX})
set(_lib_suffix ${CMAKE_SHARED_LIBRARY_SUFFIX})

## OpenBLAS source ----------------------------------------------------------
# Sets _ob_src to the pinned OpenBLAS source tree, downloading it on first use
# (populate only: it is never added as a project). Used by the nested builds
# below and, for a prebuilt baseline, by the LAPACK test suite, which needs the
# netlib TESTING sources that ship in that tree.

file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/openblas.pin _pin REGEX "^[a-z0-9]+=")
foreach(_line IN LISTS _pin)
    string(REGEX MATCH "^([a-z0-9]+)=(.*)$" _ "${_line}")
    set(_pin_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
endforeach()
set(BLASIUS_OPENBLAS_VERSION "${_pin_version}" CACHE STRING
    "OpenBLAS tag for the Shipped baseline (default: the pinned release)")

macro(_blasius_populate_openblas)
    include(FetchContent)
    if(BLASIUS_OPENBLAS_VERSION STREQUAL _pin_version)
        FetchContent_Declare(${BLASIUS_OPENBLAS_DEP}
            URL "${_pin_url}"
            URL_HASH SHA256=${_pin_sha256}
            DOWNLOAD_EXTRACT_TIMESTAMP ON
            # Populate only: OpenBLAS is built once per width below, never added.
            SOURCE_SUBDIR _blasius_populate_only)
    else()
        message(WARNING "Shipped baseline: OpenBLAS ${BLASIUS_OPENBLAS_VERSION} overrides "
                "the pinned ${_pin_version}; no SHA-256 check.")
        FetchContent_Declare(${BLASIUS_OPENBLAS_DEP}
            GIT_REPOSITORY https://github.com/OpenMathLib/OpenBLAS.git
            GIT_TAG "${BLASIUS_OPENBLAS_VERSION}"
            GIT_SHALLOW ON
            SOURCE_SUBDIR _blasius_populate_only)
    endif()
    FetchContent_MakeAvailable(${BLASIUS_OPENBLAS_DEP})
    string(TOLOWER "${BLASIUS_OPENBLAS_DEP}" _dep_lc)
    set(_ob_src "${${_dep_lc}_SOURCE_DIR}")
endmacro()

## Prebuilt baseline --------------------------------------------------------

if(BLASIUS_BASELINE_DIR)
    # The flavour and Fortran compiler a prebuilt baseline was built with, from
    # the key.json that tools/ci/baseline.py writes two levels above lib/blasius
    # (older ones record only "fortran": ON|OFF); without one, this build's own
    # settings. The LAPACK gate picks its known-failure list from these.
    set(_baseline_lapack ${_lapack_flavour})
    set(_baseline_fc ${BLASIUS_FORTRAN_COMPILER})
    if(EXISTS "${BLASIUS_BASELINE_DIR}/../../key.json")
        file(READ "${BLASIUS_BASELINE_DIR}/../../key.json" _key_json)
        string(JSON _v ERROR_VARIABLE _err GET "${_key_json}" inputs lapack)
        if(_err)
            string(JSON _v ERROR_VARIABLE _err GET "${_key_json}" inputs fortran)
            if(NOT _err)
                set(_baseline_lapack C)
                set(_baseline_fc "")
                if(_v)
                    set(_baseline_lapack Fortran)
                    set(_baseline_fc gfortran)
                endif()
            endif()
        else()
            set(_baseline_lapack ${_v})
            string(JSON _baseline_fc ERROR_VARIABLE _err GET "${_key_json}" inputs fortran_compiler)
        endif()
    endif()
    if(_baseline_lapack STREQUAL "Fortran" AND NOT _baseline_fc)
        set(_baseline_fc ${_default_fc})
    endif()
    # Its threading variant and OpenMP runtime family, from its build record. A
    # baseline built before the threading option existed records neither and was
    # pthreads (USE_OPENMP=OFF). A prebuilt baseline is what it is, so a
    # different BLASIUS_BASELINE_THREADING is an error, not a choice; left
    # empty, it is the baseline's own.
    set(_built_threading pthreads)
    set(_baseline_omp none)
    if(EXISTS "${BLASIUS_BASELINE_DIR}/baseline-build.json")
        file(READ "${BLASIUS_BASELINE_DIR}/baseline-build.json" _record)
        string(JSON _v ERROR_VARIABLE _err GET "${_record}" threading)
        if(NOT _err)
            set(_built_threading ${_v})
            string(JSON _baseline_omp GET "${_record}" openmp_family)
        endif()
    endif()
    if(BLASIUS_BASELINE_THREADING AND NOT _built_threading STREQUAL BLASIUS_BASELINE_THREADING)
        message(FATAL_ERROR "BLASIUS_BASELINE_DIR holds a ${_built_threading} Shipped baseline "
                "(${BLASIUS_BASELINE_DIR}/baseline-build.json), but BLASIUS_BASELINE_THREADING is "
                "${BLASIUS_BASELINE_THREADING}. Configure with -DBLASIUS_BASELINE_THREADING=${_built_threading}, "
                "or give the directory of a ${BLASIUS_BASELINE_THREADING} baseline "
                "(tools/ci/baseline.py --threading ${BLASIUS_BASELINE_THREADING}).")
    endif()
    set(_prebuilt_libs "")
    foreach(width IN LISTS _widths)
        set(_lib "${BLASIUS_BASELINE_DIR}/${_lib_prefix}blasius_openblas_${width}${_lib_suffix}")
        if(NOT EXISTS "${_lib}")
            message(FATAL_ERROR "BLASIUS_BASELINE_DIR has no ${width} baseline: ${_lib}")
        endif()
        add_library(blasius_openblas_${width} SHARED IMPORTED GLOBAL)
        set_target_properties(blasius_openblas_${width} PROPERTIES IMPORTED_LOCATION "${_lib}")
        add_library(blasius::openblas_${width} ALIAS blasius_openblas_${width})
        if(BLASIUS_INSTALL)
            install(FILES "${_lib}" DESTINATION ${_baseline_dest} COMPONENT BLASius_Runtime)
        endif()
        set_target_properties(blasius_openblas_${width} PROPERTIES
            BLASIUS_LAPACK_FLAVOUR "${_baseline_lapack}"
            BLASIUS_FORTRAN_COMPILER "${_baseline_fc}")
        list(APPEND _prebuilt_libs "${_lib}")
    endforeach()
    set(_baseline_threading ${_built_threading})
    _blasius_record_baseline_choice()
    # The prebuilt files are what ships: read their closure (BLASIUS_LGPL_DEPS).
    _blasius_record_closure_dirs()
    _blasius_check_lgpl_deps(FILES ${_prebuilt_libs})
    # Its build record (baseline-build.json, written by the build that made it),
    # installed next to it like the libraries.
    if(BLASIUS_INSTALL AND EXISTS "${BLASIUS_BASELINE_DIR}/baseline-build.json")
        install(FILES "${BLASIUS_BASELINE_DIR}/baseline-build.json" DESTINATION ${_baseline_dest}
                COMPONENT BLASius_Runtime)
    endif()
    if(BLASIUS_INSTALL AND EXISTS "${BLASIUS_BASELINE_DIR}/licenses")
        install(DIRECTORY "${BLASIUS_BASELINE_DIR}/licenses/" DESTINATION ${_baseline_dest}/licenses
                COMPONENT BLASius_Runtime)
    endif()
    message(STATUS "Shipped baseline: prebuilt ${_widths} from ${BLASIUS_BASELINE_DIR} "
                   "(LAPACK flavour ${_baseline_lapack} ${_baseline_fc}, threading "
                   "${_baseline_threading}, OpenMP family ${_baseline_omp})")
    include(${CMAKE_CURRENT_SOURCE_DIR}/tests.cmake)
    return()
endif()

## Nested static builds, rename, final link ---------------------------------

set(_baseline_lapack ${_lapack_flavour})
set(_baseline_fc "")
if(_lapack_flavour STREQUAL "Fortran")
    _blasius_enable_fortran()
    set(_baseline_fc ${_blasius_fc_kind})
endif()

# Threading variant. The option owns USE_OPENMP,
# USE_THREAD, USE_LOCKING and NUM_THREADS:
#   pthreads  OpenBLAS's own thread pool; what published wheels ship.
#   openmp    the C compiler's own OpenMP runtime, so a Consumer's OpenMP code
#             and the baseline share one runtime (the HPC route).
#   serial    no threads, with locking: without USE_LOCKING a serial OpenBLAS
#             is not safe for concurrent callers.
# _baseline_omp is the OpenMP runtime family the libraries link (ADR 0001):
# none, or gnu / llvm / intel from the runtime found.
set(_baseline_omp none)
set(_omp_libs "")
set(_omp_fortran_fwd "")
set(_baseline_threading ${BLASIUS_BASELINE_THREADING})
if(NOT _baseline_threading)
    set(_baseline_threading pthreads)
endif()
if(_baseline_threading STREQUAL "openmp")
    find_package(OpenMP COMPONENTS C)
    if(NOT OpenMP_C_FOUND OR NOT OpenMP_C_LIBRARIES)
        if(APPLE)
            set(_omp_remedy "Apple clang has none of its own: install libomp (brew install libomp) and "
                            "configure with -DOpenMP_ROOT=$(brew --prefix libomp).")
        else()
            set(_omp_remedy "GCC has its own. For clang, install libomp (Debian and Ubuntu: libomp-dev, "
                            "Fedora: libomp-devel, Arch: openmp).")
        endif()
        string(CONCAT _omp_remedy ${_omp_remedy})
        message(FATAL_ERROR "BLASIUS_BASELINE_THREADING=openmp links the C compiler's own OpenMP "
                "runtime, and CMake found none for ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION} "
                "(${CMAKE_C_COMPILER}). ${_omp_remedy} Or choose -DBLASIUS_BASELINE_THREADING=pthreads or serial.")
    endif()
    if("gomp" IN_LIST OpenMP_C_LIB_NAMES)
        set(_baseline_omp gnu)
    elseif("iomp5" IN_LIST OpenMP_C_LIB_NAMES)
        set(_baseline_omp intel)
    elseif("omp" IN_LIST OpenMP_C_LIB_NAMES OR "omp5" IN_LIST OpenMP_C_LIB_NAMES)
        set(_baseline_omp llvm)
    else()
        message(FATAL_ERROR "BLASIUS_BASELINE_THREADING=openmp: the OpenMP runtime of "
                "${CMAKE_C_COMPILER} (${OpenMP_C_LIB_NAMES}) is none of GNU libgomp, LLVM libomp "
                "or Intel libiomp5, so the baseline's OpenMP family is unknown.")
    endif()
    set(_omp_libs ${OpenMP_C_LIBRARIES})
    set(_threading_flags USE_OPENMP=ON USE_THREAD=ON USE_LOCKING=OFF)
    # Fortran LAPACK has OpenMP directives of its own (the 2-stage reductions,
    # dsytrd_sb2st and friends), which the Fortran compiler turns into calls
    # to its own runtime: GOMP_* from gfortran, __kmpc_* from Flang. One
    # library must use one runtime, so the Fortran compiler has to be the C
    # compiler's partner: gfortran with GCC (gnu), Flang with clang (llvm).
    if(_lapack_flavour STREQUAL "Fortran")
        if(_baseline_fc STREQUAL "gfortran")
            set(_fc_omp gnu)
        else()
            set(_fc_omp llvm)
        endif()
        if(NOT _fc_omp STREQUAL _baseline_omp)
            message(FATAL_ERROR "BLASIUS_BASELINE_THREADING=openmp with Fortran LAPACK needs one "
                    "OpenMP runtime for the C and the Fortran code, but ${CMAKE_C_COMPILER_ID} "
                    "links the ${_baseline_omp} family and ${_baseline_fc} the ${_fc_omp} family. "
                    "Pair GCC with -DBLASIUS_FORTRAN_COMPILER=gfortran (libgomp) or clang with "
                    "Flang (libomp), or choose -DBLASIUS_LAPACK_FLAVOUR=C.")
        endif()
        # Those routines `USE OMP_LIB`: a Fortran compiler without the module
        # (a Flang whose LLVM OpenMP was built without it) would fail deep in
        # the nested build, so check here.
        set(_omp_probe ${CMAKE_CURRENT_BINARY_DIR}/omp_lib_probe)
        file(WRITE ${_omp_probe}/probe.f90
             "program probe\n  use omp_lib\n  print *, omp_get_max_threads()\nend program probe\n")
        try_compile(_omp_lib_ok ${_omp_probe}/build SOURCES ${_omp_probe}/probe.f90
                    COMPILE_DEFINITIONS -fopenmp LINK_LIBRARIES ${_omp_libs}
                    OUTPUT_VARIABLE _omp_probe_out)
        if(NOT _omp_lib_ok)
            message(FATAL_ERROR "BLASIUS_BASELINE_THREADING=openmp with Fortran LAPACK needs the "
                    "Fortran compiler's omp_lib module (LAPACK's 2-stage routines use it), and "
                    "${CMAKE_Fortran_COMPILER} -fopenmp cannot find one. Install the OpenMP Fortran "
                    "module for ${_baseline_fc}, or choose -DBLASIUS_LAPACK_FLAVOUR=C.")
        endif()
        # OpenBLAS's CMake requires find_package(OpenMP COMPONENTS Fortran),
        # which fails for a Flang without an omp_lib module. The runtime is
        # already known: give it the C side's, so both name one library.
        string(REPLACE ";" "|" _omp_names "${OpenMP_C_LIB_NAMES}")
        set(_omp_fortran_fwd "-DOpenMP_Fortran_FLAGS=-fopenmp" "-DOpenMP_Fortran_LIB_NAMES=${_omp_names}")
        foreach(_n IN LISTS OpenMP_C_LIB_NAMES)
            list(APPEND _omp_fortran_fwd "-DOpenMP_${_n}_LIBRARY=${OpenMP_${_n}_LIBRARY}")
        endforeach()
    endif()
elseif(_baseline_threading STREQUAL "serial")
    set(_threading_flags USE_OPENMP=OFF USE_THREAD=OFF USE_LOCKING=ON)
else()
    set(_threading_flags USE_OPENMP=OFF USE_THREAD=ON USE_LOCKING=OFF)
endif()

# TARGET, the ISA floor of the common code (openblas_targets.txt), unless the
# expert override names one.
set(_target "")
foreach(_flag IN LISTS BLASIUS_OPENBLAS_FLAGS)
    if(_flag MATCHES "^TARGET=(.*)$")
        set(_target "${CMAKE_MATCH_1}")
    endif()
endforeach()
set(_target_flag "")
if(NOT _target)
    set(_processor "${CMAKE_SYSTEM_PROCESSOR}")
    list(LENGTH CMAKE_OSX_ARCHITECTURES _n_osx_arch)
    if(APPLE AND _n_osx_arch EQUAL 1)
        set(_processor "${CMAKE_OSX_ARCHITECTURES}")
    endif()
    string(TOLOWER "${_processor}" _processor)
    file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/openblas_targets.txt _lines REGEX "^[ \t]*[^# \t]")
    foreach(_l IN LISTS _lines)
        separate_arguments(_f UNIX_COMMAND "${_l}")
        list(GET _f 0 _p)
        if(_p STREQUAL _processor)
            list(GET _f 1 _target)
        endif()
    endforeach()
    if(_target)
        set(_target_flag TARGET=${_target})
    else()
        message(STATUS "Shipped baseline: no TARGET floor listed for '${_processor}' "
                       "(openblas_targets.txt); OpenBLAS targets the build host's CPU")
    endif()
endif()

# Every OpenBLAS flag the nested builds get beyond the pipeline-fixed ones, in
# the order they are passed (the build record lists the same).
set(_openblas_flags ${_target_flag} NUM_THREADS=${_blasius_openblas_num_threads}
                    ${_threading_flags} ${BLASIUS_OPENBLAS_FLAGS})
_blasius_record_baseline_choice()
_blasius_record_closure_dirs()
if(_lapack_flavour STREQUAL "Fortran")
    # Before anything is downloaded or built: the Fortran runtime's closure
    # against the deny-list (BLASIUS_LGPL_DEPS). C_LAPACK has no Fortran runtime.
    _blasius_check_lgpl_deps(PROBE)
endif()

_blasius_populate_openblas()
# What the nested builds compile. Everything else reads _ob_src.
include(${CMAKE_CURRENT_SOURCE_DIR}/openblas_fixes.cmake)
_blasius_fix_openblas_source(_ob_build_src "${_ob_src}" "${CMAKE_CURRENT_BINARY_DIR}/openblas-src")

include(${CMAKE_CURRENT_SOURCE_DIR}/openblas_archives.cmake)
include(ExternalProject)
find_package(Threads REQUIRED)

# Settings forwarded to every nested build so it targets the same platform.
set(_fwd
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    -DBUILD_STATIC_LIBS=ON
    -DBUILD_SHARED_LIBS=OFF
    -DBUILD_TESTING=OFF
    -DBUILD_BENCHMARKS=OFF
    -DDYNAMIC_ARCH=ON)
set(_fwd_vars CMAKE_TOOLCHAIN_FILE CMAKE_C_COMPILER_TARGET CMAKE_SYSROOT CMAKE_AR
              CMAKE_RANLIB CMAKE_OSX_ARCHITECTURES CMAKE_OSX_DEPLOYMENT_TARGET
              CMAKE_OSX_SYSROOT CMAKE_C_COMPILER_LAUNCHER)
if(CMAKE_CROSSCOMPILING)
    # Setting these on a native build would make OpenBLAS think it cross-compiles.
    list(APPEND _fwd_vars CMAKE_SYSTEM_NAME CMAKE_SYSTEM_PROCESSOR)
endif()
foreach(_var IN LISTS _fwd_vars)
    if(${_var})
        # A list value (e.g. a launcher with arguments) crosses as one argument
        # through the LIST_SEPARATOR below.
        string(REPLACE ";" "|" _val "${${_var}}")
        list(APPEND _fwd "-D${_var}=${_val}")
    endif()
endforeach()
if(_lapack_flavour STREQUAL "Fortran")
    # The Fortran compiler goes in through a toolchain file that includes the
    # original one (fortran.cmake).
    _blasius_nested_fortran_toolchain(_nested_toolchain)
    list(FILTER _fwd EXCLUDE REGEX "^-DCMAKE_TOOLCHAIN_FILE=")
    list(APPEND _fwd -DC_LAPACK=OFF -DNOFORTRAN=OFF -DCMAKE_TOOLCHAIN_FILE=${_nested_toolchain})
    set(_link_lang Fortran)
else()
    list(APPEND _fwd -DC_LAPACK=ON -DNOFORTRAN=ON)
    set(_link_lang C)
endif()
foreach(_flag IN LISTS _openblas_flags)
    list(APPEND _fwd "-D${_flag}")
endforeach()
list(APPEND _fwd ${_omp_fortran_fwd})

# A change of compiler, including a new version at the same path, rebuilds the
# nested OpenBLAS builds from scratch: CMake keeps a build directory's compiler
# detection and Ninja tracks command lines, not compiler binaries, so neither
# would rebuild an object. A change of source folder does the same, since a
# CMake build directory belongs to one. The identity (fortran.cmake, plus the
# source) is kept in the build directory; when it differs, the nested build
# trees and their stamps go.
_blasius_compiler_identity(_identity)
string(APPEND _identity "\nOpenBLAS: ${_ob_src} built from ${_ob_build_src}")
set(_identity_file ${CMAKE_CURRENT_BINARY_DIR}/compiler-identity.txt)
if(EXISTS ${_identity_file})
    file(READ ${_identity_file} _old_identity)
    if(NOT _old_identity STREQUAL _identity)
        string(REPLACE "\n" "; " _was "${_old_identity}")
        string(REPLACE "\n" "; " _now "${_identity}")
        message(STATUS "Shipped baseline: the compilers or the OpenBLAS source changed, so OpenBLAS is rebuilt "
                       "(was ${_was}; now ${_now})")
        foreach(_w IN ITEMS lp64 ilp64)
            file(REMOVE_RECURSE ${CMAKE_CURRENT_BINARY_DIR}/openblas-${_w}
                                ${CMAKE_CURRENT_BINARY_DIR}/openblas-${_w}-ep)
        endforeach()
    endif()
endif()
file(WRITE ${_identity_file} "${_identity}")

set(_rename_script ${CMAKE_CURRENT_SOURCE_DIR}/rename.cmake)
set(_out_dir ${CMAKE_BINARY_DIR}/lib/blasius)

# Embedded (ADR 0003, ADR 0006): one width's renamed object and its
# registration object (the generated presets/generated/registration source,
# wrapped by embedded.c to add an anchor) become one relocatable object,
# blasius_embedded_baseline_<width>.o (embed.cmake), with the hidden anchor
# blasius_embedded_baseline_<width>() global. libblasius references the anchor
# (src/providers/registry.cpp), so in a static libblasius the object is an
# archive member that reference pulls into the Consumer's final link, never an
# unreferenced constructor member. Every baseline symbol in it, the API names
# included, is local: nothing is exported from a shared libblasius, and nothing
# can clash with or interpose on another copy of OpenBLAS in the process.
set(_embed_script ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake)
# LLVM Flang's runtime goes into each width's embedded object, localized, as
# the shared baseline links it statically: no flang_rt symbol and no compiler
# library directory reaches libblasius or the Consumer's link. Its archives are
# the Fortran compiler's implicit flang_rt / Fortran* libraries (FortranRuntime
# and FortranDecimal before LLVM 20), found in its implicit link directories.
set(_embed_runtime_archives "")
set(_embed_runtime_libs "")
if(BLASIUS_BASELINE_LINK STREQUAL "embedded" AND _baseline_fc STREQUAL "flang" AND NOT APPLE)
    foreach(_l IN LISTS CMAKE_Fortran_IMPLICIT_LINK_LIBRARIES)
        if(NOT _l MATCHES "^(flang_rt|Fortran)")
            continue()
        endif()
        set(_rt_archive "")
        foreach(_d IN LISTS CMAKE_Fortran_IMPLICIT_LINK_DIRECTORIES)
            if(NOT _rt_archive AND EXISTS "${_d}/lib${_l}.a")
                set(_rt_archive "${_d}/lib${_l}.a")
            endif()
        endforeach()
        if(NOT _rt_archive)
            message(FATAL_ERROR "Embedded Shipped baseline: the Flang runtime archive lib${_l}.a "
                    "is not in the Fortran compiler's link directories "
                    "(${CMAKE_Fortran_IMPLICIT_LINK_DIRECTORIES}).")
        endif()
        list(APPEND _embed_runtime_archives ${_rt_archive})
        list(APPEND _embed_runtime_libs ${_l})
    endforeach()
endif()
function(_blasius_embed_baseline width renamed)
    set(_reg blasius_embedded_registration_${width})
    add_library(${_reg} OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/embedded.c)
    target_include_directories(${_reg} PRIVATE
        ${blasius_SOURCE_DIR}/include ${BLASIUS_GENERATED_INCLUDE_DIRS} ${blasius_SOURCE_DIR}/presets/generated)
    if(width STREQUAL "ilp64")
        target_compile_definitions(${_reg} PRIVATE BLASIUS_EMBEDDED_ILP64=1)
    else()
        target_compile_definitions(${_reg} PRIVATE BLASIUS_EMBEDDED_ILP64=0)
    endif()
    # Compiled as part of libblasius: its declarations of the C API match.
    target_compile_definitions(${_reg} PRIVATE BLASIUS_BUILDING $<$<NOT:$<BOOL:${BLASIUS_SHARED}>>:BLASIUS_STATIC>)
    set_target_properties(${_reg} PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_VISIBILITY_PRESET hidden
        POSITION_INDEPENDENT_CODE ON)
    if(APPLE)
        target_compile_options(${_reg} PRIVATE -S) # embed.cmake edits the assembler text
    endif()

    set(_anchor blasius_embedded_baseline_${width})
    set(_out ${CMAKE_CURRENT_BINARY_DIR}/${_anchor}.o)
    add_custom_command(OUTPUT ${_out}
        COMMAND ${CMAKE_COMMAND}
            -DFORMAT=${_format}
            -DRENAMED=${renamed}
            "-DREGISTRATION=$<TARGET_OBJECTS:${_reg}>"
            -DANCHOR=${_anchor}
            -DOUTPUT=${_out}
            -DCC=${CMAKE_C_COMPILER}
            "-DCC_FLAGS=${CMAKE_C_COMPILER_TARGET}"
            "-DOSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}"
            -DNM=${CMAKE_NM}
            -DOBJCOPY=${CMAKE_OBJCOPY}
            "-DRUNTIME_ARCHIVES=${_embed_runtime_archives}"
            -P ${_embed_script}
        DEPENDS ${renamed} ${_reg} "$<TARGET_OBJECTS:${_reg}>" ${_embed_script}
                ${_embed_runtime_archives}
        COMMENT "Embedding the ${width} Shipped baseline with its registration"
        VERBATIM)
    add_custom_target(${_anchor} DEPENDS ${_out})
    # What it was built from (fortran.cmake), and the object libblasius links.
    set_target_properties(${_anchor} PROPERTIES
        BLASIUS_LAPACK_FLAVOUR "${_lapack_flavour}"
        BLASIUS_FORTRAN_COMPILER "${_baseline_fc}"
        BLASIUS_BASELINE_OBJECT "${_out}")
    # Into libblasius (the top-level CMakeLists adds BLASIUS_EXTRA_OBJECTS),
    # and into every executable that links blasius_objects directly (tests,
    # internal examples), since registry.cpp references the anchor.
    set_property(GLOBAL APPEND PROPERTY BLASIUS_EXTRA_OBJECTS ${_out})
    target_sources(blasius_objects INTERFACE ${_out})
    add_dependencies(blasius_objects ${_anchor})
endfunction()

foreach(width IN LISTS _widths)
    if(width STREQUAL "ilp64")
        set(_i64 1)
        set(_ob_name openblas_64)
    else()
        set(_i64 0)
        set(_ob_name openblas)
    endif()
    # OpenBLAS (0.3.34) writes USE64BITINT into config.h only from getarch,
    # which cross builds skip; without it INTERFACE64=1 silently gives 32-bit
    # blasint (caught by the two-widths test under qemu).
    set(_width_args -DINTERFACE64=${_i64})
    set(_nested_c_flags "")
    if(_i64 AND CMAKE_CROSSCOMPILING)
        set(_nested_c_flags "${CMAKE_C_FLAGS} -DUSE64BITINT")
    endif()
    set(_nested_fortran_flags "")
    if(_lapack_flavour STREQUAL "Fortran")
        # The gfortran flags go in by compiler ID (fortran.cmake), not by the
        # file name OpenBLAS checks.
        _blasius_nested_gfortran_flags(${_i64} _gf_c _gf_fortran)
        string(STRIP "${_nested_c_flags} ${_gf_c}" _nested_c_flags)
        set(_nested_fortran_flags "${_gf_fortran}")
    endif()
    if(_nested_c_flags)
        list(APPEND _width_args "-DCMAKE_C_FLAGS=${_nested_c_flags}")
    endif()
    if(_nested_fortran_flags)
        list(APPEND _width_args "-DCMAKE_Fortran_FLAGS=${_nested_fortran_flags}")
    endif()
    set(_prefix "blasius_${width}_")
    set(_ep_bin ${CMAKE_CURRENT_BINARY_DIR}/openblas-${width})
    set(_archive ${_ep_bin}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}${_ob_name}${CMAKE_STATIC_LIBRARY_SUFFIX})

    # OpenBLAS (0.3.34) archives its objects on macOS from CMakeFiles/openblas_static.rsp
    # under Ninja, whatever the library is called, and does not notice when that
    # file is missing: the 64-bit library came out empty. Ninja writes the list
    # under the library's own name, so that name is linked to the expected one.
    set(_link_object_list "")
    if(APPLE AND NOT _ob_name STREQUAL "openblas")
        set(_link_object_list ${CMAKE_COMMAND} -E create_symlink ${_ob_name}_static.rsp
                              <BINARY_DIR>/CMakeFiles/openblas_static.rsp COMMAND)
    endif()

    set(_build ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel ${BLASIUS_BASELINE_JOBS} --target ${_ob_name}_static)
    if(BLASIUS_TEST_OPENBLAS_ARCHIVES) # for the tests (openblas_archives.cmake)
        _blasius_openblas_archive_id(_id ${_ob_build_src} ${_fwd} ${_width_args} ${_link_object_list})
        set(_build ${CMAKE_COMMAND} -DSTORED=${BLASIUS_TEST_OPENBLAS_ARCHIVES}/${_id}/${width}.a -DARCHIVE=${_archive}
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/openblas_archives.cmake -- ${_build})
    endif()

    ExternalProject_Add(blasius_openblas_static_${width}
        SOURCE_DIR ${_ob_build_src}
        BINARY_DIR ${_ep_bin}
        PREFIX ${CMAKE_CURRENT_BINARY_DIR}/openblas-${width}-ep
        DOWNLOAD_COMMAND ""
        UPDATE_COMMAND ""
        LIST_SEPARATOR |
        CMAKE_ARGS ${_fwd} ${_width_args}
        BUILD_COMMAND ${_link_object_list} ${_build}
        INSTALL_COMMAND ""
        BUILD_BYPRODUCTS ${_archive}
        # <name>-configure alone: tests.cmake checks the nested build's flags.
        STEP_TARGETS configure
        # One nested build at a time, each with BLASIUS_BASELINE_JOBS jobs.
        USES_TERMINAL_CONFIGURE ON
        USES_TERMINAL_BUILD ON)

    set(_obj ${CMAKE_CURRENT_BINARY_DIR}/blasius_openblas_${width}.o)
    add_custom_command(OUTPUT ${_obj}
        COMMAND ${CMAKE_COMMAND}
            -DFORMAT=${_format}
            -DARCHIVE=${_archive}
            -DOUTPUT=${_obj}
            -DPREFIX=${_prefix}
            -DOPENBLAS_SOURCE_DIR=${_ob_src}
            -DCC=${CMAKE_C_COMPILER}
            "-DCC_FLAGS=${CMAKE_C_COMPILER_TARGET}"
            "-DOSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}"
            -DNM=${CMAKE_NM}
            -DOBJCOPY=${CMAKE_OBJCOPY}
            -P ${_rename_script}
        DEPENDS blasius_openblas_static_${width} ${_archive} ${_rename_script}
        COMMENT "Renaming and localizing OpenBLAS ${width} symbols (${_prefix})"
        VERBATIM)
    set_source_files_properties(${_obj} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    set(_symbols_${width} ${_obj}.symbols)

    if(BLASIUS_BASELINE_LINK STREQUAL "embedded")
        _blasius_embed_baseline(${width} ${_obj})
        continue()
    endif()

    add_library(blasius_openblas_${width} SHARED ${_obj})
    add_library(blasius::openblas_${width} ALIAS blasius_openblas_${width})
    set_target_properties(blasius_openblas_${width} PROPERTIES
        OUTPUT_NAME blasius_openblas_${width}
        LINKER_LANGUAGE ${_link_lang}
        LIBRARY_OUTPUT_DIRECTORY ${_out_dir}
        INSTALL_NAME_DIR "@rpath"
        # What it was built from (fortran.cmake); the file is $<TARGET_FILE:...>.
        BLASIUS_LAPACK_FLAVOUR "${_lapack_flavour}"
        BLASIUS_FORTRAN_COMPILER "${_baseline_fc}")
    # The openmp variant's runtime, a DT_NEEDED of the library (_omp_libs).
    target_link_libraries(blasius_openblas_${width} PRIVATE ${_omp_libs} Threads::Threads)
    if(_format STREQUAL "ELF")
        # Belt and braces: the object already has only API globals.
        set(_map ${CMAKE_CURRENT_BINARY_DIR}/blasius_openblas_${width}.map)
        file(WRITE ${_map} "{\n  global: ${_prefix}*;\n  local: *;\n};\n")
        target_link_libraries(blasius_openblas_${width} PRIVATE m)
        target_link_options(blasius_openblas_${width} PRIVATE
            "LINKER:--version-script=${_map}"
            "LINKER:--exclude-libs,ALL"
            "LINKER:-z,noexecstack"
            "LINKER:--no-undefined")
        set_property(TARGET blasius_openblas_${width} APPEND PROPERTY LINK_DEPENDS ${_map})
    else()
        set(_exp ${CMAKE_CURRENT_BINARY_DIR}/blasius_openblas_${width}.exp)
        file(WRITE ${_exp} "_${_prefix}*\n")
        target_link_options(blasius_openblas_${width} PRIVATE
            "LINKER:-exported_symbols_list,${_exp}")
        set_property(TARGET blasius_openblas_${width} APPEND PROPERTY LINK_DEPENDS ${_exp})
    endif()

    if(BLASIUS_INSTALL)
        install(TARGETS blasius_openblas_${width}
            LIBRARY DESTINATION ${_baseline_dest} COMPONENT BLASius_Runtime
            RUNTIME DESTINATION ${_baseline_dest} COMPONENT BLASius_Runtime)
    endif()
endforeach()

if(BLASIUS_BASELINE_LINK STREQUAL "embedded")
    # What the embedded code needs at the final link: libm and threads, the
    # OpenMP runtime of the openmp variant, plus the Fortran runtime under the
    # Fortran LAPACK opt-in. The top-level
    # CMakeLists links these into libblasius (and a static libblasius carries
    # them to the Consumer); blasius_objects carries them to the tests.
    set(_embed_libs ${_omp_libs} m Threads::Threads)
    if(_lapack_flavour STREQUAL "Fortran")
        # Less the Flang runtime, which is inside the objects already.
        set(_fortran_libs ${CMAKE_Fortran_IMPLICIT_LINK_LIBRARIES})
        if(_embed_runtime_libs)
            list(REMOVE_ITEM _fortran_libs ${_embed_runtime_libs})
        endif()
        list(APPEND _embed_libs ${_fortran_libs})
    endif()
    set_property(GLOBAL APPEND PROPERTY BLASIUS_EXTRA_LINK_LIBRARIES ${_embed_libs})
    target_link_libraries(blasius_objects INTERFACE ${_embed_libs})
    # The notices go with the licence files: there is no <libdir>/blasius/.
    set(_notice_dest ${CMAKE_INSTALL_DATAROOTDIR}/licenses/blasius/baseline)
    set(_notice_build_dir ${CMAKE_CURRENT_BINARY_DIR}/licenses)
    set(_record_dest ${CMAKE_INSTALL_DATAROOTDIR}/blasius)
    set(_record_build_dir ${CMAKE_CURRENT_BINARY_DIR})
else()
    set(_notice_dest ${_baseline_dest}/licenses)
    set(_notice_build_dir ${_out_dir}/licenses)
    set(_record_dest ${_baseline_dest})
    set(_record_build_dir ${_out_dir})
endif()

# The build record, next to the baseline libraries (fortran.cmake).
_blasius_write_build_record(${_record_build_dir}/baseline-build.json)
if(BLASIUS_INSTALL)
    install(FILES ${_record_build_dir}/baseline-build.json DESTINATION ${_record_dest}
            COMPONENT BLASius_Runtime)
endif()

# Notices: OpenBLAS (BSD-3), reference LAPACK (BSD-3), GotoBLAS (BSD-2), and
# for a Flang build the LLVM Flang runtime (flang-rt, Apache-2.0 WITH
# LLVM-exception), whose object code the baseline embeds (ADR 0011). The
# exception waives the notice duty for it; it is listed anyway.
set(_notices
    "${_ob_src}/LICENSE|OpenBLAS-LICENSE"
    "${_ob_src}/lapack-netlib/LICENSE|LAPACK-LICENSE"
    "${_ob_src}/GotoBLAS_00License.txt|GotoBLAS_00License.txt")
if(_baseline_fc STREQUAL "flang")
    list(APPEND _notices "${CMAKE_CURRENT_SOURCE_DIR}/licenses/flang-rt-LICENSE.TXT|flang-rt-LICENSE.TXT")
endif()
foreach(_n IN LISTS _notices)
    string(REPLACE "|" ";" _n "${_n}")
    list(GET _n 0 _from)
    list(GET _n 1 _to)
    configure_file(${_from} ${_notice_build_dir}/${_to} COPYONLY)
    if(BLASIUS_INSTALL)
        install(FILES ${_from} DESTINATION ${_notice_dest} RENAME ${_to} COMPONENT BLASius_Runtime)
    endif()
endforeach()

message(STATUS "Shipped baseline: OpenBLAS ${BLASIUS_OPENBLAS_VERSION}, widths ${_widths}, "
               "LAPACK flavour ${_lapack_flavour} ${_baseline_fc}, threading "
               "${_baseline_threading} (OpenMP family ${_baseline_omp}), TARGET ${_target}, "
               "${BLASIUS_BASELINE_LINK}, ${BLASIUS_BASELINE_JOBS} jobs per nested build")

include(${CMAKE_CURRENT_SOURCE_DIR}/tests.cmake)
