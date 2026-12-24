# SPDX-License-Identifier: Apache-2.0
#
# Link one reference LAPACK test driver against one width of the Shipped
# baseline (cmake -P script, ELF only).
#
# The drivers are Fortran programs that call plain `dgemm_`, `dgetrf_`, ...,
# while the baseline exports only `blasius_<width>_dgemm_`, ... (ADR 0006).
# So the driver's object code is rewritten, not the library:
#
#   1. Partial-link the driver's main object with its test archive (the
#      driver's own code; defines its own `xerbla_` and `ilaenv_`).
#   2. Rename every still-undefined name that the baseline exports to its
#      prefixed form (objcopy --redefine-syms). Names the driver defines
#      itself are not touched.
#   3. Partial-link the TMGLIB archive (test matrix generators, built from the
#      netlib MATGEN sources) to supply what the baseline lacks, then rename
#      again, because those members call the library too. A generator the
#      baseline does export (dlatms, dlagge, ...) is therefore run from the
#      baseline, not from the sources.
#   4. Everything the driver needs by plain name that the baseline does not
#      export is absent from it. That set is written to OUTPUT.absent. Whatever
#      the TMGLIB sources do not supply either gets a stub that prints its
#      name and exits.
#   5. Link the driver, the stubs, and a small shim that routes the baseline's
#      error handler to the driver's own `xerbla_` (the driver checks the error
#      exits through it), against the shared baseline.
#
# Variables: SUBSTITUTES (;-list of routines the shim supplies instead of the
# baseline, see xerbla_shim.c and known_broken.txt), FC, CC, NM, OBJCOPY, MAIN_OBJECT, ARCHIVE, TMG_ARCHIVE, LIBRARY,
# PREFIX, BLASINT (C type of the width's integer), OUTPUT, SHIM_SOURCE,
# WORK_DIR, COMPILE_FLAGS (optional, for the C stubs and shim), LINK_FLAGS
# (optional).

cmake_minimum_required(VERSION 3.18)

