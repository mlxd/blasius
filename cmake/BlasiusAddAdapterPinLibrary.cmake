# SPDX-License-Identifier: Apache-2.0
#
# blasius_add_adapter_pin_library(<target> [STATIC]): build a pin library from the sources an installed
# BLASius ships (ADR 0005). It is part of the CMake package: `find_package(BLASius)`
# provides it, from a CMake install and, through blasius.get_cmake_dir(), from a wheel.
#
# What a pin library is: one more slot of pinned Adapter entries, for both Surfaces (CBLAS and LAPACKE)
# and both index widths, added to a libblasius that is already built (the compiled-in ones come from
# BLASIUS_ADAPTER_PIN_SLOTS). It is compiled from the same per-slot source as those. Two forms:
#
#   blasius_add_adapter_pin_library(pins)
#       A shared (MODULE) library, lib<pins>.so. Name it in the `adapter_pin_libs` field
#       (BLASIUS_ADAPTER_PIN_LIBS, blasius.toml, blasius_set_adapter_pin_libs): libblasius dlopens it
#       when a lookup needs a slot. It links nothing and needs no link against libblasius.
#
#   blasius_add_adapter_pin_library(pins STATIC)
#       A static archive for a program that links a static libblasius.a. <target> is an interface target:
#       linking it adds the archive (lib<target>.a) whole, so
#       its one descriptor reaches the program's linker section (a plain archive member that nothing
#       refers to would be left out: ADR 0003), and libblasius registers it at the
#       first lookup that needs a slot. There is no configuration, no dlopen and no constructor. A
#       shared libblasius never sees a program's sections, so a STATIC pin archive is for a static
#       libblasius; link at most one per program.
#
# Either way the pin code is accepted only from the exact same build of BLASius: the target compiles in
# the package's version and the hash of the generated tables it was installed with (BlasiusPinTableHash.cmake),
# and libblasius skips, with one Warning, a pin library or archive that reports another.
#
# The sources are installed under the BLASius_Development component, in share/blasius/pin_library, when
# BLASIUS_FORTRAN_ADAPTERS is on: the per-slot source, the private headers it includes, the template
# of the header that states the build (pin_library_build.hpp.in, configured here per target), the
# two generated tables (cblas_functions.inc as well as lapacke_functions.inc, since one slot holds both),
# and the generated dense routine enumeration and signatures (generated/dense_routines.hpp and
# generated/dense_signatures.hpp).
#
# The project must have CXX enabled (project(... LANGUAGES C CXX)): the per-slot source is C++20.
#
# The static route has no Mach-O form (a `__DATA,blasius_pins` section) yet: STATIC is an error on macOS.

include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/BlasiusPinTableHash.cmake")

# BLASIUS_PIN_SOURCE_DIR is set by BLASiusConfig.cmake, relative to the package's own prefix.
function(blasius_add_adapter_pin_library target)
    cmake_parse_arguments(PARSE_ARGV 1 PIN "STATIC" "" "")
    if(PIN_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "blasius_add_adapter_pin_library: unknown arguments '${PIN_UNPARSED_ARGUMENTS}' (usage: <target> [STATIC])")
    endif()
    if(PIN_STATIC AND APPLE)
        message(FATAL_ERROR "blasius_add_adapter_pin_library: a STATIC pin archive is not supported on macOS yet; "
                "leave out STATIC for a shared pin library")
    endif()
    if(NOT TARGET BLASius::blasius)
        message(FATAL_ERROR "blasius_add_adapter_pin_library: call find_package(BLASius) first")
    endif()
    set(_src ${BLASIUS_PIN_SOURCE_DIR}/pin_library.cpp)
    if(NOT EXISTS ${_src})
        message(FATAL_ERROR "blasius_add_adapter_pin_library: the pin library sources are not installed at "
                "${BLASIUS_PIN_SOURCE_DIR}. They come with the BLASius_Development install component of a BLASius "
                "built with BLASIUS_FORTRAN_ADAPTERS=ON (the default).")
    endif()

    # The installed include directory that holds blasius/*.h and the two generated tables.
    get_target_property(_dirs BLASius::blasius INTERFACE_INCLUDE_DIRECTORIES)
    set(_include "")
    foreach(_dir IN LISTS _dirs)
        if(EXISTS ${_dir}/blasius/cblas_functions.inc)
            set(_include ${_dir})
            break()
        endif()
    endforeach()
    if(NOT _include)
        message(FATAL_ERROR "blasius_add_adapter_pin_library: BLASius's include directory has no blasius/cblas_functions.inc")
    endif()
    blasius_pin_table_hash(_hash INCLUDE_DIR ${_include}/blasius SIGNATURES ${BLASIUS_PIN_SOURCE_DIR}/generated/dense_signatures.hpp)

    # The per-slot source is C++20. enable_language() inside a function would not reach the caller's
    # compiler variables, so the project enables CXX itself.
    get_property(_langs GLOBAL PROPERTY ENABLED_LANGUAGES)
    if(NOT "CXX" IN_LIST _langs)
        message(FATAL_ERROR "blasius_add_adapter_pin_library: the pin library is C++20; enable CXX in your project, "
                "e.g. project(<name> LANGUAGES C CXX), before calling it")
    endif()

    # The library that is compiled: <target> itself (shared), or <target>_archive (static) behind it.
    set(_lib ${target})
    if(PIN_STATIC)
        set(_lib ${target}_archive)
        add_library(${_lib} STATIC ${_src})
        set_target_properties(${_lib} PROPERTIES OUTPUT_NAME ${target})
        target_compile_definitions(${_lib} PRIVATE BLASIUS_PIN_STATIC)
        # <target> is what a program links: an INTERFACE target that links the archive whole-archive
        # (ADR 0003: a linker takes only the members something refers to, and the descriptor has no
        # referrer). A target cannot carry its own LINK_LIBRARY wrapper, hence the second target.
        add_library(${target} INTERFACE)
        target_link_libraries(${target} INTERFACE "$<LINK_LIBRARY:WHOLE_ARCHIVE,${_lib}>")
    else()
        add_library(${target} MODULE ${_src})
    endif()
    target_compile_features(${_lib} PRIVATE cxx_std_20)
    set_target_properties(${_lib} PROPERTIES
        POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    # The build the library reports: its own copy of pin_library_build.hpp, configured from the
    # installed template with the package's version and the hash of the tables it compiles.
    set(PIN_VERSION ${BLASIUS_VERSION_FULL})
    set(PIN_HASH ${_hash})
    set(_generated ${CMAKE_CURRENT_BINARY_DIR}/${target}_pin_build)
    configure_file(${BLASIUS_PIN_SOURCE_DIR}/pin_library_build.hpp.in ${_generated}/pin_library_build.hpp @ONLY)
    target_include_directories(${_lib} PRIVATE ${_generated} ${BLASIUS_PIN_SOURCE_DIR} ${_include})
endfunction()
