# SPDX-License-Identifier: Apache-2.0
#
# Out-of-tree Consumers of an installed BLASius that bind standard names in each
# of the ways ADR 0002 offers. Driven by tests/names_check.cmake, which builds
# and runs them; it knows nothing about the BLASius source tree except where
# the stock headers are.
#
#   REF_HEADERS  directory holding the unmodified netlib cblas.h
#   SUB_BARE     add a shared library that references standard names and links
#                only BLASius::blasius, in a subdirectory
#   CONFLICT     add a target that links compat and compat64 (configure must fail)
#   CONFLICT_FORTRAN  add one that links fortran and compat64 (configure must fail)
cmake_minimum_required(VERSION 3.24)
project(blasius_names LANGUAGES C)

set(REF_HEADERS "" CACHE PATH "directory holding the stock cblas.h")
option(SUB_BARE "add a bare shared library in a subdirectory" OFF)
option(CONFLICT "link compat and compat64 into one target" OFF)
option(CONFLICT_FORTRAN "link fortran and compat64 into one target" OFF)

find_package(BLASius 0.2 REQUIRED)

set(NAMES_SRC ${CMAKE_CURRENT_SOURCE_DIR})

# A stock-header translation unit and the helper that calls it.
add_library(stock_obj OBJECT stock_lib.c)
target_include_directories(stock_obj PRIVATE ${REF_HEADERS})
set_target_properties(stock_obj PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Strong providers of cblas_ddot.
add_library(fakeprov STATIC fakeprov.c)
set_target_properties(fakeprov PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(fakepreload SHARED fakeprov.c)

## compat: the default route for stock-header objects
add_executable(app_compat main.c $<TARGET_OBJECTS:stock_obj>)
target_link_libraries(app_compat PRIVATE BLASius::compat BLASius::blasius)

# A strong provider archive BEFORE compat: it wins at zero cost, compat loses.
add_executable(app_bypass main.c $<TARGET_OBJECTS:stock_obj>)
target_link_libraries(app_bypass PRIVATE fakeprov BLASius::compat BLASius::blasius)
# The other order: compat extracts its member first, so the archive is never needed.
add_executable(app_compat_first main.c $<TARGET_OBJECTS:stock_obj>)
target_link_libraries(app_compat_first PRIVATE BLASius::compat fakeprov BLASius::blasius)

## compat64: unsuffixed names with 64-bit integers
add_executable(app_ilp64 ilp64_main.c)
target_link_libraries(app_ilp64 PRIVATE BLASius::compat64 BLASius::blasius)

## fortran, fortran64: the plain Fortran names, where libblasius has them
if(TARGET BLASius::fortran)
    # One program per name and width: app_fortran calls ddot_, app_fortran_64 the
    # suffixed ddot_64_, and app_fortran64 ddot_ with 64-bit integers.
    add_library(fakefortran STATIC fakefortran.c)
    foreach(_app IN ITEMS "app_fortran ddot_ fortran" "app_fortran_64 ddot_64_ fortran FORTRAN_ILP64"
                          "app_fortran64 ddot_ fortran64 FORTRAN_ILP64")
        separate_arguments(_app)
        list(POP_FRONT _app _exe _symbol _lib)
        add_executable(${_exe} fortran_main.c)
        target_compile_definitions(${_exe} PRIVATE DDOT=${_symbol} ${_app})
        target_link_libraries(${_exe} PRIVATE BLASius::${_lib})
    endforeach()
    # A strong provider archive before it wins, as for compat.
    add_executable(app_fortran_bypass fortran_main.c)
    target_compile_definitions(app_fortran_bypass PRIVATE DDOT=ddot_)
    target_link_libraries(app_fortran_bypass PRIVATE fakefortran BLASius::fortran)
    if(CONFLICT_FORTRAN)
        add_executable(app_conflict_fortran fortran_main.c)
        target_compile_definitions(app_conflict_fortran PRIVATE DDOT=ddot_)
        target_link_libraries(app_conflict_fortran PRIVATE BLASius::fortran BLASius::compat64)
    endif()
endif()

## override: dynamic references the loader may bind elsewhere
add_executable(app_override main.c $<TARGET_OBJECTS:stock_obj>)
target_link_libraries(app_override PRIVATE BLASius::override BLASius::blasius)
if(NOT APPLE)
    # What Debian's and Ubuntu's compilers do by default: this program names only
    # the override library, which has to find libblasius itself.
    add_executable(app_override_as_needed main.c $<TARGET_OBJECTS:stock_obj>)
    target_link_libraries(app_override_as_needed PRIVATE BLASius::override BLASius::blasius)
    target_link_options(app_override_as_needed PRIVATE LINKER:--as-needed)
endif()

## redirect.h and blasius-redirect.syms: prefixed names, BLASius::blasius only
add_library(stock_redirect_obj OBJECT stock_lib.c)
target_include_directories(stock_redirect_obj PRIVATE ${REF_HEADERS})
target_compile_options(stock_redirect_obj PRIVATE -include blasius/redirect.h)
set_target_properties(stock_redirect_obj PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(stock_redirect_obj PRIVATE BLASius::blasius)  # for the include directory
add_executable(app_redirect main.c $<TARGET_OBJECTS:stock_redirect_obj>)
target_link_libraries(app_redirect PRIVATE BLASius::blasius)

# The compiled stock object, rewritten without recompiling. ELF only: the map
# names the C symbols, without the underscore Mach-O puts before them.
if(NOT APPLE)
    set(syms_object ${CMAKE_CURRENT_BINARY_DIR}/stock_syms.o)
    add_custom_command(OUTPUT ${syms_object}
        COMMAND ${CMAKE_OBJCOPY} --redefine-syms=${BLASIUS_REDIRECT_SYMS}
                $<TARGET_OBJECTS:stock_obj> ${syms_object}
        DEPENDS stock_obj ${BLASIUS_REDIRECT_SYMS}
        COMMAND_EXPAND_LISTS VERBATIM)
    set_source_files_properties(${syms_object} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    add_executable(app_syms main.c ${syms_object})
    set_target_properties(app_syms PROPERTIES LINKER_LANGUAGE C)
    target_link_libraries(app_syms PRIVATE BLASius::blasius)
endif()

## blasius_check_names: shared objects that reference cblas_ddot
# Apple's linker rejects a library with an undefined name before the check sees
# it, unless the link asks for lookup at load time, as Python extensions do.
set(_undefined_ok "")
if(APPLE)
    set(_undefined_ok "LINKER:-undefined,dynamic_lookup")
endif()
# Passing: compat settles the name, override supplies it at load time, redirect
# and the rewritten object never referenced it, and an opt-out is honoured.
add_library(lib_compat SHARED $<TARGET_OBJECTS:stock_obj>)
target_link_libraries(lib_compat PRIVATE BLASius::compat BLASius::blasius)
add_library(lib_override SHARED $<TARGET_OBJECTS:stock_obj>)
target_link_libraries(lib_override PRIVATE BLASius::override BLASius::blasius)
add_library(lib_redirect SHARED $<TARGET_OBJECTS:stock_redirect_obj>)
target_link_libraries(lib_redirect PRIVATE BLASius::blasius)
if(NOT APPLE)
    add_library(lib_syms SHARED ${syms_object})
    set_target_properties(lib_syms PROPERTIES LINKER_LANGUAGE C)
    target_link_libraries(lib_syms PRIVATE BLASius::blasius)
endif()
add_library(lib_optout SHARED $<TARGET_OBJECTS:stock_obj>)
target_link_libraries(lib_optout PRIVATE BLASius::blasius)
target_link_options(lib_optout PRIVATE ${_undefined_ok})
set_property(TARGET lib_optout PROPERTY BLASIUS_CHECK_NAMES OFF)

# compat next to a static provider archive: links, and warns.
add_library(lib_bypass SHARED $<TARGET_OBJECTS:stock_obj>)
target_link_libraries(lib_bypass PRIVATE fakeprov BLASius::compat BLASius::blasius)

# Failing: references cblas_ddot, links only BLASius::blasius. Not in ALL; the
# driver builds it on purpose and expects the check to stop the build.
add_library(lib_bare SHARED EXCLUDE_FROM_ALL $<TARGET_OBJECTS:stock_obj>)
target_link_libraries(lib_bare PRIVATE BLASius::blasius)
target_link_options(lib_bare PRIVATE ${_undefined_ok})
# The same, with the check called by hand (and a second call is harmless).
add_library(lib_bare_explicit SHARED EXCLUDE_FROM_ALL $<TARGET_OBJECTS:stock_obj>)
target_link_libraries(lib_bare_explicit PRIVATE BLASius::blasius)
target_link_options(lib_bare_explicit PRIVATE ${_undefined_ok})
blasius_check_names(lib_bare_explicit)
blasius_check_names(lib_bare_explicit)

add_subdirectory(sub)

if(CONFLICT)
    add_executable(app_conflict main.c $<TARGET_OBJECTS:stock_obj>)
    target_link_libraries(app_conflict PRIVATE BLASius::compat BLASius::compat64)
endif()
