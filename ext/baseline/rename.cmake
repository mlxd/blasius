# SPDX-License-Identifier: Apache-2.0
#
# Rename and localize one width of the Shipped baseline (cmake -P script).
#
# Input : a static OpenBLAS archive (ARCHIVE) and its source tree.
# Output: one relocatable object (OUTPUT) whose only global definitions are the
#         OpenBLAS API names with PREFIX prepended (the width's mangling preset,
#         e.g. cblas_ddot -> blasius_lp64_cblas_ddot, ddot_ -> blasius_lp64_ddot_).
#         Every other definition is local, so nothing internal can leak or
#         interpose. OUTPUT.symbols lists the exported names.
#
# The API is OpenBLAS's own export list (exports/gensymbol, the list its shared
# library exports), taken as a superset over its optional precisions and
# underscore conventions, then cut down to the names this archive defines.
#
#   ELF   : cc -r --whole-archive, then objcopy --redefine-syms
#           --keep-global-symbols.
#   Mach-O: cc -r -all_load with ld's -alias_list and -exported_symbols_list
#           (driven through the compiler, which passes -platform_version that
#           Xcode 26's ld requires; no -ld_classic, no GNU objcopy).
#
# Variables: FORMAT (ELF|MACHO), ARCHIVE, OUTPUT, PREFIX, OPENBLAS_SOURCE_DIR,
# CC, NM, OBJCOPY (ELF only), CC_FLAGS (compiler --target, optional),
# OSX_ARCHITECTURES (optional), LISTS_ONLY (stop after writing the rename and
# keep lists to <OUTPUT dir>/<OUTPUT stem>.rename/; used by the Mach-O check).

cmake_minimum_required(VERSION 3.18)

foreach(_v FORMAT ARCHIVE OUTPUT PREFIX OPENBLAS_SOURCE_DIR CC NM)
    if(NOT ${_v})
        message(FATAL_ERROR "rename.cmake: ${_v} is required")
    endif()
endforeach()
if(NOT FORMAT MATCHES "^(ELF|MACHO)$")
    message(FATAL_ERROR "rename.cmake: FORMAT must be ELF or MACHO")
endif()

get_filename_component(_work "${OUTPUT}" DIRECTORY)
get_filename_component(_stem "${OUTPUT}" NAME_WE)
set(_work "${_work}/${_stem}.rename")
file(REMOVE_RECURSE "${_work}")
file(MAKE_DIRECTORY "${_work}")

set(_cc "${CC}")
if(CC_FLAGS)
    list(APPEND _cc "--target=${CC_FLAGS}")
endif()
foreach(_a IN LISTS OSX_ARCHITECTURES)
    list(APPEND _cc -arch ${_a})
endforeach()

if(FORMAT STREQUAL "MACHO")
    set(_us "_")
else()
    set(_us "")
endif()

