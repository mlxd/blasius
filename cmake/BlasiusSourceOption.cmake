# SPDX-License-Identifier: Apache-2.0
#
# The options that hand a build the source archives it would otherwise download
# (docs/BUILDING.md, "Building offline"): BLASIUS_LAPACK_SRC and BLASIUS_OPENBLAS_SRC.
#
#   blasius_source_option(<option> LABEL <name> DEP <dependency> PIN <file>
#                         CONTAINS <directory>...)
#
# Declares <option>, a cache PATH that is empty (download), an unpacked source
# folder, or the archive the pin file names. An archive is checked against the
# pin's SHA-256 and unpacked once under the build directory; a folder must hold
# every CONTAINS directory. The result reaches FetchContent, which does the
# downloading, as its own override FETCHCONTENT_SOURCE_DIR_<DEPENDENCY> in the
# caller's scope. When a download is coming, one status line says how to avoid it.
include(FetchContent)

function(blasius_source_option option)
    cmake_parse_arguments(PARSE_ARGV 1 S "" "LABEL;DEP;PIN" "CONTAINS")
    file(STRINGS "${S_PIN}" pin REGEX "^[a-z0-9]+=")
    foreach(line IN LISTS pin)
        string(REGEX MATCH "^([a-z0-9]+)=(.*)$" _ "${line}")
        set(pin_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
    endforeach()
    string(REGEX REPLACE "^v" "" version "${pin_version}")
    list(TRANSFORM S_CONTAINS APPEND "/" OUTPUT_VARIABLE contains)
    list(JOIN contains " and " contains)
    string(TOUPPER "${S_DEP}" dep)
    set(override FETCHCONTENT_SOURCE_DIR_${dep})

    set(${option} "" CACHE PATH "${S_LABEL} ${version}: an unpacked source folder or the .tar.gz (empty: download it)")
    # FetchContent caches the value it first sees. With an entry already there,
    # the variable set below only shadows it, so clearing <option> later works.
    set(${override} "" CACHE PATH "CMake's own override for ${S_LABEL}; use ${option}")

    if("${${option}}" STREQUAL "")
        if("${${override}}" STREQUAL "")
            list(GET S_CONTAINS 0 marker)
            if(NOT IS_DIRECTORY "${FETCHCONTENT_BASE_DIR}/${S_DEP}-src/${marker}")
                message(STATUS "Downloading ${S_LABEL} ${version} "
                        "(offline? pass -D${option}=<folder or .tar.gz>)")
            endif()
        endif()
        return()
    endif()

    # A cache PATH given on the command line is absolute already.
    set(path "${${option}}")
    cmake_path(ABSOLUTE_PATH path BASE_DIRECTORY "${CMAKE_SOURCE_DIR}" NORMALIZE)
    set(expected "It takes ${S_LABEL} ${version}: either the archive from\n  ${pin_url}\n"
                 "or the folder you unpacked it into, the one that holds ${contains}.")
    if(NOT EXISTS "${path}")
        message(FATAL_ERROR "${option}: there is nothing at\n  ${path}\n" ${expected})
    endif()

    if(NOT IS_DIRECTORY "${path}")
        file(SHA256 "${path}" sha256)
        if(NOT sha256 STREQUAL pin_sha256)
            message(FATAL_ERROR "${option}: this file is not the ${S_LABEL} ${version} archive\n  ${path}\n"
                    "Its SHA-256 is\n  ${sha256}\nbut it should be\n  ${pin_sha256}\n"
                    "The download may be incomplete, or of another version.\n" ${expected})
        endif()
        string(SUBSTRING "${sha256}" 0 12 id)
        set(unpacked "${CMAKE_BINARY_DIR}/_deps/${S_DEP}-${id}")
        # Renamed into place when complete, so an interrupted run starts again.
        if(NOT IS_DIRECTORY "${unpacked}")
            message(STATUS "Unpacking ${S_LABEL} ${version} from ${path}")
            file(REMOVE_RECURSE "${unpacked}.tmp")
            file(ARCHIVE_EXTRACT INPUT "${path}" DESTINATION "${unpacked}.tmp")
            file(GLOB top LIST_DIRECTORIES true "${unpacked}.tmp/*")
            list(LENGTH top n)
            if(NOT n EQUAL 1 OR NOT IS_DIRECTORY "${top}")
                message(FATAL_ERROR "${option}: the archive does not hold a single top-level folder\n  ${path}\n" ${expected})
            endif()
            file(RENAME "${top}" "${unpacked}")
            file(REMOVE_RECURSE "${unpacked}.tmp")
        endif()
        set(path "${unpacked}")
    endif()

    foreach(dir IN LISTS S_CONTAINS)
        if(NOT IS_DIRECTORY "${path}/${dir}")
            message(FATAL_ERROR "${option}: there is no ${dir}/ in\n  ${path}\n" ${expected})
        endif()
    endforeach()
    message(STATUS "${S_LABEL} ${version}: using ${path}")
    set(${override} "${path}" PARENT_SCOPE)
endfunction()
