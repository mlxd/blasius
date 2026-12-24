# SPDX-License-Identifier: Apache-2.0
#
# Regenerating the registration objects and their targets twice gives
# byte-identical output: the generator's outputs (sources and
# registration_objects.cmake) match each other and the committed files, and
# each source compiles to the same object bytes twice.
#
#   cmake -DPYTHON=<python >= 3.11> -DSRC_DIR=<source> -DGENERATED_DIR=<build>/generated -DCC=<C compiler>
#         -DWORK=<scratch dir> -P regen_check.cmake
cmake_minimum_required(VERSION 3.24)

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "failed (${rc}): ${ARGN}\n${out}\n${err}")
    endif()
endfunction()

function(same a b what)
    execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files ${a} ${b} RESULT_VARIABLE differs)
    if(differs)
        message(FATAL_ERROR "${what}: ${a} and ${b} differ")
    endif()
endfunction()

file(REMOVE_RECURSE ${WORK})
set(committed ${SRC_DIR}/presets/generated)
foreach(run IN ITEMS a b)
    run(${PYTHON} -I ${SRC_DIR}/tools/gen_presets.py --facts ${SRC_DIR}/presets/providers.toml --output-dir ${WORK}/${run})
endforeach()

file(GLOB_RECURSE outputs RELATIVE ${WORK}/a ${WORK}/a/registration_objects.cmake ${WORK}/a/registration/*.c)
list(LENGTH outputs n)
if(n LESS 2)
    message(FATAL_ERROR "the generator wrote no registration objects")
endif()
foreach(f IN LISTS outputs)
    same(${WORK}/a/${f} ${WORK}/b/${f} "regenerated twice")
    same(${WORK}/a/${f} ${committed}/${f} "regenerated against the committed file")
endforeach()

# Compile each generated source twice, from each regeneration, and compare.
file(GLOB sources RELATIVE ${WORK}/a/registration ${WORK}/a/registration/*.c)
foreach(src IN LISTS sources)
    foreach(run IN ITEMS a b)
        # The same path both times, so nothing path-dependent can differ.
        file(COPY_FILE ${WORK}/${run}/registration/${src} ${WORK}/compile.c)
        run(${CC} -c -O2 -fPIC -I${SRC_DIR}/include -I${GENERATED_DIR}/include
            -I${GENERATED_DIR}/include/blasius ${WORK}/compile.c -o ${WORK}/${src}.${run}.o)
    endforeach()
    same(${WORK}/${src}.a.o ${WORK}/${src}.b.o "object compiled from ${src}")
endforeach()
list(LENGTH sources m)
message("${n} generated files and ${m} compiled objects byte-identical across two regenerations")
