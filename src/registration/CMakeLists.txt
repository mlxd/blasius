# SPDX-License-Identifier: Apache-2.0
#
# Prebuilt registration objects (static link, ADR 0003).
#
# One object per preset and width that has a static artifact on this platform,
# from the committed sources in presets/generated/registration/ (generated from
# presets/providers.toml; each is include/blasius/register_provider.h under the
# preset's word, width and Symbol mangling). For each:
#
#   blasius_static_<preset>_<width>_obj   the OBJECT library that compiles it
#   BLASius::static_<preset>_<width>      an INTERFACE target whose
#                                         INTERFACE_LINK_LIBRARIES carries the
#                                         object itself, so the object reaches
#                                         every final link, also through an
#                                         intermediate static library
#   <libdir>/blasius_static_<preset>_<width>.o   the installed object
#
# A Consumer links the target together with the provider archive linked
# whole-archive: `$<LINK_LIBRARY:WHOLE_ARCHIVE,...>` (docs/STATIC_LINKING.md).

if(WIN32)
    message(STATUS "BLASius: registration objects are not built on Windows")
    return()
endif()

# The facts file's platform id for the platform being built for (not the host:
# a cross build gets the target's objects).
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _reg_arch)
if(_reg_arch MATCHES "^(x86_64|amd64)$")
    set(_reg_arch x86_64)
elseif(_reg_arch MATCHES "^(aarch64|arm64)$")
    set(_reg_arch aarch64)
endif()
if(APPLE)
    set(_reg_os macos)
    if(_reg_arch STREQUAL "aarch64")
        set(_reg_arch arm64)
    endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_reg_os linux)
else()
    message(STATUS "BLASius: no registration objects for ${CMAKE_SYSTEM_NAME}")
    return()
endif()
set(BLASIUS_REGISTRATION_PLATFORM "${_reg_os}-${_reg_arch}" CACHE INTERNAL "facts-file platform the registration objects are built for")

function(blasius_registration_object preset width source)
    cmake_parse_arguments(PARSE_ARGV 3 arg "" "" "PLATFORMS")
    if(NOT BLASIUS_REGISTRATION_PLATFORM IN_LIST arg_PLATFORMS)
        return()
    endif()
    set(name blasius_static_${preset}_${width})
    if(APPLE)
        # Not supported on macOS yet (ADR 0003). The target's one requirement is a target that does not
        # exist, so CMake stops where a Consumer links it, and the missing name says why.
        # BLASiusConfig.cmake makes the same targets in an installed package.
        add_library(BLASius::static_${preset}_${width} INTERFACE IMPORTED GLOBAL)
        set_target_properties(BLASius::static_${preset}_${width} PROPERTIES
            INTERFACE_LINK_LIBRARIES BLASius::static_registration_is_not_supported_on_macOS)
        set_property(GLOBAL APPEND PROPERTY BLASIUS_REFUSED_REGISTRATION_TARGETS static_${preset}_${width})
        return()
    endif()
    add_library(${name}_obj OBJECT ${PROJECT_SOURCE_DIR}/presets/generated/${source})
    # The headers, and BLASIUS_STATIC under a static libblasius (not through
    # `blasius`, which depends on this object below).
    target_include_directories(${name}_obj PRIVATE ${PROJECT_SOURCE_DIR}/include ${BLASIUS_GENERATED_INCLUDE_DIRS})
    if(NOT BLASIUS_SHARED)
        target_compile_definitions(${name}_obj PRIVATE BLASIUS_STATIC)
    endif()
    set_target_properties(${name}_obj PROPERTIES
            C_STANDARD 11
            C_STANDARD_REQUIRED ON
            POSITION_INDEPENDENT_CODE ON)

    add_library(${name} INTERFACE)
    add_library(BLASius::static_${preset}_${width} ALIAS ${name})
    set_target_properties(${name} PROPERTIES EXPORT_NAME static_${preset}_${width})
    target_link_libraries(${name} INTERFACE
            "$<BUILD_INTERFACE:$<TARGET_OBJECTS:${name}_obj>>"
            "$<INSTALL_INTERFACE:$<INSTALL_PREFIX>/${CMAKE_INSTALL_LIBDIR}/${name}.o>"
            blasius)

    # Built with libblasius, so building `blasius` alone and installing (what
    # the package checks and a wheel build do) finds the object.
    add_dependencies(blasius ${name}_obj)
    if(BLASIUS_INSTALL)
        install(FILES $<TARGET_OBJECTS:${name}_obj> DESTINATION ${CMAKE_INSTALL_LIBDIR} RENAME ${name}.o
                COMPONENT BLASius_Development)
        install(TARGETS ${name} EXPORT BLASiusTargets)
    endif()
    set_property(GLOBAL APPEND PROPERTY BLASIUS_REGISTRATION_TARGETS ${name})
endfunction()

include(${PROJECT_SOURCE_DIR}/presets/generated/registration_objects.cmake)

if(APPLE)
    message(STATUS "BLASius: no registration objects, static registration is not supported on macOS yet")
    return()
endif()
get_property(_reg_targets GLOBAL PROPERTY BLASIUS_REGISTRATION_TARGETS)
list(LENGTH _reg_targets _reg_count)
message(STATUS "BLASius: ${_reg_count} registration object(s) for ${BLASIUS_REGISTRATION_PLATFORM}")
