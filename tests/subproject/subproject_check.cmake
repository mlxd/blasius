# SPDX-License-Identifier: Apache-2.0
#
# BLASius under a parent project, for each way a parent gets BLASius.
# Run by CTest as `cmake -P subproject_check.cmake`; builds
# the parent in tests/subproject and checks that BLASius left it alone.
#
#   -DMODE=subdir|fetch  -DSRC_DIR=<source>  -DWORK_DIR=<scratch>
#   -DBASELINE_DIR=<prebuilt Shipped baseline, so nothing is built from source>
#   -DLAPACK_SRC=<Reference-LAPACK source tree, so nothing is downloaded>
#   -DCC=<C compiler>  -DCXX=<C++ compiler>
#   -DCONSUMER_C_FLAGS / -DCONSUMER_CXX_FLAGS / -DCONSUMER_LINK_FLAGS (optional)
cmake_minimum_required(VERSION 3.24)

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

file(REMOVE_RECURSE ${WORK_DIR})
set(args -S ${SRC_DIR}/tests/subproject -B ${WORK_DIR}/build -G Ninja
         -DCMAKE_C_COMPILER=${CC} -DCMAKE_CXX_COMPILER=${CXX}
         -DBLASIUS_FROM=${MODE} -DBLASIUS_SRC=${SRC_DIR}
         -DBLASIUS_BASELINE_DIR=${BASELINE_DIR} -DBLASIUS_LAPACK_SRC=${LAPACK_SRC})
if(CONSUMER_C_FLAGS)
    list(APPEND args "-DCMAKE_C_FLAGS=${CONSUMER_C_FLAGS}")
endif()
if(CONSUMER_CXX_FLAGS)
    list(APPEND args "-DCMAKE_CXX_FLAGS=${CONSUMER_CXX_FLAGS}")
endif()
if(CONSUMER_LINK_FLAGS)
    list(APPEND args "-DCMAKE_EXE_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}" "-DCMAKE_SHARED_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}")
endif()

run(${CMAKE_COMMAND} ${args})
set(configure_log "${RUN_OUTPUT}\n${RUN_ERROR}")

# One Warning, naming the development-only options the parent set.
string(REGEX MATCHALL "BLASius is a subproject: ignoring" warnings "${configure_log}")
list(LENGTH warnings n_warnings)
check("n_warnings EQUAL 1" "expected exactly one forced-off Warning, got ${n_warnings}:\n${configure_log}")
check("configure_log MATCHES \"BLASIUS_TESTS, BLASIUS_ENABLE_LINT\"" "the Warning does not name the options:\n${configure_log}")

# The parent's cache: its own values untouched, nothing from BLASius's tests.
file(READ ${WORK_DIR}/build/CMakeCache.txt cache)
check("cache MATCHES \"ENABLE_TESTS:BOOL=ON\"" "the parent's ENABLE_TESTS changed")
check("cache MATCHES \"BLASIUS_TESTS:BOOL=ON\"" "the parent's BLASIUS_TESTS cache entry changed")
check("NOT cache MATCHES \"Python3_\"" "BLASius put Python3_* in the parent's cache")
check("NOT cache MATCHES \"[Cc]atch2\"" "BLASius fetched Catch2")
check("NOT EXISTS ${WORK_DIR}/build/_deps/catch2-src" "Catch2 was populated")
check("NOT EXISTS ${WORK_DIR}/build/_deps/blasius_openblas-src" "BLASius populated its OpenBLAS despite the prebuilt baseline")
if(LAPACK_SRC)
    check("NOT EXISTS ${WORK_DIR}/build/_deps/blasius_ref_lapack-src" "BLASius downloaded Reference-LAPACK despite BLASIUS_LAPACK_SRC")
endif()
# The parent's `openblas` is its dummy tree: populated from there, no download.
check("NOT EXISTS ${WORK_DIR}/build/_deps/openblas-src" "the parent's openblas was fetched into the build tree")

# No BLASius test in the parent's `ctest -N`: only its own.
run(${CMAKE_CTEST_COMMAND} --test-dir ${WORK_DIR}/build -N)
check("RUN_OUTPUT MATCHES \"Total Tests: 1\" AND RUN_OUTPUT MATCHES \"parent_own_test\"" "the parent's ctest -N lists BLASius tests:\n${RUN_OUTPUT}")

# The parent's own docs target still belongs to the parent, and BLASius has none.
run(${CMAKE_COMMAND} --build ${WORK_DIR}/build --target docs)
check("RUN_OUTPUT MATCHES \"parent docs target\"" "the parent's docs target did not run:\n${RUN_OUTPUT}")
run(${CMAKE_COMMAND} --build ${WORK_DIR}/build --target help)
check("NOT RUN_OUTPUT MATCHES \"blasius_docs\"" "BLASius defined blasius_docs as a subproject")

run(${CMAKE_COMMAND} --build ${WORK_DIR}/build -j${jobs} --target parent_app)
run(${CMAKE_COMMAND} -E env BLASIUS_CONFIG= ${WORK_DIR}/build/parent_app)
check("RUN_OUTPUT MATCHES \"subproject parent: ok\"" "the parent's executable gave a wrong result:\n${RUN_OUTPUT}")
message("${RUN_OUTPUT}")
