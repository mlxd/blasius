# SPDX-License-Identifier: Apache-2.0
#
# Generates and checks the linker-name shim of one shared library.
# Run as `cmake -P`, by the build (cmake/BLASiusShims.cmake) and by the tests.
#
#   -DMODE=generate|check
#   -DKIND=elf|macho
#   -DLIB=<the built shared library, under its SONAME / install-name file name>
#   -DSHIM=<the shim file: libblasius.so, or libblasius.tbd>
#
# ELF   The shim is a GNU linker script, `INPUT(<SONAME of LIB>)`. The name is
#       relative, so the linker finds the real file beside the script, wherever
#       the directory is. `check` fails unless the INPUT is the SONAME the
#       library records and LIB (so the file the INPUT names) exists under that
#       name.
# Mach-O
#       The shim is a text-based stub (.tbd) stubified from the dylib: the same
#       install name, the full export set and every architecture slice. `check`
#       stubifies LIB again and compares install name, symbol set and archs.
#
#   -DTAPI_KIND=llvm|apple -DTAPI_PROGRAM=<llvm-readtapi, or xcrun>  (Mach-O)
#   -DTBD_FILETYPE=tbd-v4|tbd-v5                                    (Mach-O)
cmake_minimum_required(VERSION 3.24)

foreach(_var IN ITEMS MODE KIND LIB SHIM)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "BLASiusShim: -D${_var}= is required")
    endif()
endforeach()
if(NOT EXISTS "${LIB}")
    message(FATAL_ERROR "BLASiusShim: the library ${LIB} does not exist")
endif()
if(NOT TBD_FILETYPE)
    set(TBD_FILETYPE tbd-v4)
endif()

get_filename_component(_lib_name "${LIB}" NAME)
get_filename_component(_shim_name "${SHIM}" NAME)
set(_stale_hint "Rebuild the `blasius_shims` target; a shim must be regenerated whenever its library is rebuilt or its SONAME / install name changes.")

## ELF
function(elf_soname outvar)
    find_program(_readelf NAMES readelf llvm-readelf)
    if(NOT _readelf)
        message(FATAL_ERROR "BLASiusShim: readelf (or llvm-readelf) is needed to read the SONAME")
    endif()
    execute_process(COMMAND ${_readelf} -d "${LIB}" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "BLASiusShim: readelf -d ${LIB} failed:\n${out}${err}")
    endif()
    if(NOT out MATCHES "\\(SONAME\\)[ \t]+Library soname: \\[([^]]+)\\]")
        message(FATAL_ERROR "BLASiusShim: ${LIB} records no SONAME")
    endif()
    set(${outvar} "${CMAKE_MATCH_1}" PARENT_SCOPE)
endfunction()

function(elf_generate)
    elf_soname(soname)
    file(WRITE "${SHIM}"
"/* ${_shim_name}: linker-name shim, GENERATED. The one real library is ${soname}. */
INPUT(${soname})
")
endfunction()

function(elf_check)
    elf_soname(soname)
    if(NOT EXISTS "${SHIM}")
        message(FATAL_ERROR "BLASiusShim: the shim ${SHIM} does not exist")
    endif()
    if(IS_SYMLINK "${SHIM}")
        message(FATAL_ERROR "BLASiusShim: ${SHIM} is a symlink; the wheel layout has none (a linker script is a regular file)")
    endif()
    file(READ "${SHIM}" text)
    string(REGEX REPLACE "/\\*.*\\*/" "" text "${text}")
    if(NOT text MATCHES "^[ \t\r\n]*INPUT\\([ \t]*([^ \t)]+)[ \t]*\\)[ \t\r\n]*$")
        message(FATAL_ERROR "BLASiusShim: ${SHIM} is not a single INPUT(<name>) linker script:\n${text}")
    endif()
    set(input "${CMAKE_MATCH_1}")
    if(input MATCHES "/")
        message(FATAL_ERROR "BLASiusShim: the INPUT in ${SHIM} must be a bare file name (found ${input}); a path would not survive moving the directory")
    endif()
    if(NOT input STREQUAL soname)
        message(FATAL_ERROR "BLASiusShim: stale shim ${SHIM}: INPUT(${input}) but ${LIB} has SONAME ${soname}. ${_stale_hint}")
    endif()
    if(NOT _lib_name STREQUAL input)
        message(FATAL_ERROR "BLASiusShim: ${SHIM} names ${input} but the library given is ${_lib_name}. ${_stale_hint}")
    endif()
endfunction()

## Mach-O
function(stubify out)
    if(TAPI_KIND STREQUAL "apple")
        set(cmd ${TAPI_PROGRAM} tapi stubify --filetype=${TBD_FILETYPE} "${LIB}" -o "${out}")
    elseif(TAPI_KIND STREQUAL "llvm")
        set(cmd ${TAPI_PROGRAM} -stubify "${LIB}" --filetype=${TBD_FILETYPE} -o "${out}")
    else()
        message(FATAL_ERROR "BLASiusShim: -DTAPI_KIND=llvm|apple and -DTAPI_PROGRAM= are required for Mach-O")
    endif()
    execute_process(COMMAND ${cmd} RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE e)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "BLASiusShim: stubify failed (${rc}): ${cmd}\n${o}\n${e}")
    endif()
endfunction()

function(macho_generate)
    stubify("${SHIM}")
endfunction()

function(macho_check)
    if(NOT EXISTS "${SHIM}")
        message(FATAL_ERROR "BLASiusShim: the shim ${SHIM} does not exist")
    endif()
    set(fresh "${SHIM}.fresh")
    stubify("${fresh}")
    if(TAPI_KIND STREQUAL "llvm")
        # Compares install name, versions, archs and symbols, whatever the TBD version.
        execute_process(COMMAND ${TAPI_PROGRAM} -compare "${fresh}" "${SHIM}"
                        RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE e)
        set(same ${rc})
        set(detail "${o}${e}")
    else()
        file(READ "${fresh}" a)
        file(READ "${SHIM}" b)
        if(a STREQUAL b)
            set(same 0)
        else()
            set(same 1)
            set(detail "regenerated stub differs from ${SHIM}")
        endif()
    endif()
    file(REMOVE "${fresh}")
    if(NOT same EQUAL 0)
        message(FATAL_ERROR "BLASiusShim: stale shim ${SHIM} does not match ${LIB}:\n${detail}\n${_stale_hint}")
    endif()
endfunction()

## Dispatch
if(NOT KIND STREQUAL "elf" AND NOT KIND STREQUAL "macho")
    message(FATAL_ERROR "BLASiusShim: -DKIND=elf|macho")
endif()
if(MODE STREQUAL "generate")
    cmake_language(CALL ${KIND}_generate)
    # A shim that was just generated must pass; a failure here is a bug in this script.
    cmake_language(CALL ${KIND}_check)
elseif(MODE STREQUAL "check")
    cmake_language(CALL ${KIND}_check)
else()
    message(FATAL_ERROR "BLASiusShim: -DMODE=generate|check")
endif()
