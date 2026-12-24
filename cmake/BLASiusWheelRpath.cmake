# SPDX-License-Identifier: Apache-2.0
#
# blasius_wheel_rpath(<target> INSTALL_DIR <dir>)
#
# For a Consumer that ships in its own wheel and links the `blasius` wheel's
# libblasius (ADR 0005). <dir> is where <target> lands, relative to
# site-packages (for example `mypkg` or `mypkg/_core`). The `blasius` wheel puts
# libblasius in site-packages/blasius/lib, so the rpath is that directory
# relative to the target:
#
#   ELF     $ORIGIN/<../ per level of <dir>>blasius/lib
#   Mach-O  @loader_path/<../ per level of <dir>>blasius/lib
#
# The rpath is appended to the target's INSTALL_RPATH; the build-tree rpath is
# left alone. Configure fails when <dir> is absolute or climbs out of
# site-packages (auditwheel drops an rpath that leaves the wheel root, and only
# says so at debug level). The repair tools must still leave libblasius out
# (`auditwheel repair --exclude libblasius.so.0.N`, delocate `--exclude
# libblasius`); that is a documented requirement, not done here.
#
# Shipped in the BLASius CMake package (lib/cmake/BLASius/) and included by
# BLASiusConfig.cmake.

include_guard(GLOBAL)

# _blasius_wheel_rpath_compute(<out-var> <install-dir> <ELF|MACHO>)
# The rpath for a binary at <install-dir> under site-packages, or FATAL_ERROR.
function(_blasius_wheel_rpath_compute out install_dir format)
    if(format STREQUAL "ELF")
        set(origin "$ORIGIN")
    elseif(format STREQUAL "MACHO")
        set(origin "@loader_path")
    else()
        message(FATAL_ERROR "blasius_wheel_rpath: unknown binary format '${format}' (ELF or MACHO)")
    endif()
    string(REPLACE "\\" "/" dir "${install_dir}")
    if(dir MATCHES "^/" OR dir MATCHES "^[A-Za-z]:")
        message(FATAL_ERROR "blasius_wheel_rpath: INSTALL_DIR '${install_dir}' is absolute; "
                "give the target's directory relative to site-packages")
    endif()
    # Walk the components; the depth below site-packages must never go negative.
    string(REPLACE "/" ";" parts "${dir}")
    set(depth 0)
    foreach(part IN LISTS parts)
        if(part STREQUAL "" OR part STREQUAL ".")
            continue()
        elseif(part STREQUAL "..")
            math(EXPR depth "${depth} - 1")
            if(depth LESS 0)
                message(FATAL_ERROR "blasius_wheel_rpath: INSTALL_DIR '${install_dir}' climbs out of "
                        "site-packages; the rpath to blasius/lib would escape the wheel root")
            endif()
        else()
            math(EXPR depth "${depth} + 1")
        endif()
    endforeach()
    set(rpath "${origin}")
    if(depth GREATER 0)
        foreach(_ RANGE 1 ${depth})
            string(APPEND rpath "/..")
        endforeach()
    endif()
    string(APPEND rpath "/blasius/lib")
    set(${out} "${rpath}" PARENT_SCOPE)
endfunction()

function(blasius_wheel_rpath target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "INSTALL_DIR" "")
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "blasius_wheel_rpath: unexpected arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT DEFINED ARG_INSTALL_DIR)
        message(FATAL_ERROR "blasius_wheel_rpath(${target}): INSTALL_DIR <path relative to site-packages> is required")
    endif()
    if(NOT TARGET ${target})
        message(FATAL_ERROR "blasius_wheel_rpath: '${target}' is not a target")
    endif()
    get_target_property(type ${target} TYPE)
    if(NOT type MATCHES "^(SHARED_LIBRARY|MODULE_LIBRARY|EXECUTABLE)$")
        message(FATAL_ERROR "blasius_wheel_rpath: '${target}' is a ${type}; it needs a shared library, module or executable")
    endif()
    if(APPLE)
        set(format MACHO)
    else()
        set(format ELF)
    endif()
    _blasius_wheel_rpath_compute(rpath "${ARG_INSTALL_DIR}" ${format})
    set_property(TARGET ${target} APPEND PROPERTY INSTALL_RPATH "${rpath}")
endfunction()
