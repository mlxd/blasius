# SPDX-License-Identifier: Apache-2.0
#
# bench.install_hook, run with cmake -P:
#   -DSRC=<BLASius source dir> -DWORK=<scratch dir>
#
# Configures the stand-in project in install_hook/ and installs it three ways:
#   plain             the hook runs the installed bench with --write and the ARGS;
#   DESTDIR=<dir>     skipped with a Warning, the bench never runs;
#   aarch64 toolchain (tools/ci/aarch64-linux-gnu.cmake, cross-compiling)
#                     skipped with a Warning, the bench never runs.

file(REMOVE_RECURSE "${WORK}")

# Configure and install one way; sets out (all output) and fails on a non-zero exit.
function(configure_and_install name configure_args install_env)
    set(build "${WORK}/${name}/build")
    execute_process(COMMAND ${CMAKE_COMMAND} -S ${SRC}/src/command/tests/install_hook -B ${build}
                            -DBLASIUS_SOURCE_DIR=${SRC} ${configure_args}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE e)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "${name}: configure failed\n${o}${e}")
    endif()
    execute_process(COMMAND ${CMAKE_COMMAND} -E env --unset=DESTDIR ${install_env}
                            ${CMAKE_COMMAND} --install ${build} --prefix ${WORK}/${name}/prefix
                    RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE e)
    message(STATUS "${name}:\n${o}${e}")
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "${name}: install failed")
    endif()
    set(out "${o}${e}" PARENT_SCOPE)
endfunction()

configure_and_install(plain "" "")
if(NOT EXISTS "${WORK}/plain/prefix/hook-ran.txt")
    message(FATAL_ERROR "plain: the hook did not run the installed bench")
endif()
file(STRINGS "${WORK}/plain/prefix/hook-ran.txt" args)
if(NOT args STREQUAL "bench;--write;--budget;1 2")
    message(FATAL_ERROR "plain: expected the command to get bench --write --budget '1 2', got '${args}'")
endif()

configure_and_install(destdir "" "DESTDIR=${WORK}/destdir/stage")
if(NOT out MATCHES "CMake Warning.*BLASIUS_BENCH_ON_INSTALL[ \n]+skipped:[ \n]+DESTDIR[ \n]+is[ \n]+set")
    message(FATAL_ERROR "destdir: expected a Warning that the hook was skipped")
endif()
file(GLOB_RECURSE ran "${WORK}/destdir/*hook-ran.txt")
if(ran)
    message(FATAL_ERROR "destdir: the bench ran: ${ran}")
endif()

if(CMAKE_HOST_APPLE)
    message(STATUS "cross: not checked on macOS, which has no aarch64 Linux toolchain")
    return()
endif()
configure_and_install(cross "-DCMAKE_TOOLCHAIN_FILE=${SRC}/tools/ci/aarch64-linux-gnu.cmake" "")
if(NOT out MATCHES "CMake Warning.*BLASIUS_BENCH_ON_INSTALL[ \n]+skipped:[ \n]+this[ \n]+build[ \n]+is[ \n]+cross-compiled[ \n]+\\(Linux[ \n]+aarch64\\)")
    message(FATAL_ERROR "cross: expected a Warning that the hook was skipped")
endif()
if(EXISTS "${WORK}/cross/prefix/hook-ran.txt")
    message(FATAL_ERROR "cross: the bench ran")
endif()
