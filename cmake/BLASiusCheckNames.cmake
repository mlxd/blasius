# SPDX-License-Identifier: Apache-2.0
#
# blasius_check_names(<target>)
#
# A post-link check against a silent mislink (ADR 0002). libblasius exports
# only blasius_* names, so a shared object whose source says cblas_dgemm and
# that was compiled against a stock cblas.h links without error against
# BLASius::blasius alone: the undefined cblas_dgemm is left for the loader,
# which then binds it to whatever exports that name (or fails at the first
# call). The check reads the finished object's undefined symbols and fails the
# build when it still references a standard CBLAS/LAPACKE name and linked
# neither BLASius::compat / BLASius::compat64 (which settle the name in the
# object) nor BLASius::override (which supplies it at load time).
#
# It also warns when a target links BLASius::compat together with a static
# archive that defines standard names: a provider archive earlier on the link
# line wins at zero cost, a link-time Bypass the run-time scan cannot see.
#
# Shared and module libraries only. An executable with an unresolved name does
# not link at all, and -z defs is advised to Consumers rather than imposed,
# because it rejects every CPython extension module.
#
# Enabled automatically for every shared or module library that links
# BLASius::blasius, in the whole build, when the package is found (or, in the
# BLASius tree, when it is configured). Opt out
#   - for the build:   set(BLASIUS_CHECK_NAMES OFF)  (or -DBLASIUS_CHECK_NAMES=OFF)
#   - for one target:  set_property(TARGET <t> PROPERTY BLASIUS_CHECK_NAMES OFF)
# Calling blasius_check_names(<target>) yourself works for any target and
# honours the same opt-outs.
#
# Needs `nm` (CMAKE_NM, or found on PATH); without it the check is skipped with
# a status message. It runs `cmake -P BLASiusCheckNamesRun.cmake` after the
# link, which sits beside this file.
include_guard(GLOBAL)

set(_BLASIUS_NAMES_DIR "${CMAKE_CURRENT_LIST_DIR}")

# The objcopy map for `objcopy --redefine-syms` (blasius/redirect.h is the
# source-level equivalent): beside this file in an installed package, generated in
# a BLASius build.
if(BLASIUS_GENERATED_DIR)
    set(BLASIUS_REDIRECT_SYMS "${BLASIUS_GENERATED_DIR}/cmake/blasius-redirect.syms")
else()
    set(BLASIUS_REDIRECT_SYMS "${CMAKE_CURRENT_LIST_DIR}/blasius-redirect.syms")
endif()
set_property(GLOBAL PROPERTY _BLASIUS_REDIRECT_SYMS "${BLASIUS_REDIRECT_SYMS}")

if(NOT DEFINED BLASIUS_CHECK_NAMES)
    set(BLASIUS_CHECK_NAMES ON)
endif()

# The targets BLASius itself provides, under both spellings (in the BLASius
# tree and from the installed package).
set(_BLASIUS_NAMES_MAIN blasius BLASius::blasius)
set(_BLASIUS_NAMES_COMPAT blasius_compat BLASius::compat blasius_compat64 BLASius::compat64)
set(_BLASIUS_NAMES_OVERRIDE blasius_override BLASius::override)

