# SPDX-License-Identifier: Apache-2.0
#
# The embedded Shipped baseline end to end (ADR 0003, 0006).
# Run by CTest as `cmake -P embedded_check.cmake` on Linux and macOS. Builds a nested
# BLASius tree from the source, installs it, builds the out-of-tree Consumer in
# tests/embedded/consumer against the install, and runs it.
#
#   -DMODE=shared   BLASIUS_BASELINE_LINK=embedded with a shared libblasius:
#                   libblasius.so needs no baseline file and exports only
#                   blasius_ names (none of the baseline's); with nothing
#                   configured the first dgemm of each width runs on that
#                   width's embedded baseline, under static link.
#   -DMODE=static   BLASIUS_SHARED=OFF with BLASIUS_BASELINE_LINK left unset,
#                   so embedded is the default: the Consumer links the
#                   installed static package directly (app), through an
#                   intermediate static library (app_mid), and from a shared
#                   library (consumer_lib, which must export nothing of
#                   BLASius or the baseline); each computes ddot and dgesv at
#                   both widths with no baseline file on disk.
#
# Both modes also run the Consumer with a fake Active provider at both widths
# (GAP_PROVIDER, prefix fxa_): its Gaps go to the embedded baseline of the same
# width. Each output's size is printed (`size <file> <bytes> stripped <bytes>`).
#
#   -DSRC_DIR=<source>  -DWORK_DIR=<scratch>  -DCC=<C compiler>  -DCXX=<C++ compiler>
#   -DOPENBLAS_SRC=<OpenBLAS source tree, for FETCHCONTENT_SOURCE_DIR_BLASIUS_OPENBLAS> (optional)
#   -DARCHIVES=<folder of static OpenBLAS builds to reuse, ext/baseline/openblas_archives.cmake>
#       (optional; BLASIUS_TEST_OPENBLAS_ARCHIVES in the environment replaces it)
#   -DGAP_PROVIDER=<the fake Active provider: src/mgr/test_gap_provider.c, GAP_ROLE_ACTIVE>
#   -DNM=<nm> -DREADELF=<readelf> -DSTRIP=<strip> (READELF for ELF only)
#   -DCONSUMER_C_FLAGS / -DCONSUMER_CXX_FLAGS / -DCONSUMER_LINK_FLAGS (optional;
#       the main build's, so a sanitised main build's Consumer links: against a
#       static libblasius the C++ compiler links, with the C++ flags)
#   -DTOOLCHAIN_FILE=<file> -DEMULATOR=<program;args> (optional; a cross build,
#       its binaries run under the emulator) -DOPENBLAS_FLAGS=<list> (optional)
#   -DLAPACK_FLAVOUR=<C|Fortran> (optional; default: the platform's)
#   -DRUN_ENV=<NAME=VALUE;...> (optional; extra environment for every run)
#
# The nested build directory persists between runs (an incremental rebuild);
# the install and the Consumer are rebuilt from scratch each time.
cmake_minimum_required(VERSION 3.24)

include(${CMAKE_CURRENT_LIST_DIR}/../shared_object.cmake)

set(_required MODE SRC_DIR WORK_DIR CC CXX NM STRIP)
if(NOT APPLE)
    list(APPEND _required READELF)
endif()
foreach(_v IN LISTS _required)
    if(NOT ${_v})
        message(FATAL_ERROR "embedded_check.cmake: ${_v} is required")
    endif()
endforeach()

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
    set(RUN_OUTPUT "${out}" PARENT_SCOPE)
    set(RUN_ERROR "${err}" PARENT_SCOPE)
endfunction()

# Runs a Consumer binary with no BLASius configuration but `extra_env`.
function(run_consumer exe mode)
    set(env --unset=BLASIUS_BLAS_LIB --unset=BLASIUS_BLAS_PREFIX --unset=BLASIUS_BLAS_SUFFIX
            --unset=BLASIUS_INDEX_WIDTH --unset=BLASIUS_DENSE_PROVIDER --unset=BLASIUS_DENSE_LP64_PROVIDER
            --unset=BLASIUS_DENSE_ILP64_PROVIDER --unset=BLASIUS_DENSE_LP64_BASELINE
            --unset=BLASIUS_DENSE_ILP64_BASELINE --unset=BLASIUS_LOG "BLASIUS_CONFIG=" ${RUN_ENV})
    if(mode STREQUAL "gap")
        list(APPEND env "BLASIUS_DENSE_LP64_PROVIDER=${GAP_PROVIDER},prefix=fxa_"
                        "BLASIUS_DENSE_ILP64_PROVIDER=${GAP_PROVIDER},prefix=fxa_,suffix=64_")
    endif()
    run(${CMAKE_COMMAND} -E env ${env} ${EMULATOR} ${exe} ${mode})
    if(NOT RUN_OUTPUT MATCHES "embedded: ok")
        message(FATAL_ERROR "${exe} ${mode}: no 'embedded: ok'\n${RUN_OUTPUT}\n${RUN_ERROR}")
    endif()
    # The baseline is inside the binary: no BLAS module is loaded besides libblasius.
    if(RUN_OUTPUT MATCHES "module ([^\n]+)")
        message(FATAL_ERROR "${exe} ${mode} loaded a BLAS module: ${CMAKE_MATCH_1}\n${RUN_OUTPUT}")
    endif()
    string(REGEX MATCH "threads-at-load [0-9-]+" threads "${RUN_OUTPUT}")
    get_filename_component(name ${exe} NAME)
    message(STATUS "${name} ${mode}: ok (${threads})")
