# SPDX-License-Identifier: Apache-2.0
#
# What a shared library or an object file says about itself, for the check
# scripts (`cmake -P`) on Linux and macOS: nm and readelf on ELF, nm and otool
# on Mach-O. Names come back without Mach-O's leading underscore, so one
# expectation serves both.
#
#   SO_PATH_VARIABLE            the loader's library search variable
#   SO_SUFFIX                   .so or .dylib
#   so_exports(<lib> <out>)     names the library defines for others
#   so_weak_exports(<lib> <out>) the weak ones among them
#   so_archive_names(<archive> <weak> <strong>) what the members of an archive define
#   so_undefined(<file> <out>)  names a library or object needs from elsewhere
#   so_soname(<lib> <out>)      its SONAME or install name, without @rpath/
#   so_needed(<file> <out>)     the libraries it asks the loader for
#   so_search_paths(<file> <out>) its DT_RUNPATH or DT_RPATH entries, or its LC_RPATHs

if(APPLE)
    set(SO_PATH_VARIABLE DYLD_LIBRARY_PATH)
    set(SO_SUFFIX .dylib)
else()
    set(SO_PATH_VARIABLE LD_LIBRARY_PATH)
    set(SO_SUFFIX .so)
endif()

# Runs a tool and gives its output as a list of lines.
function(_so_lines out)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE text ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${err}")
    endif()
    string(REPLACE "\n" ";" lines "${text}")
    set(${out} "${lines}" PARENT_SCOPE)
endfunction()

# The first capture group of <regex> in each matching line.
function(_so_capture out regex)
    set(found "")
    foreach(line IN LISTS ARGN)
        if(line MATCHES "${regex}")
            list(APPEND found "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    set(${out} "${found}" PARENT_SCOPE)
endfunction()

function(so_exports lib out)
    if(APPLE)
        _so_lines(lines nm -gU ${lib})
        _so_capture(names "^[0-9a-fA-F]+ [A-Za-z] _([^ ]+)$" ${lines})
    else()
        _so_lines(lines nm -D --defined-only ${lib})
        # A symbol version (name@VER) is not part of the name.
        _so_capture(names "^[0-9a-fA-F]+ [A-Za-z] ([^ @]+)" ${lines})
    endif()
    set(${out} "${names}" PARENT_SCOPE)
endfunction()

function(so_weak_exports lib out)
    if(APPLE)
        _so_lines(lines nm -gUm ${lib})
        _so_capture(names " weak external _([^ ]+)" ${lines})
    else()
        _so_lines(lines nm -D --defined-only ${lib})
        _so_capture(names "^[0-9a-fA-F]+ [WwVv] ([^ @]+)" ${lines})
    endif()
    set(${out} "${names}" PARENT_SCOPE)
endfunction()

function(so_archive_names archive weak strong)
    if(APPLE)
        _so_lines(lines nm -Um ${archive})
        set(kept "")
        set(plain "")
        foreach(line IN LISTS lines)
            if(line MATCHES " weak (private )?external _([^ ]+)")
                list(APPEND kept "${CMAKE_MATCH_2}")
            elseif(line MATCHES " external _([^ ]+)")
                list(APPEND plain "${CMAKE_MATCH_1}")
            endif()
        endforeach()
    else()
        _so_lines(lines nm --defined-only ${archive})
        _so_capture(kept "^[0-9a-fA-F]+ [WV] ([^ ]+)$" ${lines})
        _so_capture(plain "^[0-9a-fA-F]+ [TDBR] ([^ ]+)$" ${lines})
    endif()
    set(${weak} "${kept}" PARENT_SCOPE)
    set(${strong} "${plain}" PARENT_SCOPE)
endfunction()

function(so_undefined file out)
    if(APPLE)
        _so_lines(lines nm -u ${file})
        list(TRANSFORM lines REPLACE "^ *U " "")
        _so_capture(names "^_([^ ]+)$" ${lines})
    else()
        execute_process(COMMAND nm -D -u ${file} OUTPUT_VARIABLE dynamic ERROR_QUIET)
        if(dynamic)
            string(REPLACE "\n" ";" lines "${dynamic}")
        else()
            _so_lines(lines nm -u ${file}) # an object file has no dynamic symbols
        endif()
        _so_capture(names "^ *[UwWvV] ([^ @]+)" ${lines})
    endif()
    set(${out} "${names}" PARENT_SCOPE)
endfunction()

function(so_soname lib out)
    if(APPLE)
        _so_lines(lines otool -D ${lib})
        _so_capture(name "^(.*[^:])$" ${lines})
        string(REGEX REPLACE "^@rpath/" "" name "${name}")
    else()
        _so_lines(lines readelf -d ${lib})
        _so_capture(name "\\(SONAME\\)[^[]*\\[([^]]*)\\]" ${lines})
    endif()
    set(${out} "${name}" PARENT_SCOPE)
endfunction()

function(so_needed file out)
    if(APPLE)
        _so_lines(lines otool -L ${file})
        _so_capture(names "^[ \t]+([^ ]+) \\(compatibility" ${lines})
        # A library's own install name is the first entry.
        _so_lines(lines otool -D ${file})
        _so_capture(own "^(.*[^:])$" ${lines})
        if(own)
            list(REMOVE_ITEM names ${own})
        endif()
        list(TRANSFORM names REPLACE "^@rpath/" "")
    else()
        _so_lines(lines readelf -d ${file})
        _so_capture(names "\\(NEEDED\\)[^[]*\\[([^]]*)\\]" ${lines})
    endif()
    set(${out} "${names}" PARENT_SCOPE)
endfunction()

function(so_search_paths file out)
    if(APPLE)
        _so_lines(lines otool -l ${file})
        _so_capture(paths "^ +path (.+) \\(offset [0-9]+\\)$" ${lines})
    else()
        _so_lines(lines readelf -dW ${file})
        set(paths "")
        foreach(line IN LISTS lines)
            if(line MATCHES "\\((RUNPATH|RPATH)\\)[^[]*\\[([^]]*)\\]")
                string(REPLACE ":" ";" entries "${CMAKE_MATCH_2}")
                list(APPEND paths ${entries})
            endif()
        endforeach()
    endif()
    set(${out} "${paths}" PARENT_SCOPE)
endfunction()
