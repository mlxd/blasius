# SPDX-License-Identifier: Apache-2.0
#
# Embed one width of the Shipped baseline (cmake -P script;
# BLASIUS_BASELINE_LINK=embedded, ADR 0003, ADR 0006).
#
# Input : RENAMED, the width's renamed and localized baseline object
#         (rename.cmake), and REGISTRATION, its registration object
#         (embedded.c: the generated shipped-baseline registration plus the
#         anchor function ANCHOR).
# Output: one relocatable object (OUTPUT). The registration's table entries
#         resolve to the baseline's definitions inside it, and every global the
#         baseline defined (its API names, all it has left after rename.cmake)
#         becomes local (ELF) or private extern (Mach-O). What stays global is
#         the registration object's own: ANCHOR, plus whatever the compiler
#         generated for it (a sanitizer's module-wide flags, which must stay
#         shared with the rest of the module; localizing ASan's common
#         ___asan_globals_registered crashed at start-up).
#
#   ELF   : cc -r, then objcopy --localize-symbols=<the baseline's globals>,
#           with COMDAT groups dissolved (below). RUNTIME_ARCHIVES (optional,
#           ;-list): static runtime archives whose needed members are merged in
#           and localized with the baseline: LLVM Flang's runtime (flang_rt),
#           which a Flang-built shared baseline also links statically and
#           hides (ADR 0011), so it never reaches the Consumer's link.
#   Mach-O: cc -r with ld's -unexported_symbols_list (driven through the
#           compiler, as rename.cmake does), twice. The first makes local every
#           symbol that is listed or hidden, so the anchor has default
#           visibility there (embedded.c). The second hides the anchor and,
#           with -keep_private_externs, leaves it to the final link. Apple's
#           linker refuses a weak reference that nothing defines. So the
#           registration comes as assembler text, and each table entry that
#           the baseline lacks becomes 0 in it: a Gap, as an undefined weak
#           reference is on ELF.
#
# Variables: FORMAT (ELF|MACHO), RENAMED, REGISTRATION, ANCHOR, OUTPUT, CC, NM,
# OBJCOPY (ELF only), CC_FLAGS (compiler --target, optional),
# OSX_ARCHITECTURES (optional), RUNTIME_ARCHIVES (ELF only, optional).

cmake_minimum_required(VERSION 3.18)

foreach(_v FORMAT RENAMED REGISTRATION ANCHOR OUTPUT CC NM)
    if(NOT ${_v})
        message(FATAL_ERROR "embed.cmake: ${_v} is required")
    endif()
endforeach()

set(_cc "${CC}")
if(CC_FLAGS)
    list(APPEND _cc "--target=${CC_FLAGS}")
endif()
foreach(_a IN LISTS OSX_ARCHITECTURES)
    list(APPEND _cc -arch ${_a})
endforeach()