endfunction()

# Defined dynamic exports of a shared object, as a list. ELF: with NM, which reads a cross build's too.
function(defined_exports lib outvar)
    if(APPLE)
        so_exports(${lib} names)
        set(${outvar} "${names}" PARENT_SCOPE)
        return()
    endif()
    run(${NM} -D --defined-only ${lib})
    string(REPLACE "\n" ";" lines "${RUN_OUTPUT}")
    set(names "")
    foreach(line IN LISTS lines)
        if(line MATCHES "^[0-9a-fA-F]+ [A-Za-z] (.+)$")
            list(APPEND names "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    set(${outvar} "${names}" PARENT_SCOPE)
endfunction()

function(report_size file)
    file(SIZE ${file} bytes)
    set(what "")
    if(APPLE)
        set(what -x) # the local symbols; Apple's strip refuses to drop the ones the loader needs
    endif()
    run(${STRIP} ${what} -o ${file}.stripped ${file})
    file(SIZE ${file}.stripped stripped)
    file(REMOVE ${file}.stripped)
    get_filename_component(name ${file} NAME)
    message(STATUS "size ${name} ${bytes} stripped ${stripped}")
endfunction()

if(NOT MODE MATCHES "^(shared|static)$")
    message(FATAL_ERROR "MODE must be shared or static, got '${MODE}'")
endif()

# Jobs of the nested builds: CMAKE_BUILD_PARALLEL_LEVEL, else 8.
set(jobs 8)
if(DEFINED ENV{CMAKE_BUILD_PARALLEL_LEVEL})
    set(jobs $ENV{CMAKE_BUILD_PARALLEL_LEVEL})
endif()
if(DEFINED ENV{BLASIUS_TEST_OPENBLAS_ARCHIVES})
    set(ARCHIVES $ENV{BLASIUS_TEST_OPENBLAS_ARCHIVES})
endif()

set(build ${WORK_DIR}/build)
set(prefix ${WORK_DIR}/prefix)
set(consumer ${WORK_DIR}/consumer)
file(REMOVE_RECURSE ${prefix} ${consumer})

## The nested BLASius tree -------------------------------------------------
# The LAPACKE Adapter is off: the embedded baseline has its own LAPACKE, and
# the netlib build would dominate the time. No tests, no examples.
set(args -S ${SRC_DIR} -B ${build} -G Ninja -DCMAKE_BUILD_TYPE=Release
         -DCMAKE_C_COMPILER=${CC} -DCMAKE_CXX_COMPILER=${CXX}
         -DBLASIUS_TESTS=OFF -DBLASIUS_EXAMPLES=OFF -DBLASIUS_FORTRAN_ADAPTERS=OFF
         -DBLASIUS_BASELINE_JOBS=${jobs} "-DBLASIUS_TEST_OPENBLAS_ARCHIVES=${ARCHIVES}")
if(MODE STREQUAL "shared")
    list(APPEND args -DBLASIUS_SHARED=ON -DBLASIUS_BASELINE_LINK=embedded)
else()
    # BLASIUS_BASELINE_LINK unset: embedded must be the default.
    list(APPEND args -DBLASIUS_SHARED=OFF)
endif()
if(OPENBLAS_SRC)
    # A copy where FetchContent would have put it, so the nested OpenBLAS
    # builds see the source at the same relative path as the main build's,
    # and ccache (with base_dir set) serves them from the main build's entries.
    if(NOT EXISTS ${build}/_deps/blasius_openblas-src/CMakeLists.txt)
        file(MAKE_DIRECTORY ${build}/_deps)
        file(COPY ${OPENBLAS_SRC}/ DESTINATION ${build}/_deps/blasius_openblas-src)
    endif()
    list(APPEND args -DFETCHCONTENT_SOURCE_DIR_BLASIUS_OPENBLAS=${build}/_deps/blasius_openblas-src)
endif()
if(LAPACK_FLAVOUR)
    list(APPEND args -DBLASIUS_LAPACK_FLAVOUR=${LAPACK_FLAVOUR})
endif()
if(TOOLCHAIN_FILE)
    list(APPEND args -DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN_FILE})
endif()
if(OPENBLAS_FLAGS)
    # A list value: through an initial-cache script, so it stays one value.
    file(WRITE ${WORK_DIR}/openblas_flags.cmake
         "set(BLASIUS_OPENBLAS_FLAGS \"${OPENBLAS_FLAGS}\" CACHE STRING \"\" FORCE)\n")
    list(APPEND args -C ${WORK_DIR}/openblas_flags.cmake)
