# SPDX-License-Identifier: Apache-2.0
#
# BLASius built in place: its install side and the FIND_PACKAGE_ARGS recipe.
# Run by CTest as `cmake -P install_check.cmake`; builds the parent in
# tests/subproject (the fixture of subproject_check.cmake).
#
# Paths may hold regex or glob metacharacters (`+`, `[`): they are compared as
# literal strings, never spliced into a MATCHES regex or a glob unescaped.
#
#   -DMODE=runtime     the parent installs its executable plus BLASius_Runtime
#                      only; the executable runs from the prefix with no
#                      library search path set, and the prefix holds no headers or lib/cmake
#   -DMODE=installoff  BLASIUS_INSTALL=OFF: the parent's full install holds
#                      nothing from BLASius
#   -DMODE=findpkg     an installed BLASius on CMAKE_PREFIX_PATH: the parent's
#                      FetchContent uses it, builds nothing from source
#   -DMODE=nofind      the same with FETCHCONTENT_TRY_FIND_PACKAGE_MODE=NEVER:
#                      builds in place
#   -DMODE=components  the two components of a top-level install split the file
#                      set of the full install, and Runtime holds no development file
#   -DSRC_DIR=<source> -DWORK_DIR=<scratch> -DMAIN_BUILD_DIR=<built BLASius tree>
#   -DBASELINE_DIR=<prebuilt Shipped baseline, so nothing is built from source>
#   -DLAPACK_SRC=<Reference-LAPACK source tree, so nothing is downloaded>
#   -DPIN=<major.minor> -DCC=... -DCXX=... (and the CONSUMER_* flags as in
#   subproject_check.cmake)
cmake_minimum_required(VERSION 3.24)
include(${CMAKE_CURRENT_LIST_DIR}/../shared_object.cmake)

# Jobs of the nested builds: CMAKE_BUILD_PARALLEL_LEVEL, else 8.
set(jobs 8)
if(DEFINED ENV{CMAKE_BUILD_PARALLEL_LEVEL})
    set(jobs $ENV{CMAKE_BUILD_PARALLEL_LEVEL})
endif()

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    set(RUN_OUTPUT "${out}" PARENT_SCOPE)
    set(RUN_ERROR "${err}" PARENT_SCOPE)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
endfunction()

