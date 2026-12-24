# SPDX-License-Identifier: Apache-2.0
#
# Test (cmake -P): configure ext/baseline standalone in a fresh directory and
# check the outcome. Used for the LAPACK flavour and Fortran compiler options
# (fortran.cmake), and for the threading and TARGET flags.
#
# Variables:
#   SOURCE_DIR    ext/baseline
#   WORK_DIR      scratch directory (emptied first)
#   GENERATOR     CMake generator for the configure
#   ARGS          |-list of extra configure arguments
#   FC            optional Fortran compiler, passed as CMAKE_Fortran_COMPILER:
#                 a name looked up on PATH (gfortran, flang, ...; "flang" also
#                 tries flang-new). Without it the configure picks its own.
#   NEEDS         optional compiler name the check needs on PATH (default: FC).
#                 When it isn't found the test prints "SKIPPED: ..." (the
#                 test's SKIP_REGULAR_EXPRESSION) and stops.
#   WRAP_NAME     optional: pass FC as a wrapper script of this file name
#   FAKE_VERSION  optional: the wrapper (named WRAP_NAME, default flang)
#                 answers --version with this line; everything else goes to FC
#   NO_FLANG_PATH ON: configure with a PATH holding everything on the real PATH
#                 except LLVM Flang (flang*), and without CMake's system paths
#   EXPECT        regex the configure output must match
#   EXPECT_FAIL   ON: the configure must fail (else it must succeed)
#   CACHE_EXPECT  optional |-list of regexes, each must match a CMakeCache.txt line
#   SECOND_VERSION optional: then mark the nested build trees, switch the
#                 wrapper to this --version line, configure the same build
#                 directory again, and require...
#   SECOND_EXPECT ...this regex in its output, the nested build trees gone,
#                 and SECOND_VERSION in lib/blasius/baseline-build.json
#   BUILD_TARGET  optional: build this target after configuring...
#   BUILT_REGEX   ...then some build.ninja or flags.make under BUILT_DIR
#   BUILT_DIR     (relative to the build directory) must match this regex (a
#                 |-list: each regex must match some line of some file)
#   BUILT_ABSENT  optional regex no line of those files may match
#   BUILT_CONFIG_ABSENT optional: and no line of BUILT_DIR/config.h may match this regex

cmake_minimum_required(VERSION 3.18)

foreach(_v SOURCE_DIR WORK_DIR GENERATOR EXPECT)
    if(NOT ${_v})
        message(FATAL_ERROR "check_configure.cmake: ${_v} is required")
    endif()
endforeach()
if(NOT NEEDS)
    set(NEEDS ${FC})
endif()

if(NEEDS)
    set(_names ${NEEDS})
    if(NEEDS STREQUAL "flang")
        list(APPEND _names flang-new)
    endif()
    find_program(_needed NAMES ${_names})
    if(NOT _needed)
        message("SKIPPED: no ${NEEDS} on PATH (${_names}); this check needs it installed")
        return()
    endif()
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/bin")
set(_fc_arg "")
if(FC)
    set(_names ${FC})
    if(FC STREQUAL "flang")
        list(APPEND _names flang-new)
    endif()
    find_program(_fc NAMES ${_names})
    if(FAKE_VERSION AND NOT WRAP_NAME)
        set(WRAP_NAME flang)
    endif()
    if(WRAP_NAME)
        set(_version_file "${WORK_DIR}/bin/${WRAP_NAME}.version")
        if(FAKE_VERSION)
            file(WRITE "${_version_file}" "${FAKE_VERSION}\n")
        endif()
        file(WRITE "${WORK_DIR}/wrap/${WRAP_NAME}"
            "#!/bin/sh\n"
            "if [ \"$1\" = --version ] && [ -f \"${_version_file}\" ]; then\n"
            "    cat \"${_version_file}\"; exit 0\n"
            "fi\n"
            "exec \"${_fc}\" \"$@\"\n")
        file(COPY "${WORK_DIR}/wrap/${WRAP_NAME}" DESTINATION "${WORK_DIR}/bin"
             FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
        set(_fc "${WORK_DIR}/bin/${WRAP_NAME}")
    endif()
    set(_fc_arg "-DCMAKE_Fortran_COMPILER=${_fc}")
endif()

if(NO_FLANG_PATH)
    # Everything on PATH but LLVM Flang, the first of each name as PATH finds it.
    set(_path_dir "${WORK_DIR}/path")
    file(MAKE_DIRECTORY "${_path_dir}")
    # A shell loop: names such as `[` don't survive a CMake list.
    execute_process(COMMAND sh -c [[
IFS=:
for d in $PATH; do
    for f in "$d"/*; do
        n=${f##*/}
        case $n in flang*) continue ;; esac
        [ -f "$f" ] && [ ! -e "$1/$n" ] && [ ! -L "$1/$n" ] && ln -s "$f" "$1/$n"
    done
done
exit 0]] sh "${_path_dir}" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "check_configure.cmake: could not build the PATH without Flang")
    endif()
    set(ENV{PATH} "${_path_dir}")
    list(APPEND _fc_arg -DCMAKE_FIND_USE_CMAKE_SYSTEM_PATH=OFF)
