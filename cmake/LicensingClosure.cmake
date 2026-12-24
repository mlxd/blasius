# SPDX-License-Identifier: Apache-2.0
#
# The licensing.closure test (label `licensing`). Included
# by Licensing.cmake, inside its test gate.
#
# Reads the dependency closure of the built Shipped baseline, recursively
# (`readelf -d` on ELF, `otool -L` on Mach-O; ext/baseline/closure.cmake), and
# checks it against the deny-list (ext/baseline/lgpl_denylist.txt: libquadmath).
# What counts as "the baseline's files":
#   BLASIUS_BASELINE_LINK=shared    blasius_openblas_<width>, built or prebuilt
#   embedded, shared libblasius     libblasius itself, which carries the baseline
#   embedded, static libblasius     nothing to scan: the baseline is linked into
#                                   the Consumer, whose closure is its own
#   none                            nothing to scan
# BLASIUS_LGPL_DEPS decides the outcome: `warn` and `quiet` pass and report a
# deny-listed library; `refuse` fails if one is found.

set(_closure_files "")
set(_closure_what "no Shipped baseline")
if(BLASIUS_BASELINE_LINK STREQUAL "shared")
    foreach(_w IN ITEMS lp64 ilp64)
        if(TARGET blasius_openblas_${_w})
            list(APPEND _closure_files "$<TARGET_FILE:blasius_openblas_${_w}>")
        endif()
    endforeach()
    set(_closure_what "the shared Shipped baseline")
elseif(BLASIUS_BASELINE_LINK STREQUAL "embedded")
    if(BLASIUS_SHARED)
        list(APPEND _closure_files "$<TARGET_FILE:blasius>")
        set(_closure_what "libblasius with the embedded Shipped baseline")
    else()
        set(_closure_what "the embedded Shipped baseline of a static libblasius (linked into the Consumer)")
    endif()
endif()
if(APPLE)
    set(_closure_format macho)
else()
    set(_closure_format elf)
endif()

string(REPLACE ";" "|" _closure_files_arg "${_closure_files}")
string(REPLACE ";" "|" _closure_dirs_arg "${BLASIUS_BASELINE_CLOSURE_DIRS}")
add_test(NAME licensing.closure
         COMMAND ${CMAKE_COMMAND}
                 "-DLIBRARIES=${_closure_files_arg}" "-DDIRECTORIES=${_closure_dirs_arg}"
                 -DFORMAT=${_closure_format} -DLGPL_POLICY=${BLASIUS_LGPL_DEPS}
                 "-DWHAT=${_closure_what}"
                 -P ${PROJECT_SOURCE_DIR}/ext/baseline/closure.cmake)
set_tests_properties(licensing.closure PROPERTIES LABELS licensing)

# BLASIUS_LGPL_DEPS at configure time (ext/baseline/check_lgpl_deps.cmake): each
# kind of Shipped baseline under each value, configured standalone in a scratch
# directory. The from-source cases configure against an OpenBLAS source tree
# (BLASIUS_TEST_OPENBLAS_SRC, default the baseline cache's) and report Skipped
# without one; Flang and gfortran cases report Skipped without that compiler.
if(UNIX AND NOT APPLE)
    set(BLASIUS_TEST_OPENBLAS_SRC "" CACHE PATH
        "OpenBLAS source tree for the licensing.lgpl_deps tests (default: the baseline cache's)")
    if(NOT BLASIUS_TEST_OPENBLAS_SRC)
        file(GLOB _ob_src_candidates "$ENV{HOME}/.cache/blasius/baseline/src/*/blasius_openblas-src")
        set(_ob_src "")
        if(_ob_src_candidates)
            list(GET _ob_src_candidates 0 _ob_src)
        endif()
    else()
        set(_ob_src "${BLASIUS_TEST_OPENBLAS_SRC}")
    endif()
    set(_real_dir "")
    if(BLASIUS_BASELINE_DIR)
        set(_real_dir "${BLASIUS_BASELINE_DIR}")
    endif()
    foreach(_case IN ITEMS fake-prebuilt fake-gfortran c-lapack flang)
        foreach(_policy IN ITEMS warn quiet refuse)
            add_test(NAME licensing.lgpl_deps.${_case}.${_policy}
                     COMMAND ${CMAKE_COMMAND}
                             -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/ext/baseline
                             -DWORK_DIR=${PROJECT_BINARY_DIR}/licensing/lgpl-${_case}-${_policy}
                             -DGENERATOR=${CMAKE_GENERATOR} -DCC=${CMAKE_C_COMPILER}
                             -DCASE=${_case} -DLGPL_POLICY=${_policy}
                             "-DOPENBLAS_SRC=${_ob_src}" "-DREAL_BASELINE_DIR=${_real_dir}"
                             -P ${PROJECT_SOURCE_DIR}/ext/baseline/check_lgpl_deps.cmake)
            set_tests_properties(licensing.lgpl_deps.${_case}.${_policy} PROPERTIES
                                 LABELS licensing SKIP_REGULAR_EXPRESSION "BLASIUS_SKIP")
        endforeach()
    endforeach()
endif()
