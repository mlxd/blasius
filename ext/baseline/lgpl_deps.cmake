# SPDX-License-Identifier: Apache-2.0
#
# BLASIUS_LGPL_DEPS: the build's policy on LGPL-without-runtime-exception
# dependencies of the Shipped baseline.
# Included by CMakeLists.txt. Build time only: nothing here, and nothing in
# libblasius, checks a provider's dependencies when it loads.
#
#   BLASIUS_LGPL_DEPS = warn (default) | quiet | refuse
#
# When the closure of the Shipped baseline contains a library on the deny-list
# (lgpl_denylist.txt, today libquadmath):
#   warn     configure prints a STATUS note naming the library and its licence
#   quiet    no note
#   refuse   configure fails, pointing to LLVM Flang or C_LAPACK
# The closure is read at configure time, before the baseline is built:
#   - a Fortran flavour built from source: the closure of a shared library the
#     Fortran compiler links (fortran_probe/), which is the runtime the baseline
#     gets from that compiler;
#   - a prebuilt baseline (BLASIUS_BASELINE_DIR): the closure of its files.
# A C_LAPACK baseline built from source has no Fortran runtime, so there is
# nothing to read. The licensing.closure test (cmake/LicensingClosure.cmake)
# reads the closure of the built files.
#
# Defines _blasius_check_lgpl_deps(PROBE | FILES <file>...). Needs
# _baseline_lapack and _baseline_fc (fortran.cmake) to be set.

include(${CMAKE_CURRENT_LIST_DIR}/closure.cmake)

set(BLASIUS_LGPL_DEPS "warn" CACHE STRING
    "Policy for LGPL-without-runtime-exception libraries (libquadmath) in the Shipped baseline's dependency closure: warn | quiet | refuse")
set_property(CACHE BLASIUS_LGPL_DEPS PROPERTY STRINGS warn quiet refuse)
if(NOT BLASIUS_LGPL_DEPS MATCHES "^(warn|quiet|refuse)$")
    message(FATAL_ERROR "BLASIUS_LGPL_DEPS must be warn, quiet or refuse, got '${BLASIUS_LGPL_DEPS}'.")
endif()

if(APPLE)
    set(_blasius_closure_format macho)
else()
    set(_blasius_closure_format elf)
endif()

# Directories a needed library is looked up in: the compilers' implicit link
# directories and the system library directories (the target's sysroot when
# cross-compiling).
function(_blasius_closure_dirs out)
    set(_dirs ${CMAKE_C_IMPLICIT_LINK_DIRECTORIES} ${CMAKE_Fortran_IMPLICIT_LINK_DIRECTORIES})
    if(CMAKE_SYSROOT)
        list(APPEND _dirs ${CMAKE_SYSROOT}/lib ${CMAKE_SYSROOT}/usr/lib
                          ${CMAKE_SYSROOT}/lib64 ${CMAKE_SYSROOT}/usr/lib64)
    elseif(NOT CMAKE_CROSSCOMPILING)
        list(APPEND _dirs /lib64 /usr/lib64 /lib /usr/lib)
    endif()
    list(REMOVE_DUPLICATES _dirs)
    set(${out} "${_dirs}" PARENT_SCOPE)
endfunction()

# Records the lookup directories for the licensing.closure test, which reads the
# closure of the built files after the build.
function(_blasius_record_closure_dirs)
    _blasius_closure_dirs(_dirs)
    set(BLASIUS_BASELINE_CLOSURE_DIRS "${_dirs}" CACHE INTERNAL
        "Directories the licensing.closure test looks needed libraries up in")
endfunction()