endif()

string(REPLACE "|" ";" _args "${ARGS}")
# FC would name another compiler to the configure.
unset(ENV{FC})
execute_process(
    COMMAND ${CMAKE_COMMAND} -S "${SOURCE_DIR}" -B "${WORK_DIR}/build" -G "${GENERATOR}"
            ${_fc_arg} ${_args}
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
message("---- configure (exit ${_rc}) ----\n${_out}")

if(EXPECT_FAIL AND _rc EQUAL 0)
    message(FATAL_ERROR "check_configure.cmake: the configure succeeded, expected it to fail")
elseif(NOT EXPECT_FAIL AND NOT _rc EQUAL 0)
    message(FATAL_ERROR "check_configure.cmake: the configure failed, expected it to succeed")
endif()
# Undo CMake's line wrapping of messages before matching.
string(REGEX REPLACE "\n  +" " " _flat "${_out}")
if(NOT _flat MATCHES "${EXPECT}")
    message(FATAL_ERROR "check_configure.cmake: the configure output does not match '${EXPECT}'")
endif()
string(REPLACE "|" ";" _cache_expect "${CACHE_EXPECT}")
foreach(_re IN LISTS _cache_expect)
    file(STRINGS "${WORK_DIR}/build/CMakeCache.txt" _match REGEX "${_re}")
    if(NOT _match)
        message(FATAL_ERROR "check_configure.cmake: no CMakeCache.txt line matches '${_re}'")
    endif()
endforeach()

if(SECOND_VERSION)
    foreach(_w IN ITEMS lp64 ilp64)
        file(WRITE "${WORK_DIR}/build/openblas-${_w}/blasius-check-marker" "")
    endforeach()
    file(WRITE "${_version_file}" "${SECOND_VERSION}\n")
    execute_process(COMMAND ${CMAKE_COMMAND} "${WORK_DIR}/build"
                    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
    message("---- second configure (exit ${_rc}) ----\n${_out}")
    string(REGEX REPLACE "\n  +" " " _flat "${_out}")
    if(NOT _rc EQUAL 0 OR NOT _flat MATCHES "${SECOND_EXPECT}")
        message(FATAL_ERROR "check_configure.cmake: the second configure failed or does not "
                "match '${SECOND_EXPECT}'")
    endif()
    foreach(_w IN ITEMS lp64 ilp64)
        if(EXISTS "${WORK_DIR}/build/openblas-${_w}/blasius-check-marker")
            message(FATAL_ERROR "check_configure.cmake: the nested ${_w} build tree survived "
                    "the compiler change")
        endif()
    endforeach()
    file(READ "${WORK_DIR}/build/lib/blasius/baseline-build.json" _record)
    string(FIND "${_record}" "${SECOND_VERSION}" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "check_configure.cmake: baseline-build.json does not record "
                "'${SECOND_VERSION}':\n${_record}")
    endif()
    message("second configure: nested builds dropped, build record updated")
endif()

if(BUILD_TARGET)
    execute_process(
        COMMAND ${CMAKE_COMMAND} --build "${WORK_DIR}/build" --target ${BUILD_TARGET}
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "check_configure.cmake: building ${BUILD_TARGET} failed:\n${_out}")
    endif()
    file(GLOB_RECURSE _files "${WORK_DIR}/build/${BUILT_DIR}/build.ninja"
                             "${WORK_DIR}/build/${BUILT_DIR}/flags.make")
    string(REPLACE "|" ";" _built_regexes "${BUILT_REGEX}")
    foreach(_re IN LISTS _built_regexes)
        set(_hit "")
        foreach(_f IN LISTS _files)
            file(STRINGS "${_f}" _match REGEX "${_re}" LIMIT_COUNT 1)
            if(_match)
                set(_hit "${_f}")
                break()
            endif()
        endforeach()
        if(NOT _hit)
            message(FATAL_ERROR "check_configure.cmake: no build file under ${BUILT_DIR} matches "
                    "'${_re}' (searched: ${_files})")
        endif()
        message("${_re}: found in ${_hit}")
    endforeach()
    if(BUILT_ABSENT)
        foreach(_f IN LISTS _files)
            file(STRINGS "${_f}" _match REGEX "${BUILT_ABSENT}" LIMIT_COUNT 1)
            if(_match)
                message(FATAL_ERROR "check_configure.cmake: ${_f} has '${_match}', matching "
                        "BUILT_ABSENT '${BUILT_ABSENT}'")
            endif()
        endforeach()
        message("${BUILT_ABSENT}: absent from ${_files}")
    endif()
    if(BUILT_CONFIG_ABSENT)
        set(_config_h "${WORK_DIR}/build/${BUILT_DIR}/config.h")
        file(STRINGS "${_config_h}" _match REGEX "${BUILT_CONFIG_ABSENT}")
        if(_match)
            message(FATAL_ERROR "check_configure.cmake: ${_config_h} has '${_match}', "
                    "matching '${BUILT_CONFIG_ABSENT}'")
        endif()
        message("${BUILT_CONFIG_ABSENT}: absent from ${_config_h}")
    endif()
endif()
file(REMOVE_RECURSE "${WORK_DIR}")
