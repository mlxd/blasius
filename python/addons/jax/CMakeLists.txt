# SPDX-License-Identifier: Apache-2.0
#
# libblasius_jax.so of the `blasius-jax` package: JAX's own CPU LAPACK handlers
# (jaxlib/cpu/lapack_kernels.cc, unchanged), with the LAPACK of BLASius below them.
# JAX compiles those sources against a LAPACK of its choice, which it calls by
# name (dpotrf_64_). libblasius_fortran64.a has these names.
#
# Built by scikit-build-core (pyproject.toml), against the installed `blasius`
# package. What it downloads is pinned with a SHA-256 in ext/*.pin:
#
#   jax.pin     the handlers, from the newest jaxlib that is tested
#   xla.pin     the FFI headers they include, from an older jaxlib on purpose
#   abseil.pin  the library they use, linked in statically
#
# BLASIUS_JAX_DOWNLOADS is the folder for these files. A file that is there
# already, and is the right one, is not downloaded again.
cmake_minimum_required(VERSION 3.28) # EXCLUDE_FROM_ALL below
project(blasius_jax LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "blasius-jax needs Linux: blasius.dropin has no drop-in libraries elsewhere")
endif()
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

set(BLASIUS_JAX_DOWNLOADS "${CMAKE_BINARY_DIR}/downloads" CACHE PATH
    "Folder for the pinned downloads; files that are there already are used")

# read_pin(<name>): url and sha256 of ext/<name>.pin, as <name>_url and <name>_sha256.
function(read_pin name)
    set(pin ${CMAKE_CURRENT_SOURCE_DIR}/ext/${name}.pin)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${pin})
    file(STRINGS ${pin} lines REGEX "^(url|sha256)=")
    foreach(line IN LISTS lines)
        string(REGEX MATCH "^([a-z0-9]+)=(.+)$" _ "${line}")
        set(${name}_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}" PARENT_SCOPE)
    endforeach()
endfunction()

# fetch(<url> <sha256> <file>): <file> is there afterwards, and is the pinned one.
function(fetch url sha256 file)
    if(EXISTS "${file}")
        file(SHA256 "${file}" found)
        if(found STREQUAL sha256)
            return()
        endif()
    endif()
    file(DOWNLOAD "${url}" "${file}.part" STATUS status)
    list(GET status 0 code)
    list(GET status 1 text)
    if(code EQUAL 0)
        file(SHA256 "${file}.part" found)
        if(found STREQUAL sha256)
            file(RENAME "${file}.part" "${file}")
            return()
        endif()
        set(text "Its SHA-256 is ${found}, but it should be ${sha256}.")
    endif()
    file(REMOVE "${file}.part")
    message(FATAL_ERROR "Can't download ${url}\n  ${text}\nTo build offline, put this file at\n  ${file}\n"
            "-DBLASIUS_JAX_DOWNLOADS=<folder> names another folder.")
endfunction()

# The files of a pin with `file` lines, each at its own path in BLASIUS_JAX_DOWNLOADS/<name>.
foreach(name IN ITEMS jax xla)
    read_pin(${name})
    file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/ext/${name}.pin lines REGEX "^file=")
    foreach(line IN LISTS lines)
        string(REGEX MATCH "^file=([0-9a-f]+) (.+)$" _ "${line}")
        fetch("${${name}_url}/${CMAKE_MATCH_2}" ${CMAKE_MATCH_1} "${BLASIUS_JAX_DOWNLOADS}/${name}/${CMAKE_MATCH_2}")
    endforeach()
endforeach()

read_pin(abseil)
cmake_path(GET abseil_url FILENAME archive)
fetch(${abseil_url} ${abseil_sha256} "${BLASIUS_JAX_DOWNLOADS}/${archive}")

# Static, whatever the environment says, and only the parts that are used.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_TESTING OFF)
set(ABSL_PROPAGATE_CXX_STD ON)
set(ABSL_ENABLE_INSTALL OFF)
include(FetchContent)
FetchContent_Declare(blasius_jax_abseil URL "${BLASIUS_JAX_DOWNLOADS}/${archive}"
                     URL_HASH SHA256=${abseil_sha256} DOWNLOAD_EXTRACT_TIMESTAMP ON EXCLUDE_FROM_ALL SYSTEM)
FetchContent_MakeAvailable(blasius_jax_abseil)

find_package(BLASius CONFIG REQUIRED)

set(jax ${BLASIUS_JAX_DOWNLOADS}/jax)
add_library(blasius_jax MODULE ${jax}/jaxlib/cpu/lapack_kernels.cc ${jax}/jaxlib/cpu/lapack_kernels_using_lapack.cc)
# 64-bit integers, as jaxlib's own build has: the names end in _64_.
target_compile_definitions(blasius_jax PRIVATE JAX_LAPACK_ILP64)
# JAX's sources mark nothing for export, so the handlers must not be hidden: exports.map does that.
set_target_properties(blasius_jax PROPERTIES CXX_VISIBILITY_PRESET default)
# src/ first: its thread_pool.h takes the place of JAX's.
target_include_directories(blasius_jax PRIVATE src)
target_include_directories(blasius_jax SYSTEM PRIVATE ${jax} ${BLASIUS_JAX_DOWNLOADS}/xla)
target_link_libraries(blasius_jax PRIVATE BLASius::fortran64 absl::algorithm_container absl::core_headers
                      absl::dynamic_annotations absl::function_ref absl::span absl::status absl::statusor
                      absl::str_format)
target_link_options(blasius_jax PRIVATE LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/exports.map
                    LINKER:--exclude-libs,ALL LINKER:--gc-sections LINKER:--no-undefined LINKER:--strip-debug)
set_property(TARGET blasius_jax APPEND PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/exports.map)
blasius_wheel_rpath(blasius_jax INSTALL_DIR _blasius_jax)
install(TARGETS blasius_jax LIBRARY DESTINATION .)
