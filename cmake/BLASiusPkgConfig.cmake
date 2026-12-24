# SPDX-License-Identifier: Apache-2.0
#
# blasius_install_pkgconfig()
#
# pkg-config files for an installed BLASius, so that build systems other than
# CMake find it: meson's dependency('blasius'), autotools' PKG_CHECK_MODULES,
# or `cc $(pkg-config --cflags --libs blasius)` in a plain Makefile. One file
# per target a Consumer links, in <libdir>/pkgconfig/, component
# BLASius_Development:
#
#   blasius.pc           BLASius::blasius   -lblasius
#   blasius-compat.pc    BLASius::compat    -lblasius_compat,   Requires: blasius
#   blasius-compat64.pc  BLASius::compat64  -lblasius_compat64, Requires: blasius
#   blasius-fortran.pc    BLASius::fortran    -lblasius_fortran,   Requires: blasius
#   blasius-fortran64.pc  BLASius::fortran64  -lblasius_fortran64, Requires: blasius
#                         (where libblasius has the Fortran names, like the targets)
#   blasius-override.pc  BLASius::override  -lblasius_override, Requires: blasius
#                        (shared libblasius only, like the target)
#
# The files are relocatable: `prefix` is ${pcfiledir} plus the climb from
# <libdir>/pkgconfig back to the prefix, so a moved prefix, a DESTDIR staging
# and the wheel's site-packages/blasius all work without a rewrite. An absolute
# CMAKE_INSTALL_LIBDIR or CMAKE_INSTALL_INCLUDEDIR cannot be expressed that way;
# such a directory is written as given.
#
# blasius.pc also names the directory of the Fortran modules' source, `fortrandir`.
#
# A static libblasius (BLASIUS_SHARED=OFF) also states what its archive needs
# on a static link: BLASIUS_STATIC in Cflags (as the CMake target's interface
# definition does), and in Libs.private the libraries the target carries to the
# final link (dl, threads, the embedded Shipped baseline's libm and Fortran or
# OpenMP runtime, the C++ runtime a C link would miss) and --exclude-libs, so a
# shared object that links the archive re-exports none of it. None of these has
# a .pc file of its own, so Requires.private stays empty.
#
# Call it from the top-level CMakeLists.txt, after the compat and override
# targets exist, inside the BLASIUS_INSTALL block. BLASIUS_CXX_RUNTIME holds the C++ runtime's
# libraries.
include_guard(GLOBAL)

# The pkg-config spelling of a CMake link item, appended to the list named by
# out_var: a bare library name becomes -l<name>, a path or a flag stays as it
# is, Threads::Threads becomes the threads flag (nothing on a C library that
# has threads built in). The compiler drivers' own runtime names (c, gcc,
# gcc_s and the *_asneeded forms CMake records) are left out: every link has them.
function(_blasius_pkgconfig_link_items out_var)
    set(_flags ${${out_var}})
    foreach(_item IN LISTS ARGN)
        if(_item STREQUAL "Threads::Threads")
            if(CMAKE_THREAD_LIBS_INIT)
                list(APPEND _flags ${CMAKE_THREAD_LIBS_INIT})
            endif()
        elseif(TARGET ${_item})
            message(WARNING "blasius.pc: the link item ${_item} is a target with no pkg-config spelling; "
                    "it is left out of Libs.private")
        elseif(_item MATCHES "^-" OR IS_ABSOLUTE "${_item}")
            list(APPEND _flags "${_item}")
        elseif(_item MATCHES "_asneeded$" OR _item MATCHES "^(c|gcc|gcc_s)$")
            continue()
        else()
            list(APPEND _flags "-l${_item}")
        endif()
    endforeach()
    set(${out_var} ${_flags} PARENT_SCOPE)
endfunction()

# The value of a .pc directory variable: ${prefix}/<dir>, or <dir> when absolute.
function(_blasius_pkgconfig_dir out_var dir)
    if(IS_ABSOLUTE "${dir}")
        set(${out_var} "${dir}" PARENT_SCOPE)
    else()
        set(${out_var} "\${prefix}/${dir}" PARENT_SCOPE)
    endif()