function(check cond what)
    cmake_language(EVAL CODE "
        if(${cond})
            set(_ok TRUE)
        else()
            set(_ok FALSE)
        endif()")
    if(NOT _ok)
        message(FATAL_ERROR "${MODE}: ${what}")
    endif()
endfunction()

# Every file and symlink under <root>, relative to it, sorted. `[`, `]`, `*` and
# `?` in <root> are glob metacharacters, so each goes in a one-character class
# (`[[]`) and matches only itself.
function(manifest root out)
    string(REGEX REPLACE "([][*?])" "[\\1]" glob_root "${root}")
    file(GLOB_RECURSE found LIST_DIRECTORIES false RELATIVE ${root} ${glob_root}/*)
    list(SORT found)
    set(${out} "${found}" PARENT_SCOPE)
endfunction()

# Fails on a development file (header, package config, archive, registration object).
function(check_no_development files)
    foreach(_f IN LISTS files)
        if(_f MATCHES "^include/" OR _f MATCHES "cmake/" OR _f MATCHES "\\.(a|o)$")
            message(FATAL_ERROR "${MODE}: a Runtime-only install holds a development file: ${_f}")
        endif()
    endforeach()
endfunction()

file(REMOVE_RECURSE ${WORK_DIR})

if(MODE STREQUAL "components")
    foreach(_c IN ITEMS full runtime development)
        set(_args --install ${MAIN_BUILD_DIR} --prefix ${WORK_DIR}/${_c})
        if(_c STREQUAL "runtime")
            list(APPEND _args --component BLASius_Runtime)
        elseif(_c STREQUAL "development")
            list(APPEND _args --component BLASius_Development)
        endif()
        run(${CMAKE_COMMAND} ${_args})
        manifest(${WORK_DIR}/${_c} files_${_c})
    endforeach()
    set(both ${files_runtime} ${files_development})
    list(SORT both)
    check("both STREQUAL files_full" "Runtime + Development is not the full install.\nfull: ${files_full}\nboth: ${both}")
    check_no_development("${files_runtime}")
    set(_libs ${files_runtime})
    list(FILTER _libs INCLUDE REGEX "^lib/libblasius\\.[so.]*[0-9]")
    check("_libs" "BLASius_Runtime has no libblasius: ${files_runtime}")
    message("components: ok")
    return()
endif()

# The parent fixture.
set(args -S ${SRC_DIR}/tests/subproject -B ${WORK_DIR}/build -G Ninja
         -DCMAKE_C_COMPILER=${CC} -DCMAKE_CXX_COMPILER=${CXX}
         -DBLASIUS_FROM=fetch -DBLASIUS_SRC=${SRC_DIR}
         -DBLASIUS_BASELINE_DIR=${BASELINE_DIR} -DBLASIUS_LAPACK_SRC=${LAPACK_SRC}
         -DCMAKE_INSTALL_PREFIX=${WORK_DIR}/prefix)
if(CONSUMER_C_FLAGS)
    list(APPEND args "-DCMAKE_C_FLAGS=${CONSUMER_C_FLAGS}")
endif()
if(CONSUMER_CXX_FLAGS)
    list(APPEND args "-DCMAKE_CXX_FLAGS=${CONSUMER_CXX_FLAGS}")
endif()
if(CONSUMER_LINK_FLAGS)
    list(APPEND args "-DCMAKE_EXE_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}" "-DCMAKE_SHARED_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}")
endif()

if(MODE STREQUAL "runtime")
    list(APPEND args -DPARENT_INSTALL=ON)
elseif(MODE STREQUAL "installoff")
    list(APPEND args -DPARENT_INSTALL=ON -DBLASIUS_INSTALL=OFF)
elseif(MODE STREQUAL "findpkg" OR MODE STREQUAL "nofind")
    # The installed BLASius the parent should find.
    run(${CMAKE_COMMAND} --install ${MAIN_BUILD_DIR} --prefix ${WORK_DIR}/blasius-prefix)
    list(APPEND args -DBLASIUS_FIND_PIN=${PIN} -DCMAKE_PREFIX_PATH=${WORK_DIR}/blasius-prefix)
    if(MODE STREQUAL "nofind")
        list(APPEND args -DFETCHCONTENT_TRY_FIND_PACKAGE_MODE=NEVER)
    endif()
else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()

run(${CMAKE_COMMAND} ${args})
if(MODE STREQUAL "runtime" OR MODE STREQUAL "installoff")
    # All of it: the install rules need everything built.
    run(${CMAKE_COMMAND} --build ${WORK_DIR}/build -j${jobs})
else()
    run(${CMAKE_COMMAND} --build ${WORK_DIR}/build -j${jobs} --target parent_app)
endif()

if(MODE STREQUAL "installoff")
    # The parent's whole install: nothing from BLASius registers an install rule.
    run(${CMAKE_COMMAND} --install ${WORK_DIR}/build)
    manifest(${WORK_DIR}/prefix files)
    check("files STREQUAL \"bin/parent_app\"" "BLASIUS_INSTALL=OFF left BLASius files in the parent's install: ${files}")
    message("installoff: ok")
    return()
endif()

if(MODE STREQUAL "runtime")
    # The parent's executable (its default component) and BLASius's Runtime only.
    run(${CMAKE_COMMAND} --install ${WORK_DIR}/build --component Unspecified)
    run(${CMAKE_COMMAND} --install ${WORK_DIR}/build --component BLASius_Runtime)
    manifest(${WORK_DIR}/prefix files)
    check_no_development("${files}")
    check("files MATCHES \"bin/parent_app\"" "the parent's executable is not installed: ${files}")
    check("files MATCHES \"lib/libblasius\\\\.[so.]*[0-9]\"" "libblasius is not installed: ${files}")
    check("files MATCHES \"lib/blasius/libblasius_openblas_lp64\" AND files MATCHES \"lib/blasius/libblasius_openblas_ilp64\""
          "the Shipped baseline is not installed: ${files}")
    check("files MATCHES \"share/licenses/blasius/LICENSE\"" "the licence files are not installed: ${files}")
    # Runs from the prefix with no library search path set, through the Shipped baseline.
    run(${CMAKE_COMMAND} -E env --unset=${SO_PATH_VARIABLE} BLASIUS_CONFIG= ${WORK_DIR}/prefix/bin/parent_app)
    check("RUN_OUTPUT MATCHES \"subproject parent: ok\"" "the installed executable gave a wrong result:\n${RUN_OUTPUT}")
    message("runtime: ok\n${RUN_OUTPUT}")
    return()
endif()

# findpkg / nofind
file(READ ${WORK_DIR}/build/CMakeCache.txt cache)
if(MODE STREQUAL "findpkg")
    check("NOT EXISTS \"\${WORK_DIR}/build/_deps/blasius-build\"" "the parent built BLASius in place instead of using the install")
    check("NOT EXISTS \"\${WORK_DIR}/build/_deps/blasius_openblas-src\"" "BLASius's OpenBLAS was fetched")
    string(FIND "${cache}" "blasius_DIR:PATH=${WORK_DIR}/blasius-prefix" at)
    check("NOT at EQUAL -1" "find_package did not take the install:\n${cache}")
else()
    check("EXISTS \"\${WORK_DIR}/build/_deps/blasius-build\"" "TRY_FIND_PACKAGE_MODE=NEVER did not build in place")
    string(FIND "${cache}" "blasius_DIR:PATH=${WORK_DIR}" at)
    check("at EQUAL -1" "find_package ran despite TRY_FIND_PACKAGE_MODE=NEVER")
endif()
run(${CMAKE_COMMAND} -E env --unset=${SO_PATH_VARIABLE} BLASIUS_CONFIG= ${WORK_DIR}/build/parent_app)
check("RUN_OUTPUT MATCHES \"subproject parent: ok\"" "the parent's executable gave a wrong result:\n${RUN_OUTPUT}")
message("${MODE}: ok\n${RUN_OUTPUT}")
