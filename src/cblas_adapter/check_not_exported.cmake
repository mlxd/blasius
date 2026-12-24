# SPDX-License-Identifier: Apache-2.0
#
# ctest script: the CBLAS Adapter is linked into libblasius (LIB) but none of
# its symbols is exported.
#   cmake -DLIB=<libblasius.so> -DNM=<nm> -P check_not_exported.cmake

include(${CMAKE_CURRENT_LIST_DIR}/../../tests/shared_object.cmake)
so_exports(${LIB} exported)

# Adapter names: everything in namespace blasius::cblas_adapter (the wrapper
# templates, their table and the module API, mangled as 13cblas_adapter), and
# netlib CBLAS's globals and helpers, which the Adapter must never carry.
# (libblasius exports cblas_* itself, but as the dispatch stubs.)
set(patterns
    "13cblas_adapter"
    "^(RowMajorStrg|CBLAS_CallFromC)$"
    "^cblas_xerbla(_64)?$"
    "^[sdcz][a-z0-9]+sub_$"
)
set(bad "")
foreach(line IN LISTS exported)
    foreach(p IN LISTS patterns)
        if(line MATCHES "${p}")
            list(APPEND bad "${line}")
            break()
        endif()
    endforeach()
endforeach()
if(bad)
    list(JOIN bad "\n  " shown)
    message(FATAL_ERROR "CBLAS Adapter symbols exported from ${LIB}:\n  ${shown}")
endif()

# The Adapter must actually be in there (as local symbols), or the check above
# proves nothing. Skipped when the library is stripped.
execute_process(COMMAND ${NM} --defined-only ${LIB} OUTPUT_VARIABLE all RESULT_VARIABLE rc)
if(rc EQUAL 0 AND all MATCHES "13cblas_adapter")
    # The module API, and wrapper instantiations of both widths (cblas_dgemm
    # mangles as 11cblas_dgemm, templated on int (i) and long long (x)).
    foreach(sym "13cblas_adapter5entry" "11cblas_dgemmIi" "11cblas_dgemmIx")
        string(REGEX MATCHALL "[^\n]*${sym}[^\n]*" hits "${all}")
        if(NOT hits)
            message(FATAL_ERROR "no ${sym} symbol in ${LIB}")
        endif()
        foreach(h IN LISTS hits)
            if(NOT h MATCHES " [tTdDbBrRwW] " OR h MATCHES " [TDBRW] ")
                message(FATAL_ERROR "${sym} is not local in ${LIB}: ${h}")
            endif()
        endforeach()
    endforeach()
    message(STATUS "CBLAS Adapter present in ${LIB}, nothing exported")
else()
    message(STATUS "${LIB} has no symbol table; checked exports only")
endif()
