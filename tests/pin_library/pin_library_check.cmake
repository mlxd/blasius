# SPDX-License-Identifier: Apache-2.0
#
# blasius_add_adapter_pin_library() from an installed BLASius. Run by CTest as
# `cmake -P pin_library_check.cmake` (Linux/ELF). The consumer project, tests/pin_library/consumer,
# sees only the install prefix.
#
#   -DMODE=shared  install the main build; the consumer builds a shared pin library and its runner
#                  names it in `adapter_pin_libs`: the slot after the compiled-in ones is the
#                  library's, and it is mapped only when that lookup happens
#   -DMODE=static  a nested static libblasius.a (BLASIUS_SHARED=OFF, the Adapter on, no baseline) is
#                  installed; the consumer builds a STATIC pin archive and links it, and the runner
#                  adds the archive's slot with no dlopen
#
#   -DSRC_DIR=<source>  -DBUILD_DIR=<main build>  -DWORK_DIR=<scratch>  -DCC=<C compiler>  -DCXX=<C++ compiler>
#   -DCONSUMER_C_FLAGS / -DCONSUMER_CXX_FLAGS / -DCONSUMER_LINK_FLAGS (optional; the main build's flags,
#       so a sanitised libblasius links)
#   -DREADELF=<readelf>  (mode static)
#   -DLAPACK_SRC=<Reference-LAPACK source tree>  (mode static: the nested build downloads nothing)
#   -DPIN_TABLE_HASH=<hash>  (mode shared) the main build's BLASIUS_PIN_TABLE_HASH
cmake_minimum_required(VERSION 3.24)

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
    set(RUN_OUTPUT "${out}" PARENT_SCOPE)
    set(RUN_ERROR "${err}" PARENT_SCOPE)
endfunction()

function(expect_match text regex what)
    if(NOT text MATCHES "${regex}")
        message(FATAL_ERROR "${what}: expected /${regex}/ in:\n${text}")
    endif()
endfunction()

# Configure and build the consumer against the prefix; the runner and the libraries land in <dir>.
function(build_consumer prefix dir)
    set(args -S ${SRC_DIR}/tests/pin_library/consumer -B ${dir} -G Ninja -DCMAKE_PREFIX_PATH=${prefix}
             -DCMAKE_C_COMPILER=${CC} -DCMAKE_CXX_COMPILER=${CXX} -DCMAKE_BUILD_TYPE=RelWithDebInfo
             -DPIN_FIXTURE_SRC=${SRC_DIR}/src/mgr/test_fortran_provider.c ${ARGN})
    if(CONSUMER_C_FLAGS)
        list(APPEND args "-DCMAKE_C_FLAGS=${CONSUMER_C_FLAGS}")
    endif()
    if(CONSUMER_CXX_FLAGS)
        list(APPEND args "-DCMAKE_CXX_FLAGS=${CONSUMER_CXX_FLAGS}")
    endif()
    if(CONSUMER_LINK_FLAGS)
        list(APPEND args "-DCMAKE_EXE_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}"
                         "-DCMAKE_SHARED_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}"
                         "-DCMAKE_MODULE_LINKER_FLAGS=${CONSUMER_LINK_FLAGS}")
    endif()
    file(REMOVE_RECURSE ${dir})
    run(${CMAKE_COMMAND} ${args})
    run(${CMAKE_COMMAND} --build ${dir})
endfunction()

# A clean environment: nothing may reach libblasius but the binaries' own paths and the runner's calls.
set(CLEAN_ENV ${CMAKE_COMMAND} -E env --unset=LD_LIBRARY_PATH --unset=LD_PRELOAD --unset=BLASIUS_CONFIG
              --unset=BLASIUS_BLAS_LIB --unset=BLASIUS_LAPACK_LIB --unset=BLASIUS_ADAPTER_PIN_LIBS BLASIUS_LOG=error)

set(prefix ${WORK_DIR}/prefix)
set(dir ${WORK_DIR}/consumer)
file(REMOVE_RECURSE ${WORK_DIR})
file(MAKE_DIRECTORY ${WORK_DIR}/run)