foreach(_v FC CC NM OBJCOPY MAIN_OBJECT ARCHIVE TMG_ARCHIVE LIBRARY PREFIX BLASINT
           OUTPUT SHIM_SOURCE WORK_DIR)
    if(NOT ${_v})
        message(FATAL_ERROR "link_driver.cmake: ${_v} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

function(_run)
    execute_process(COMMAND ${ARGV} RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    if(NOT _rc EQUAL 0)
        string(REPLACE ";" " " _cmd "${ARGV}")
        message(FATAL_ERROR "link_driver.cmake: failed (${_rc}): ${_cmd}\n${_out}\n${_err}")
    endif()
    set(_run_out "${_out}" PARENT_SCOPE)
endfunction()

# Names the baseline exports, without the width prefix.
_run("${NM}" -D --defined-only -P "${LIBRARY}")
string(REGEX MATCHALL "[^\n]+" _lines "${_run_out}")
foreach(_l IN LISTS _lines)
    if(_l MATCHES "^${PREFIX}([^ ]+) ")
        set("_api_${CMAKE_MATCH_1}" 1)
    endif()
endforeach()
# Routines the gate does not take from the baseline (see SUBSTITUTES above).
foreach(_n IN LISTS SUBSTITUTES)
    unset("_api_${_n}")
endforeach()

# Rename the undefined, exported names of IN into OUT.
function(_rename in out tag)
    _run("${NM}" -g --undefined-only -P "${in}")
    string(REGEX MATCHALL "[^\n]+" _lines "${_run_out}")
    set(_map "")
    foreach(_l IN LISTS _lines)
        if(_l MATCHES "^([^ ]+) U")
            set(_name "${CMAKE_MATCH_1}")
            if(DEFINED "_api_${_name}")
                string(APPEND _map "${_name} ${PREFIX}${_name}\n")
            endif()
        endif()
    endforeach()
    file(WRITE "${WORK_DIR}/${tag}.map" "${_map}")
    _run("${OBJCOPY}" "--redefine-syms=${WORK_DIR}/${tag}.map" "${in}" "${out}")
endfunction()

# -u: the driver's xerbla_ is only called through the shim, which is linked later.
# The partial links go through the C compiler driver: LLVM Flang's rejects -r and -u.
_run(${CC} ${COMPILE_FLAGS} -r -nostdlib -u xerbla_ -o "${WORK_DIR}/c1.o" "${MAIN_OBJECT}" "${ARCHIVE}")
_rename("${WORK_DIR}/c1.o" "${WORK_DIR}/c2.o" rename1)
_run(${CC} ${COMPILE_FLAGS} -r -nostdlib -o "${WORK_DIR}/c3.o" "${WORK_DIR}/c2.o" "${TMG_ARCHIVE}")
_rename("${WORK_DIR}/c3.o" "${WORK_DIR}/c4.o" rename2)

# Absent from the baseline: what the driver still needs by plain name once
# everything the baseline exports has been renamed (c2.o), because it is not
# among the exports. Fortran routine names are lower case with one trailing
# underscore; everything else (libc, libm, libgfortran) is the link's
# business. The TMGLIB archive supplies some; the rest (_missing) gets stubs.
function(_undefined_routines object out)
    _run("${NM}" -g --undefined-only -P "${object}")
    string(REGEX MATCHALL "[^\n]+" _lines "${_run_out}")
    set(_names "")
    foreach(_l IN LISTS _lines)
        if(_l MATCHES "^([a-z][a-z0-9_]*_) U" AND NOT _l MATCHES "^${PREFIX}")
            if(NOT "${CMAKE_MATCH_1}" IN_LIST SUBSTITUTES)
                list(APPEND _names "${CMAKE_MATCH_1}")
            endif()
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _names)
    list(SORT _names)
    set(${out} "${_names}" PARENT_SCOPE)
endfunction()
_undefined_routines("${WORK_DIR}/c2.o" _absent)
_undefined_routines("${WORK_DIR}/c4.o" _missing)

set(_stub_objects "")
if(_missing)
    # The tag is split so reuse lint doesn't read this line as this file's licence.
    string(CONCAT _stub "// SPDX-" "License-Identifier: Apache-2.0\n#include <stdio.h>\n#include <unistd.h>\n")
    foreach(_a IN LISTS _missing)
        string(APPEND _stub
            "void ${_a}(void) {\n"
            "    static const char m[] = \"blasius lapack gate: ${_a} is absent from the Shipped baseline\\n\";\n"
            "    (void)write(2, m, sizeof m - 1);\n"
            "    _exit(87);\n"
            "}\n")
    endforeach()
    file(WRITE "${WORK_DIR}/stubs.c" "${_stub}")
    _run(${CC} ${COMPILE_FLAGS} -O0 -c "${WORK_DIR}/stubs.c" -o "${WORK_DIR}/stubs.o")
    set(_stub_objects "${WORK_DIR}/stubs.o")
endif()
string(REPLACE ";" "\n" _absent_text "${_absent}")
if(_absent)
    string(APPEND _absent_text "\n")
endif()
file(WRITE "${OUTPUT}.absent" "${_absent_text}")

_run(${CC} ${COMPILE_FLAGS} -O1 -c "${SHIM_SOURCE}"
     "-DBLASINT=${BLASINT}"
     "-DSET_XERBLA=${PREFIX}openblas_set_xerbla"
     -o "${WORK_DIR}/shim.o")

get_filename_component(_libdir "${LIBRARY}" DIRECTORY)
_run(${FC} ${LINK_FLAGS} -o "${OUTPUT}.tmp" "${WORK_DIR}/c4.o" ${_stub_objects}
     "${WORK_DIR}/shim.o" "${LIBRARY}" "-Wl,-rpath,${_libdir}" -lm)
file(RENAME "${OUTPUT}.tmp" "${OUTPUT}")
list(LENGTH _absent _n)
list(LENGTH _missing _nm)
message(STATUS "link_driver.cmake: ${OUTPUT} linked; ${_n} routines absent from the baseline, ${_nm} of them unresolved (stubbed)")