# "Fortran, gfortran 12", "Fortran, gfortran, prebuilt", "C".
function(_blasius_lgpl_describe out prebuilt)
    set(_d "${_baseline_lapack}")
    if(_baseline_fc)
        string(APPEND _d ", ${_baseline_fc}")
        if(NOT prebuilt AND CMAKE_Fortran_COMPILER_VERSION)
            string(REGEX REPLACE "^([0-9]+).*" "\\1" _major "${CMAKE_Fortran_COMPILER_VERSION}")
            string(APPEND _d " ${_major}")
        endif()
    endif()
    if(prebuilt)
        string(APPEND _d ", prebuilt")
    endif()
    set(${out} "${_d}" PARENT_SCOPE)
endfunction()

function(_blasius_check_lgpl_deps)
    cmake_parse_arguments(PARSE_ARGV 0 ARG "PROBE" "" "FILES")
    _blasius_closure_dirs(_dirs)
    set(_files ${ARG_FILES})
    if(ARG_PROBE)
        set(_bin ${CMAKE_CURRENT_BINARY_DIR}/fortran/probe)
        file(REMOVE_RECURSE ${_bin})
        set(_flags -DCMAKE_Fortran_COMPILER=${CMAKE_Fortran_COMPILER})
        foreach(_v CMAKE_TOOLCHAIN_FILE CMAKE_SYSROOT CMAKE_Fortran_COMPILER_TARGET
                   CMAKE_Fortran_FLAGS CMAKE_SHARED_LINKER_FLAGS)
            if(${_v})
                list(APPEND _flags "-D${_v}=${${_v}}")
            endif()
        endforeach()
        try_compile(_ok ${_bin} ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/fortran_probe
                    blasius_fortran_probe CMAKE_FLAGS ${_flags} OUTPUT_VARIABLE _log)
        file(GLOB _files ${_bin}/out/*blasius_fortran_probe*)
        if(NOT _ok OR NOT _files)
            message(FATAL_ERROR "Shipped baseline: the Fortran runtime probe failed to build "
                    "with ${CMAKE_Fortran_COMPILER}, so its dependency closure can't be read "
                    "(BLASIUS_LGPL_DEPS=${BLASIUS_LGPL_DEPS}):\n${_log}")
        endif()
    endif()
    if(NOT _files)
        return()
    endif()
    _blasius_closure_scan(_closure _denied LIBRARIES ${_files} DIRECTORIES ${_dirs}
                          FORMAT ${_blasius_closure_format})
    set(_names "")
    foreach(_d IN LISTS _denied)
        string(REPLACE "|" ";" _f "${_d}")
        list(GET _f 0 _n)
        list(APPEND _names "${_n}")
    endforeach()
    set(BLASIUS_BASELINE_LGPL_DENIED "${_names}" CACHE INTERNAL
        "Deny-listed libraries in the Shipped baseline's closure at configure time")
    if(NOT _denied OR BLASIUS_LGPL_DEPS STREQUAL "quiet")
        return()
    endif()
    set(_prebuilt OFF)
    if(BLASIUS_BASELINE_DIR)
        set(_prebuilt ON)
    endif()
    _blasius_lgpl_describe(_what ${_prebuilt})
    set(_deps "")
    foreach(_d IN LISTS _denied)
        _blasius_closure_describe(_text "${_d}")
        list(APPEND _deps "${_text}")
    endforeach()
    list(REMOVE_DUPLICATES _deps)
    list(JOIN _deps ", " _deps)
    if(BLASIUS_LGPL_DEPS STREQUAL "refuse")
        message(FATAL_ERROR "Shipped baseline (${_what}) depends on ${_deps}; BLASIUS_LGPL_DEPS=refuse. "
                "Use LLVM Flang (-DBLASIUS_FORTRAN_COMPILER=flang), the C_LAPACK flavour "
                "(-DBLASIUS_LAPACK_FLAVOUR=C), or a gfortran whose libgfortran doesn't need it "
                "(GCC 13 or newer); or accept it with -DBLASIUS_LGPL_DEPS=warn.")
    endif()
    message(STATUS "Shipped baseline (${_what}) depends on ${_deps}; BLASIUS_LGPL_DEPS=warn")
endfunction()
