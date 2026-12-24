# SPDX-License-Identifier: Apache-2.0
#
# ctest script: the LAPACKE Adapter is linked into libblasius (LIB) but none
# of its symbols is exported.
#   cmake -DLIB=<libblasius.so> -DNM=<nm> -P check_not_exported.cmake

include(${CMAKE_CURRENT_LIST_DIR}/../../tests/shared_object.cmake)
so_exports(${LIB} exported)

# Adapter names: renamed LAPACKE functions and Fortran thunks
# (blasius_lpk32_/blasius_lpk64_), its C ABI (blasius_lpk_*), its C++ API,
# and the netlib internals it must never leak under their own spelling.
# (LAPACKE_get/set_nancheck are exported, but by the dispatch stubs.)
set(patterns
    "blasius_lpk"
    "lapacke_adapter"
    "^LAPACKE_(lsame|xerbla)(_64)?$"
    "^LAPACKE_[a-z]+_(trans|nancheck)(_64)?$"
    "^lapack_make_complex"
    "^[sdcz][a-z0-9]+_$"
)
set(bad "")
foreach(line IN LISTS exported)
    if(line MATCHES "^LAPACKE_(get|set)_nancheck(_64)?$")
        continue()
    endif()
    foreach(p IN LISTS patterns)
        if(line MATCHES "${p}")
            list(APPEND bad "${line}")
            break()
        endif()
    endforeach()
endforeach()
if(bad)
    list(JOIN bad "\n  " shown)
    message(FATAL_ERROR "Adapter symbols exported from ${LIB}:\n  ${shown}")
endif()

# The Adapter must actually be in there (as local symbols), or the check above
# proves nothing. Skipped when the library is stripped.
execute_process(COMMAND ${NM} --defined-only ${LIB} OUTPUT_VARIABLE all RESULT_VARIABLE rc)
if(rc EQUAL 0 AND all MATCHES "blasius_lpk")
    foreach(sym blasius_lpk32_LAPACKE_dgesv blasius_lpk64_LAPACKE_dgesv blasius_lpk32_f_dgesv)
        if(NOT all MATCHES " t _?${sym}\n")
            message(FATAL_ERROR "${sym} missing from ${LIB} or not local")
        endif()
    endforeach()
    message(STATUS "Adapter present in ${LIB}, nothing exported")
else()
    message(STATUS "${LIB} has no symbol table; checked exports only")
endif()
