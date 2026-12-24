# SPDX-License-Identifier: Apache-2.0
#
# A registration target reaches the final link through an intermediate static
# library (ADR 0003), for each way a Consumer gets
# BLASius. Run by CTest as `cmake -P consumer_check.cmake`; builds the
# out-of-tree project tests/static_reg/consumer and runs it.
#
#   -DMODE=package   install the main build, find_package it
#   -DMODE=subdir    add_subdirectory of the source, with a static libblasius
#                    (BLASIUS_SHARED=OFF)
#   -DMODE=fetch     FetchContent of the source, shared libblasius
#
#   -DSRC_DIR=<source>  -DBUILD_DIR=<main build>  -DWORK_DIR=<scratch>
#   -DCC=<C compiler>  -DCXX=<C++ compiler>
#   -DCONSUMER_C_FLAGS / -DCONSUMER_CXX_FLAGS / -DCONSUMER_LINK_FLAGS (optional;
#       the main build's, so a sanitised build links)
#
# The nested BLASius builds of subdir and fetch pass BLASIUS_BASELINE_LINK=none
# and BLASIUS_FORTRAN_ADAPTERS=OFF: the check is about the link, not the
# baseline.
cmake_minimum_required(VERSION 3.24)

# Jobs of the nested builds: CMAKE_BUILD_PARALLEL_LEVEL, else 8.
set(jobs 8)
if(DEFINED ENV{CMAKE_BUILD_PARALLEL_LEVEL})
    set(jobs $ENV{CMAKE_BUILD_PARALLEL_LEVEL})
endif()

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
    set(RUN_OUTPUT "${out}" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE ${WORK_DIR})
set(args -S ${SRC_DIR}/tests/static_reg/consumer -B ${WORK_DIR}/build -G Ninja
         -DCMAKE_C_COMPILER=${CC} -DCMAKE_CXX_COMPILER=${CXX}
         -DBLASIUS_FROM=${MODE} -DBLASIUS_SRC=${SRC_DIR}
         -DFAKE_SRC=${SRC_DIR}/tests/static_reg/fake_openblas.c)
if(CONSUMER_C_FLAGS)
    list(APPEND args "-DCMAKE_C_FLAGS=${CONSUMER_C_FLAGS}")
endif()
if(CONSUMER_CXX_FLAGS)
    list(APPEND args "-DCMAKE_CXX_FLAGS=${CONSUMER_CXX_FLAGS}")
endif()
if(CONSUMER_LINK_FLAGS)
    list(APPEND args "-DCMAKE_EXE_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}" "-DCMAKE_SHARED_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}")
endif()

if(MODE STREQUAL "package")
    set(prefix ${WORK_DIR}/prefix)
    run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${prefix})
    file(GLOB objects ${prefix}/lib*/blasius_static_*.o)
    if(NOT objects)
        message(FATAL_ERROR "no blasius_static_*.o installed under ${prefix}")
    endif()
    list(APPEND args -DCMAKE_PREFIX_PATH=${prefix})
elseif(MODE STREQUAL "subdir")
    list(APPEND args -DBLASIUS_SHARED=OFF -DBLASIUS_BASELINE_LINK=none -DBLASIUS_FORTRAN_ADAPTERS=OFF)
elseif(MODE STREQUAL "fetch")
    list(APPEND args -DBLASIUS_BASELINE_LINK=none -DBLASIUS_FORTRAN_ADAPTERS=OFF)
else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()

run(${CMAKE_COMMAND} ${args})
run(${CMAKE_COMMAND} --build ${WORK_DIR}/build -j${jobs} --target app)
run(${CMAKE_COMMAND} -E env BLASIUS_CONFIG= BLASIUS_DENSE_LP64_PROVIDER=openblas ${WORK_DIR}/build/app)
message("${RUN_OUTPUT}")
if(NOT RUN_OUTPUT MATCHES "consumer: ok")
    message(FATAL_ERROR "the registration did not reach the final link (${MODE})")
endif()