endfunction()

function(blasius_install_pkgconfig)
    set(_pc_dest ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
    set(_out ${PROJECT_BINARY_DIR}/pkgconfig)

    # prefix: the climb from <libdir>/pkgconfig back up to the install prefix.
    if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
        set(PC_PREFIX "${CMAKE_INSTALL_PREFIX}")
    else()
        cmake_path(RELATIVE_PATH CMAKE_INSTALL_PREFIX BASE_DIRECTORY "${CMAKE_INSTALL_PREFIX}/${_pc_dest}"
                   OUTPUT_VARIABLE _climb)
        string(REGEX REPLACE "/$" "" _climb "${_climb}")
        set(PC_PREFIX "\${pcfiledir}/${_climb}")
    endif()
    _blasius_pkgconfig_dir(PC_LIBDIR "${CMAKE_INSTALL_LIBDIR}")
    _blasius_pkgconfig_dir(PC_INCLUDEDIR "${CMAKE_INSTALL_INCLUDEDIR}")
    _blasius_pkgconfig_dir(PC_FORTRANDIR "${BLASIUS_FORTRAN_DIR}")

    # What a static archive brings to the final link (see the header).
    set(PC_CFLAGS_EXTRA "")
    set(PC_LIBS_PRIVATE_LINE "")
    if(NOT BLASIUS_SHARED)
        set(PC_CFLAGS_EXTRA " -DBLASIUS_STATIC")
        set(_private "")
        get_property(_extra GLOBAL PROPERTY BLASIUS_EXTRA_LINK_LIBRARIES)
        _blasius_pkgconfig_link_items(_private ${CMAKE_DL_LIBS} ${BLASIUS_THREADS_LINK_ITEM} ${_extra}
                                      ${BLASIUS_CXX_RUNTIME})
        list(REMOVE_DUPLICATES _private)
        if(CMAKE_SYSTEM_NAME MATCHES "Linux|FreeBSD|NetBSD|OpenBSD")
            list(APPEND _private "-Wl,--exclude-libs,${CMAKE_STATIC_LIBRARY_PREFIX}blasius${CMAKE_STATIC_LIBRARY_SUFFIX}")
        endif()
        if(_private)
            list(JOIN _private " " _private)
            set(PC_LIBS_PRIVATE_LINE "Libs.private: ${_private}")
        endif()
    endif()

    set(_files ${_out}/blasius.pc)
    configure_file(${PROJECT_SOURCE_DIR}/cmake/blasius.pc.in ${_files} @ONLY)

    # The standard-name libraries: the same layout, their own library, and
    # Requires the exact libblasius they were built with.
    set(_names compat compat64)
    if(TARGET blasius_override)
        list(APPEND _names override)
    endif()
    set(_desc_compat "standard CBLAS/LAPACKE names (LP64), settled at static link time and routed through dispatch")
    set(_desc_compat64 "standard CBLAS/LAPACKE names with 64-bit integers (ILP64), settled at static link time")
    if(TARGET blasius_fortran)
        list(APPEND _names fortran fortran64)
    endif()
    set(_desc_fortran "plain Fortran BLAS and LAPACK names (LP64), settled at static link time and routed through dispatch")
    set(_desc_fortran64 "plain Fortran BLAS and LAPACK names with 64-bit integers (ILP64), settled at static link time")
    set(_desc_override "shared weak forwarders for the standard CBLAS/LAPACKE names, overridable by a provider")
    foreach(_name IN LISTS _names)
        set(PC_NAME blasius-${_name})
        set(PC_TARGET BLASius::${_name})
        set(PC_LIBRARY blasius_${_name})
        set(PC_DESCRIPTION "${_desc_${_name}}")
        configure_file(${PROJECT_SOURCE_DIR}/cmake/blasius-names.pc.in ${_out}/blasius-${_name}.pc @ONLY)
        list(APPEND _files ${_out}/blasius-${_name}.pc)
    endforeach()

    install(FILES ${_files} DESTINATION ${_pc_dest} COMPONENT BLASius_Development)
endfunction()