# Every target `target` links, directly or through INTERFACE_LINK_LIBRARIES
# (aliases resolved), in `out_targets`; static archives named by path in
# `out_files`.
function(_blasius_link_closure target out_targets out_files)
    set(todo ${target})
    set(seen "")
    set(files "")
    while(todo)
        list(POP_FRONT todo cur)
        if(cur IN_LIST seen)
            continue()
        endif()
        list(APPEND seen ${cur})
        set(entries "")
        if(cur STREQUAL target)
            # The target's own link line. A dependency's PRIVATE libraries reach
            # it through its INTERFACE_LINK_LIBRARIES as $<LINK_ONLY:...>.
            get_target_property(own ${cur} LINK_LIBRARIES)
            if(own)
                list(APPEND entries ${own})
            endif()
        endif()
        get_target_property(more ${cur} INTERFACE_LINK_LIBRARIES)
        if(more)
            list(APPEND entries ${more})
        endif()
        foreach(entry IN LISTS entries)
            # Unwrap the single-condition forms CMake itself writes.
            string(REGEX REPLACE "^\\$<(LINK_ONLY|BUILD_INTERFACE|INSTALL_INTERFACE|TARGET_NAME_IF_EXISTS):(.*)>$" "\\2" entry "${entry}")
            if(entry MATCHES "\\$<")
                continue()
            endif()
            if(TARGET ${entry})
                get_target_property(real ${entry} ALIASED_TARGET)
                if(real)
                    set(entry ${real})
                endif()
                list(APPEND todo ${entry})
            elseif(entry MATCHES "\\.a$")
                list(APPEND files ${entry})
            endif()
        endforeach()
    endwhile()
    set(${out_targets} "${seen}" PARENT_SCOPE)
    set(${out_files} "${files}" PARENT_SCOPE)
endfunction()

function(_blasius_names_find_nm out)
    if(DEFINED CACHE{BLASIUS_NM} AND BLASIUS_NM)
        set(${out} "${BLASIUS_NM}" PARENT_SCOPE)
        return()
    endif()
    if(CMAKE_NM)
        set(nm "${CMAKE_NM}")
    else()
        find_program(nm NAMES nm llvm-nm)
    endif()
    set(BLASIUS_NM "${nm}" CACHE INTERNAL "nm used by blasius_check_names")
    set(${out} "${nm}" PARENT_SCOPE)
endfunction()

# Attach the check to `target`. Runs at the end of the directory that called
# blasius_check_names (or the end of the top level, for the automatic pass), so
# the target's link line is complete.
function(_blasius_names_attach target in_directory)
    if(NOT BLASIUS_CHECK_NAMES)
        return()
    endif()
    get_property(opted TARGET ${target} PROPERTY BLASIUS_CHECK_NAMES SET)
    if(opted)
        get_property(enabled TARGET ${target} PROPERTY BLASIUS_CHECK_NAMES)
        if(NOT enabled)
            return()
        endif()
    endif()
    _blasius_names_find_nm(nm)
    if(NOT nm)
        message(STATUS "blasius_check_names(${target}): no nm found, check skipped")
        return()
    endif()

    _blasius_link_closure(${target} closure files)
    set(links_main OFF)
    set(links_compat OFF)
    set(links_override OFF)
    foreach(t IN LISTS closure)
        if(t IN_LIST _BLASIUS_NAMES_MAIN)
            set(links_main ON)
        endif()
        if(t IN_LIST _BLASIUS_NAMES_COMPAT)
            set(links_compat ON)
        endif()
        if(t IN_LIST _BLASIUS_NAMES_OVERRIDE)
            set(links_override ON)
        endif()
    endforeach()
    if(NOT links_main AND NOT links_compat AND NOT links_override)
        return()
    endif()

    # Archives that could hide a static provider: every static library the
    # target links that is not one of BLASius's own.
    set(archives "")
    if(links_compat)
        foreach(t IN LISTS closure)
            if(t STREQUAL target OR t IN_LIST _BLASIUS_NAMES_MAIN OR t IN_LIST _BLASIUS_NAMES_COMPAT
               OR t IN_LIST _BLASIUS_NAMES_OVERRIDE)
                continue()
            endif()
            get_target_property(type ${t} TYPE)
            if(type STREQUAL "STATIC_LIBRARY")
                list(APPEND archives "$<TARGET_FILE:${t}>")
            endif()
        endforeach()
        list(APPEND archives ${files})
    endif()

    set(is_macho OFF)
    if(APPLE)
        set(is_macho ON)
    endif()
    get_property(syms GLOBAL PROPERTY _BLASIUS_REDIRECT_SYMS)
    set(command
        ${CMAKE_COMMAND}
        -DFILE=$<TARGET_FILE:${target}>
        -DTARGET_NAME=${target}
        -DNM=${nm}
        -DSYMS=${syms}
        -DMACHO=${is_macho}
        -DLINKS_COMPAT=${links_compat}
        -DLINKS_OVERRIDE=${links_override}
        "-DARCHIVES=${archives}"
        -P ${_BLASIUS_NAMES_DIR}/BLASiusCheckNamesRun.cmake)

    get_target_property(src_dir ${target} SOURCE_DIR)
    if(src_dir STREQUAL "${in_directory}")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${command}
            COMMENT "blasius_check_names(${target})"
            COMMAND_EXPAND_LISTS VERBATIM)
    else()
        # add_custom_command(TARGET) only reaches targets of its own directory.
        # A sibling target that depends on the library runs the same check right
        # after it is linked; in ALL only if the library is.
        get_target_property(excluded ${target} EXCLUDE_FROM_ALL)
        set(in_all ALL)
        if(excluded)
            set(in_all "")
        endif()
        add_custom_target(blasius_check_names_${target} ${in_all}
            COMMAND ${command}
            COMMENT "blasius_check_names(${target})"
            COMMAND_EXPAND_LISTS VERBATIM)
        add_dependencies(blasius_check_names_${target} ${target})
    endif()