endif()
run(${CMAKE_COMMAND} ${args})
file(STRINGS ${build}/CMakeCache.txt link_mode REGEX "^BLASIUS_BASELINE_LINK:")
if(NOT link_mode MATCHES "=embedded$")
    message(FATAL_ERROR "the nested ${MODE} build is not embedded: ${link_mode}")
endif()
run(${CMAKE_COMMAND} --build ${build} -j${jobs})
run(${CMAKE_COMMAND} --install ${build} --prefix ${prefix})

# No baseline file is installed: no file in <libdir>/blasius/, no libblasius_openblas_*.
file(GLOB_RECURSE baseline_files ${prefix}/*blasius_openblas*)
file(GLOB beside LIST_DIRECTORIES FALSE ${prefix}/lib*/blasius/*)
if(baseline_files OR beside)
    message(FATAL_ERROR "an embedded build installed baseline files: ${baseline_files} ${beside}")
endif()

if(MODE STREQUAL "shared")
    if(APPLE)
        file(GLOB libblasius ${prefix}/lib/libblasius.*.*.*.dylib)
    else()
        file(GLOB libblasius ${prefix}/lib*/libblasius.so.*.*.*)
    endif()
    if(NOT libblasius)
        message(FATAL_ERROR "no shared libblasius installed under ${prefix}")
    endif()
    # It asks the loader for no baseline file.
    if(APPLE)
        so_needed(${libblasius} needed)
    else()
        run(${READELF} -d ${libblasius})
        string(REGEX MATCHALL "\\(NEEDED\\)[^\n]*" needed "${RUN_OUTPUT}")
    endif()
    message(STATUS "libblasius NEEDED: ${needed}")
    if(needed MATCHES "openblas|blasius_")
        message(FATAL_ERROR "libblasius.so depends on a baseline file:\n${needed}")
    endif()
    # Only blasius_ names exported, and none of the baseline's own.
    defined_exports(${libblasius} names)
    list(LENGTH names n)
    if(n EQUAL 0)
        message(FATAL_ERROR "libblasius.so exports nothing")
    endif()
    foreach(name IN LISTS names)
        if(NOT name MATCHES "^blasius_" OR name MATCHES "^blasius_(lp64|ilp64)_|^blasius_embedded_")
            message(FATAL_ERROR "unintended export from libblasius.so: ${name}")
        endif()
    endforeach()
    message(STATUS "libblasius.so: ${n} exports, all blasius_, no baseline names")
    report_size(${libblasius})
else()
    file(GLOB libblasius ${prefix}/lib*/libblasius.a)
    if(NOT libblasius)
        message(FATAL_ERROR "no libblasius.a installed under ${prefix}")
    endif()
    file(SIZE ${libblasius} bytes)
    message(STATUS "size libblasius.a ${bytes}")
endif()

## The out-of-tree Consumer ------------------------------------------------
set(args -S ${SRC_DIR}/tests/embedded/consumer -B ${consumer} -G Ninja
         -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=${prefix}
         -DCMAKE_C_COMPILER=${CC} -DCMAKE_CXX_COMPILER=${CXX})
if(TOOLCHAIN_FILE)
    list(APPEND args -DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN_FILE})
endif()
if(CONSUMER_C_FLAGS)
    list(APPEND args "-DCMAKE_C_FLAGS=${CONSUMER_C_FLAGS}")
endif()
if(CONSUMER_CXX_FLAGS)
    list(APPEND args "-DCMAKE_CXX_FLAGS=${CONSUMER_CXX_FLAGS}")
endif()
if(CONSUMER_LINK_FLAGS)
    list(APPEND args "-DCMAKE_EXE_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}"
                     "-DCMAKE_SHARED_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}")
endif()
run(${CMAKE_COMMAND} ${args})
run(${CMAKE_COMMAND} --build ${consumer})

set(consumer_lib ${consumer}/libconsumer_lib${SO_SUFFIX})
if(MODE STREQUAL "static")
    # A shared Consumer of the static package exports its own function and
    # nothing of BLASius or the baseline. Toolchain and sanitizer names start
    # with '_'; no BLAS, LAPACK(E), OpenBLAS or BLASius name does.
    defined_exports(${consumer_lib} names)
    if(NOT "consumer_embedded_checks" IN_LIST names)
        message(FATAL_ERROR "libconsumer_lib.so lacks its own export: ${names}")
    endif()
    foreach(name IN LISTS names)
        if(NOT name STREQUAL "consumer_embedded_checks" AND NOT name MATCHES "^_")
            message(FATAL_ERROR "a shared Consumer of the static package exports ${name}")
        endif()
    endforeach()
    message(STATUS "libconsumer_lib.so exports: ${names}")
endif()

set(binaries ${consumer}/app ${consumer}/app_mid ${consumer}/app_lib)
foreach(exe IN LISTS binaries)
    run_consumer(${exe} first)
    if(GAP_PROVIDER)
        run_consumer(${exe} gap)
    endif()
endforeach()
foreach(f IN ITEMS ${consumer}/app ${consumer}/app_mid ${consumer_lib})
    report_size(${f})
endforeach()

message(STATUS "embedded_check ${MODE}: ok")