function(_run)
    execute_process(COMMAND ${ARGV} RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    if(NOT _rc EQUAL 0)
        string(REPLACE ";" " " _cmd "${ARGV}")
        message(FATAL_ERROR "rename.cmake: failed (${_rc}): ${_cmd}\n${_out}\n${_err}")
    endif()
    set(_run_out "${_out}" PARENT_SCOPE)
endfunction()

## 1. Candidate API names from OpenBLAS's export list ------------------------
# gensymbol objcopy mode prints "old new" pairs. Arguments: arch, underscore,
# EXPRECISION, NO_CBLAS, NO_LAPACK, NO_LAPACKE, NEED2UNDERSCORES, ONLY_CBLAS,
# prefix, suffix, BUILD_LAPACK_DEPRECATED, bfloat16, half, s, d, c, z.
# All optional sets are switched on (a superset); x86_64 adds gemm3m. Run from
# exports/ because the script looks for ../lapack-netlib.
set(_candidates "")
foreach(_need2 0 1)
    # Called directly (not via _run) so the empty prefix/suffix survive.
    execute_process(
        COMMAND sh "${OPENBLAS_SOURCE_DIR}/exports/gensymbol" objcopy x86_64 _
                1 0 0 0 ${_need2} 0 "" "" 1 1 1 1 1 1 1
        WORKING_DIRECTORY "${OPENBLAS_SOURCE_DIR}/exports"
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "rename.cmake: gensymbol failed (${_rc}): ${_err}")
    endif()
    string(APPEND _candidates "${_out}")
endforeach()
string(REGEX MATCHALL "[^\n]+" _lines "${_candidates}")
foreach(_l IN LISTS _lines)
    string(REGEX MATCH "^[^ ]+" _name "${_l}")
    set("_api_${_name}" 1)
endforeach()

## 2. Combine into one relocatable object (ELF) -----------------------------
if(FORMAT STREQUAL "ELF")
    set(_combined "${_work}/combined.o")
    _run(${_cc} -r -nostdlib -Wl,--whole-archive "${ARCHIVE}" -Wl,--no-whole-archive
         -o "${_combined}")
    set(_scan "${_combined}")
else()
    set(_scan "${ARCHIVE}")
endif()

## 3. Defined globals, intersected with the API ----------------------------
_run("${NM}" -g --defined-only -P "${_scan}")
string(REGEX MATCHALL "[^\n]+" _lines "${_run_out}")
set(_rename "")
set(_keep "")
set(_exported "")
set(_count 0)
set(_seen "")
foreach(_l IN LISTS _lines)
    # POSIX format: "name type value [size]"; skip archive member headers.
    if(NOT _l MATCHES "^([^ ]+) ([A-Za-z]) ")
        continue()
    endif()
    set(_sym "${CMAKE_MATCH_1}")
    if(FORMAT STREQUAL "MACHO")
        if(NOT _sym MATCHES "^_(.+)$")
            continue()
        endif()
        set(_name "${CMAKE_MATCH_1}")
    else()
        set(_name "${_sym}")
    endif()
    if(NOT DEFINED "_api_${_name}" OR DEFINED "_done_${_name}")
        continue()
    endif()
    set("_done_${_name}" 1)
    math(EXPR _count "${_count} + 1")
    string(APPEND _rename "${_us}${_name} ${_us}${PREFIX}${_name}\n")
    string(APPEND _keep "${_us}${PREFIX}${_name}\n")
    if(FORMAT STREQUAL "ELF")
        # GNU objcopy matches --keep-global-symbols against the renamed name,
        # llvm-objcopy (picked by a clang toolchain) against the original one.
        # Listing both keeps the API global under either; no other symbol has
        # either spelling once the rename has run.
        string(APPEND _keep "${_name}\n")
    endif()
    string(APPEND _exported "${PREFIX}${_name}\n")
endforeach()
if(_count EQUAL 0)
    message(FATAL_ERROR "rename.cmake: no OpenBLAS API symbols found in ${ARCHIVE}")
endif()
file(WRITE "${_work}/rename.txt" "${_rename}")
file(WRITE "${_work}/keep.txt" "${_keep}")
if(LISTS_ONLY)
    # Cross-host check of the Mach-O lists, where Apple's ld is unavailable.
    message(STATUS "rename.cmake: ${_count} API symbols; lists in ${_work}")
    return()
endif()

# OpenBLAS with LAPACK has about 5000 names: far fewer means that objects are missing from the archive.
if(_count LESS 1000)
    message(FATAL_ERROR "rename.cmake: only ${_count} OpenBLAS API symbols in ${ARCHIVE}: the archive is incomplete")
endif()

## 4. Rename and localize ---------------------------------------------------
if(FORMAT STREQUAL "ELF")
    if(NOT OBJCOPY)
        message(FATAL_ERROR "rename.cmake: OBJCOPY is required for ELF")
    endif()
    _run("${OBJCOPY}" "--redefine-syms=${_work}/rename.txt"
         "--keep-global-symbols=${_work}/keep.txt" "${_combined}" "${OUTPUT}.tmp")
else()
    # OpenBLAS's assembler marks its objects .subsections_via_symbols, which tells
    # the linker that every symbol starts a piece of code of its own. That is not
    # true of them: the kernels fall through local labels such as .L05. With an
    # -O option on its command line, clang lets Apple's linker merge pieces with
    # equal contents, and the kernels in the linked library then have holes. The
    # combined object has the mark only if every input has it, so one input
    # without it keeps the section whole.
    file(WRITE "${_work}/whole-section.s" ".text\n")
    _run(${_cc} -c "${_work}/whole-section.s" -o "${_work}/whole-section.o")
    _run(${_cc} -r -nostdlib -Wl,-all_load "${ARCHIVE}" "${_work}/whole-section.o"
         "-Wl,-alias_list,${_work}/rename.txt"
         "-Wl,-exported_symbols_list,${_work}/keep.txt"
         -o "${OUTPUT}.tmp")
endif()

## 5. Verify: every global definition carries the prefix -------------------
if(FORMAT STREQUAL "MACHO")
    # MH_SUBSECTIONS_VIA_SYMBOLS is 0x2000 in the flags of a 64-bit header.
    file(READ "${OUTPUT}.tmp" _magic LIMIT 4 HEX)
    file(READ "${OUTPUT}.tmp" _flags OFFSET 25 LIMIT 1 HEX)
    if(_magic STREQUAL "cffaedfe" AND _flags MATCHES "^[2367abef]")
        message(FATAL_ERROR "rename.cmake: ${OUTPUT} is marked .subsections_via_symbols: "
                            "the linker could remove parts of OpenBLAS's kernels")
    endif()
endif()
_run("${NM}" -g --defined-only -P "${OUTPUT}.tmp")
string(REGEX MATCHALL "[^\n]+" _lines "${_run_out}")
set(_bad "")
set(_good 0)
foreach(_l IN LISTS _lines)
    if(NOT _l MATCHES "^([^ ]+) ([A-Za-z]) ")
        continue()
    endif()
    if(CMAKE_MATCH_1 MATCHES "^${_us}${PREFIX}")
        math(EXPR _good "${_good} + 1")
    else()
        list(APPEND _bad "${CMAKE_MATCH_1}")
    endif()
endforeach()
if(_bad)
    list(LENGTH _bad _nbad)
    list(SUBLIST _bad 0 20 _show)
    message(FATAL_ERROR "rename.cmake: ${_nbad} unprefixed globals remain, e.g. ${_show}")
endif()
if(NOT _good EQUAL _count)
    message(FATAL_ERROR "rename.cmake: expected ${_count} API globals, found ${_good}")
endif()

file(WRITE "${OUTPUT}.symbols" "${_exported}")
file(RENAME "${OUTPUT}.tmp" "${OUTPUT}")
message(STATUS "rename.cmake: ${_count} API symbols exported as ${PREFIX}*")