endfunction()

function(blasius_check_names target)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "blasius_check_names: '${target}' is not a target")
    endif()
    get_target_property(imported ${target} IMPORTED)
    get_target_property(type ${target} TYPE)
    if(imported OR NOT type MATCHES "^(SHARED_LIBRARY|MODULE_LIBRARY)$")
        return()
    endif()
    get_property(done TARGET ${target} PROPERTY _BLASIUS_NAMES_CHECKED)
    if(done)
        return()
    endif()
    set_property(TARGET ${target} PROPERTY _BLASIUS_NAMES_CHECKED TRUE)
    # The arguments of a deferred call are not evaluated until it runs, when this
    # function's variables are gone: spell them into the call.
    cmake_language(EVAL CODE
        "cmake_language(DEFER CALL _blasius_names_attach [==[${target}]==] [==[${CMAKE_CURRENT_SOURCE_DIR}]==])")
endfunction()

# The automatic pass: every shared or module library in the build that links
# BLASius::blasius, once the whole tree has been configured.
function(_blasius_names_all_targets dir out)
    get_property(targets DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
    get_property(subdirs DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
    foreach(sub IN LISTS subdirs)
        _blasius_names_all_targets(${sub} more)
        list(APPEND targets ${more})
    endforeach()
    set(${out} "${targets}" PARENT_SCOPE)
endfunction()

function(_blasius_names_auto)
    if(NOT BLASIUS_CHECK_NAMES)
        return()
    endif()
    _blasius_names_all_targets("${CMAKE_SOURCE_DIR}" targets)
    foreach(t IN LISTS targets)
        get_target_property(type ${t} TYPE)
        if(NOT type MATCHES "^(SHARED_LIBRARY|MODULE_LIBRARY)$")
            continue()
        endif()
        if(t IN_LIST _BLASIUS_NAMES_MAIN OR t IN_LIST _BLASIUS_NAMES_OVERRIDE)
            continue()
        endif()
        get_property(done TARGET ${t} PROPERTY _BLASIUS_NAMES_CHECKED)
        if(done)
            continue()
        endif()
        set_property(TARGET ${t} PROPERTY _BLASIUS_NAMES_CHECKED TRUE)
        _blasius_names_attach(${t} "${CMAKE_CURRENT_SOURCE_DIR}")
    endforeach()
endfunction()

get_property(_blasius_names_hooked GLOBAL PROPERTY _BLASIUS_NAMES_AUTO_HOOKED)
if(NOT _blasius_names_hooked)
    set_property(GLOBAL PROPERTY _BLASIUS_NAMES_AUTO_HOOKED TRUE)
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _blasius_names_auto)
endif()