function(_run)
    execute_process(COMMAND ${ARGV} RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    if(NOT _rc EQUAL 0)
        string(REPLACE ";" " " _cmd "${ARGV}")
        message(FATAL_ERROR "embed.cmake: failed (${_rc}): ${_cmd}\n${_out}\n${_err}")
    endif()
    set(_run_out "${_out}" PARENT_SCOPE)
endfunction()

if(FORMAT STREQUAL "MACHO")
    set(_us "_")
elseif(FORMAT STREQUAL "ELF")
    set(_us "")
    if(NOT OBJCOPY)
        message(FATAL_ERROR "embed.cmake: OBJCOPY is required for ELF")
    endif()
else()
    message(FATAL_ERROR "embed.cmake: FORMAT must be ELF or MACHO")
endif()

# Defined globals of an object, as a list.
function(_globals_of object outvar)
    _run("${NM}" -g --defined-only -P "${object}")
    string(REGEX MATCHALL "[^\n]+" _lines "${_run_out}")
    set(_names "")
    foreach(_l IN LISTS _lines)
        if(_l MATCHES "^([^ ]+) ([A-Za-z]) ")
            list(APPEND _names "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    set(${outvar} "${_names}" PARENT_SCOPE)
endfunction()

_globals_of("${RENAMED}" _baseline)
if(NOT _baseline)
    message(FATAL_ERROR "embed.cmake: ${RENAMED} defines no globals")
endif()
string(REPLACE ";" "\n" _list "${_baseline}")
file(WRITE "${OUTPUT}.localize" "${_list}\n")

if(FORMAT STREQUAL "MACHO")
    file(READ "${REGISTRATION}" _asm)
    string(REGEX MATCHALL "\\.weak_reference[ \t]+[^ \t\n]+" _null "${_asm}")
    list(TRANSFORM _null REPLACE ".*[ \t]" "")
    # What the baseline defines, or takes from a library at the final link (an OpenMP runtime).
    _run("${NM}" -u "${RENAMED}")
    string(REGEX MATCHALL "[^ \n]+" _needed "${_run_out}")
    list(REMOVE_ITEM _null ${_baseline} ${_needed})
    foreach(_n IN LISTS _null)
        string(REPLACE "\t.weak_reference\t${_n}\n" "" _asm "${_asm}")
        string(REPLACE "\t.quad\t${_n}\n" "\t.quad\t0\n" _asm "${_asm}")
    endforeach()
    file(WRITE "${OUTPUT}.registration.s" "${_asm}")
    _run(${_cc} -c "${OUTPUT}.registration.s" -o "${OUTPUT}.registration.o")
    _run(${_cc} -r -nostdlib "${RENAMED}" "${OUTPUT}.registration.o"
         "-Wl,-unexported_symbols_list,${OUTPUT}.localize" -o "${OUTPUT}.merged")
    file(WRITE "${OUTPUT}.localize" "_${ANCHOR}\n")
    _run(${_cc} -r -nostdlib "${OUTPUT}.merged" -Wl,-keep_private_externs
         "-Wl,-unexported_symbols_list,${OUTPUT}.localize" -o "${OUTPUT}.tmp")
    file(REMOVE "${OUTPUT}.merged" "${OUTPUT}.registration.s" "${OUTPUT}.registration.o")
else()
    set(_runtime "")
    if(RUNTIME_ARCHIVES)
        set(_runtime -Wl,--start-group ${RUNTIME_ARCHIVES} -Wl,--end-group)
    endif()
    _run(${_cc} -r -nostdlib "${RENAMED}" "${REGISTRATION}" ${_runtime} -o "${OUTPUT}.merged")
    if(RUNTIME_ARCHIVES)
        # The runtime members' globals go local too: everything global that
        # the registration object didn't define.
        _globals_of("${OUTPUT}.merged" _merged)
        _globals_of("${REGISTRATION}" _registration)
        if(_registration)
            list(REMOVE_ITEM _merged ${_registration})
        endif()
        string(REPLACE ";" "\n" _list "${_merged}")
        file(WRITE "${OUTPUT}.localize" "${_list}\n")
    endif()
    # COMDAT groups dissolve into ordinary sections. LLVM Flang puts its string
    # constants (_QQcl*) in COMDAT groups; both widths have the same ones, the
    # linker keeps one width's copy, and the other width's references, local
    # after localizing, would point into the discarded copy. Every symbol in
    # them is local now, so each width keeps its own.
    _run("${OBJCOPY}" "--localize-symbols=${OUTPUT}.localize" --remove-section=.group
         "${OUTPUT}.merged" "${OUTPUT}.tmp")
    if(RUNTIME_ARCHIVES)
        # objcopy can't localize GNU unique symbols (the runtime's C++ template
        # statics), so each width's copies get names of their own instead,
        # outside the blasius_ namespace that libblasius exports.
        _run("${NM}" -g --defined-only -P "${OUTPUT}.tmp")
        string(REGEX MATCHALL "[^\n]+ u [^\n]*" _unique "${_run_out}")
        set(_redefine "")
        foreach(_l IN LISTS _unique)
            string(REGEX REPLACE " .*" "" _sym "${_l}")
            string(APPEND _redefine "${_sym} _${ANCHOR}_${_sym}\n")
        endforeach()
        if(_redefine)
            file(WRITE "${OUTPUT}.unique" "${_redefine}")
            _run("${OBJCOPY}" "--redefine-syms=${OUTPUT}.unique" "${OUTPUT}.tmp")
            file(REMOVE "${OUTPUT}.unique")
        endif()
    endif()
    file(REMOVE "${OUTPUT}.merged")
endif()
file(REMOVE "${OUTPUT}.localize")

# Verify: the anchor is global, none of the baseline's globals is, and the
# registration's table found the baseline (its cblas_ddot entry is defined
# inside the object).
_globals_of("${OUTPUT}.tmp" _globals)
if(NOT "${_us}${ANCHOR}" IN_LIST _globals)
    message(FATAL_ERROR "embed.cmake: ${_us}${ANCHOR} is not global in ${OUTPUT}")
endif()
set(_left "")
foreach(_g IN LISTS _globals)
    if(_g MATCHES "^${_us}blasius_(lp64|ilp64)_")
        list(APPEND _left "${_g}")
    endif()
endforeach()
if(_left)
    list(LENGTH _left _n)
    list(SUBLIST _left 0 20 _show)
    message(FATAL_ERROR "embed.cmake: ${_n} baseline symbols are still global, e.g. ${_show}")
endif()
_run("${NM}" -u -P "${OUTPUT}.tmp")
if(_run_out MATCHES "(^|\n)${_us}blasius_(lp64|ilp64)_cblas_ddot ")
    message(FATAL_ERROR "embed.cmake: the registration's cblas_ddot entry is not defined by the baseline")
endif()

file(RENAME "${OUTPUT}.tmp" "${OUTPUT}")
string(REPLACE ";" " " _globals "${_globals}")
message(STATUS "embed.cmake: ${OUTPUT}: globals ${_globals}")
