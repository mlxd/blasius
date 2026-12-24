# SPDX-License-Identifier: Apache-2.0
#
# Linker-name shims. `-lblasius` looks for libblasius.so (ELF)
# or libblasius.tbd / libblasius.dylib (Mach-O). The CMake install provides it
# as a symlink to the versioned real file. A wheel cannot hold symlinks and
# must not hold a second real copy, so there the linker name is a text file:
#
#   ELF     libblasius.so   a GNU linker script, INPUT(libblasius.so.0.N)
#   Mach-O  libblasius.tbd  a text-based stub generated from the built dylib
#
# The same for libblasius_override. The shims are always built into
# <build>/shims/ (the build fails when one is stale); they are installed only
# with -DBLASIUS_WHEEL_LAYOUT=ON, which also names the real file libblasius.so.0.N
# and leaves out every symlink. See cmake/BLASiusShim.cmake for the formats.
#
# Included once the `blasius` and `blasius_override` targets exist.

# Install side. Called by the root CMakeLists after install(TARGETS blasius), so
# the checks below run once both real files are in place.
function(blasius_install_shims)
    if(NOT BLASIUS_INSTALL OR NOT BLASIUS_WHEEL_LAYOUT OR NOT BLASIUS_SHARED OR NOT BLASIUS_SHIM_KIND)
        return()
    endif()
    # The wheel's one real file per library is installed by install(TARGETS ...)
    # with NAMELINK_SKIP (no symlink); the shims take the linker names.
    install(FILES ${BLASIUS_SHIM_FILES} DESTINATION ${CMAKE_INSTALL_LIBDIR}
            COMPONENT BLASius_Development)
    # What matters is the installed pair: a shim left stale by building only the
    # library (not blasius_shims) must not be installed.
    # The install prefix is only known at install time.
    if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
        set(_libdir "${CMAKE_INSTALL_LIBDIR}")
    else()
        set(_libdir "\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}")
    endif()
    foreach(_t IN ITEMS blasius blasius_override)
        if(_t STREQUAL "blasius")
            set(_stem libblasius)
        else()
            set(_stem libblasius_override)
        endif()
        install(CODE "
            set(_dir \"\$ENV{DESTDIR}${_libdir}\")
            execute_process(COMMAND ${CMAKE_COMMAND} -DMODE=check -DKIND=${BLASIUS_SHIM_KIND}
                            \"-DLIB=\${_dir}/$<TARGET_SONAME_FILE_NAME:${_t}>\"
                            \"-DSHIM=\${_dir}/${_stem}.${BLASIUS_SHIM_EXT}\"
                            ${_tapi_args} -P ${BLASIUS_SHIM_SCRIPT}
                            RESULT_VARIABLE _rc)
            if(NOT _rc EQUAL 0)
                message(FATAL_ERROR \"the installed linker-name shim ${_stem}.${BLASIUS_SHIM_EXT} is stale\")
            endif()
        " COMPONENT BLASius_Development)
    endforeach()
endfunction()

set(BLASIUS_SHIM_DIR ${PROJECT_BINARY_DIR}/shims)
set(BLASIUS_SHIM_SCRIPT ${PROJECT_SOURCE_DIR}/cmake/BLASiusShim.cmake)
set(BLASIUS_SHIM_KIND "")
set(BLASIUS_SHIM_FILES "")

if(NOT BLASIUS_SHARED)
    return()
endif()

if(APPLE)
    set(BLASIUS_SHIM_KIND macho)
    set(BLASIUS_SHIM_EXT tbd)
    # TBD v4 is the widest-read form; v5 (JSON) needs a newer linker.
    set(BLASIUS_TBD_FILETYPE tbd-v4 CACHE STRING "TBD file type of the Mach-O linker-name shim (tbd-v4 or tbd-v5)")
    find_program(BLASIUS_READTAPI NAMES llvm-readtapi)
    find_program(BLASIUS_XCRUN NAMES xcrun)
    if(BLASIUS_READTAPI)
        set(_tapi_args -DTAPI_KIND=llvm -DTAPI_PROGRAM=${BLASIUS_READTAPI})
    elseif(BLASIUS_XCRUN)
        set(_tapi_args -DTAPI_KIND=apple -DTAPI_PROGRAM=${BLASIUS_XCRUN})
    else()
        set(BLASIUS_SHIM_KIND "")
    endif()
    set(_tapi_args ${_tapi_args} -DTBD_FILETYPE=${BLASIUS_TBD_FILETYPE})
elseif(CMAKE_SYSTEM_NAME MATCHES "Linux|FreeBSD|NetBSD|OpenBSD|DragonFly")
    set(BLASIUS_SHIM_KIND elf)
    set(BLASIUS_SHIM_EXT so)
    set(_tapi_args "")
endif()

if(NOT BLASIUS_SHIM_KIND)
    if(BLASIUS_WHEEL_LAYOUT)
        message(FATAL_ERROR "BLASiusShims: BLASIUS_WHEEL_LAYOUT needs linker-name shims, which need "
                "llvm-readtapi or xcrun on Mach-O, and are not available on ${CMAKE_SYSTEM_NAME}")
    endif()
    message(STATUS "BLASiusShims: no linker-name shims on this platform")
    return()
endif()

# blasius_linker_shim(<shared-target> <file-stem>): <build>/shims/<stem>.<ext>,
# regenerated and checked whenever the library is rebuilt.
function(blasius_linker_shim target stem)
    set(shim ${BLASIUS_SHIM_DIR}/${stem}.${BLASIUS_SHIM_EXT})
    set(common -DKIND=${BLASIUS_SHIM_KIND} "-DLIB=$<TARGET_SONAME_FILE:${target}>"
               -DSHIM=${shim} ${_tapi_args} -P ${BLASIUS_SHIM_SCRIPT})
    add_custom_command(OUTPUT ${shim}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${BLASIUS_SHIM_DIR}
            COMMAND ${CMAKE_COMMAND} -DMODE=generate ${common}
            DEPENDS ${target} ${BLASIUS_SHIM_SCRIPT}
            COMMENT "Generating the linker-name shim ${stem}.${BLASIUS_SHIM_EXT}"
            VERBATIM)
    set(BLASIUS_SHIM_FILES ${BLASIUS_SHIM_FILES} ${shim} PARENT_SCOPE)
endfunction()

blasius_linker_shim(blasius libblasius)
blasius_linker_shim(blasius_override libblasius_override)
add_custom_target(blasius_shims ALL DEPENDS ${BLASIUS_SHIM_FILES})
