# SPDX-License-Identifier: Apache-2.0
#
# Static registration is refused on macOS, with a message that says so (ADR 0003).
#
#   MODE=header   a source that includes blasius/register_provider.h does not compile
#   MODE=package  configuring a Consumer of the installed package fails for a registration target and
#                 for a static pin archive, and works without them
#   MODE=subdir   the same for a registration target, from add_subdirectory
# with SRC_DIR, GENERATED_DIR (header), BUILD_DIR (package), WORK_DIR, CC, CXX, LAPACK_SRC.
cmake_policy(VERSION 3.24)

function(expect_refusal message)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
    # CMake wraps its messages.
    string(REGEX REPLACE "[ \n]+" " " flat "${out}")
    if(rc EQUAL 0)
        message(FATAL_ERROR "not refused: ${ARGN}\n${out}")
    endif()
    string(FIND "${flat}" "${message}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "refused without '${message}':\n${out}")
    endif()
endfunction()

file(REMOVE_RECURSE ${WORK_DIR})
file(MAKE_DIRECTORY ${WORK_DIR})
set(_no_target "BLASius::static_registration_is_not_supported_on_macOS")
set(_consumer ${CMAKE_COMMAND} -S ${CMAKE_CURRENT_LIST_DIR}/refused -DCMAKE_C_COMPILER=${CC} -DCMAKE_CXX_COMPILER=${CXX})

if(MODE STREQUAL "header")
    expect_refusal("BLASius does not support static registration of a provider on macOS yet"
        ${CC} -I${SRC_DIR}/include -I${GENERATED_DIR}/include -I${GENERATED_DIR}/include/blasius -fsyntax-only ${CMAKE_CURRENT_LIST_DIR}/mangled_reg.c)
elseif(MODE STREQUAL "package")
    execute_process(COMMAND ${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${WORK_DIR}/prefix
                    OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
    file(GLOB_RECURSE _objects ${WORK_DIR}/prefix/blasius_static_*.o)
    if(_objects)
        message(FATAL_ERROR "registration objects are installed: ${_objects}")
    endif()
    list(APPEND _consumer -DBLASIUS_FROM=package -DCMAKE_PREFIX_PATH=${WORK_DIR}/prefix)
    execute_process(COMMAND ${_consumer} -B ${WORK_DIR}/none -DWHAT=none OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
    expect_refusal("${_no_target}" ${_consumer} -B ${WORK_DIR}/target -DWHAT=target)
    expect_refusal("a STATIC pin archive is not supported on macOS yet" ${_consumer} -B ${WORK_DIR}/pins -DWHAT=pin_archive)
elseif(MODE STREQUAL "subdir")
    expect_refusal("${_no_target}" ${_consumer} -B ${WORK_DIR}/target -DWHAT=target -DBLASIUS_FROM=subdir
        -DBLASIUS_SRC=${SRC_DIR} -DBLASIUS_BASELINE_LINK=none -DBLASIUS_LAPACK_SRC=${LAPACK_SRC})
else()
    message(FATAL_ERROR "unknown MODE '${MODE}'")
endif()
message(STATUS "refused_check ${MODE}: ok")