if(MODE STREQUAL "shared")
    run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${prefix})
    # The sources the function compiles: the per-slot source, its private headers, the generated
    # routine enumeration and signatures (the pin-table hash covers the signatures)
    # and, beside the public headers, both generated tables (a slot holds the CBLAS and the LAPACKE
    # entries).
    foreach(f IN ITEMS pin_library.cpp pin_library_abi.hpp pin_library_build.hpp.in lapacke_pinned_slot.hpp
                       lapacke_pinned.hpp routine_index.hpp compiler.hpp lapacke_adapter.hpp provider_config.hpp
                       fortran_mangling.hpp provider_presets.hpp generated/dense_routines.hpp
                       generated/dense_signatures.hpp)
        if(NOT EXISTS ${prefix}/share/blasius/pin_library/${f})
            message(FATAL_ERROR "the install has no share/blasius/pin_library/${f}")
        endif()
    endforeach()
    foreach(f IN ITEMS cblas_functions.inc lapacke_functions.inc)
        if(NOT EXISTS ${prefix}/include/blasius/${f})
            message(FATAL_ERROR "the install has no include/blasius/${f}")
        endif()
    endforeach()
    # The pin-table hash covers the generated signatures as well as the two tables:
    # the installed files hash to the main build's value, and a changed signatures file changes it.
    include(${SRC_DIR}/cmake/BlasiusPinTableHash.cmake)
    set(signatures ${prefix}/share/blasius/pin_library/generated/dense_signatures.hpp)
    blasius_pin_table_hash(installed_hash INCLUDE_DIR ${prefix}/include/blasius SIGNATURES ${signatures})
    if(NOT installed_hash STREQUAL PIN_TABLE_HASH)
        message(FATAL_ERROR "the installed files hash to ${installed_hash}, the main build to ${PIN_TABLE_HASH}")
    endif()
    file(COPY_FILE ${signatures} ${WORK_DIR}/dense_signatures.hpp)
    file(APPEND ${WORK_DIR}/dense_signatures.hpp "// changed\n")
    blasius_pin_table_hash(changed_hash INCLUDE_DIR ${prefix}/include/blasius SIGNATURES ${WORK_DIR}/dense_signatures.hpp)
    if(changed_hash STREQUAL installed_hash)
        message(FATAL_ERROR "the pin-table hash does not cover dense_signatures.hpp")
    endif()
    build_consumer(${prefix} ${dir})
    run(${CLEAN_ENV} ${dir}/pin_runner shared ${dir}/libpin_fixture.so ${WORK_DIR}/run ${dir}/libpins.so)
    expect_match("${RUN_OUTPUT}" "pin_runner shared: ok" "the shared pin library")
    message(STATUS "${RUN_OUTPUT}")

elseif(MODE STREQUAL "static")
    # A static libblasius.a with the Adapter. No baseline: the runner's provider is a fixture.
    run(${CMAKE_COMMAND} -S ${SRC_DIR} -B ${WORK_DIR}/build -G Ninja -DBLASIUS_SHARED=OFF -DBLASIUS_BASELINE_LINK=none
        -DBLASIUS_FORTRAN_ADAPTERS=ON -DBLASIUS_LAPACK_SRC=${LAPACK_SRC} -DBLASIUS_TESTS=OFF
        -DCMAKE_C_COMPILER=${CC} -DCMAKE_CXX_COMPILER=${CXX} "-DCMAKE_C_FLAGS=${CONSUMER_C_FLAGS}"
        "-DCMAKE_CXX_FLAGS=${CONSUMER_CXX_FLAGS}")
    run(${CMAKE_COMMAND} --build ${WORK_DIR}/build --target blasius blasius_compat blasius_compat64
        blasius_fortran blasius_fortran64 blasius_command)
    run(${CMAKE_COMMAND} --install ${WORK_DIR}/build --prefix ${prefix})
    if(EXISTS ${prefix}/lib/libblasius.so OR NOT EXISTS ${prefix}/lib/libblasius.a)
        message(FATAL_ERROR "the nested install is not a static libblasius")
    endif()
    build_consumer(${prefix} ${dir} -DPIN_STATIC=ON)
    # The pin archive reaches the program as a linker section, and the program links no libblasius.so.
    run(${READELF} -SW ${dir}/pin_runner)
    expect_match("${RUN_OUTPUT}" "blasius_pins" "the program has no blasius_pins section")
    run(${READELF} -dW ${dir}/pin_runner)
    if(RUN_OUTPUT MATCHES "NEEDED[^\n]*blasius")
        message(FATAL_ERROR "the static program needs a shared libblasius:\n${RUN_OUTPUT}")
    endif()
    run(${CLEAN_ENV} ${dir}/pin_runner static ${dir}/libpin_fixture.so ${WORK_DIR}/run)
    expect_match("${RUN_OUTPUT}" "pin_runner static: ok" "the static pin archive")
    message(STATUS "${RUN_OUTPUT}")

else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()
message(STATUS "pin_library_check ${MODE}: ok")
