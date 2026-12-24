# SPDX-License-Identifier: Apache-2.0
#
# Corrections to the pinned OpenBLAS source, for defects its release still has.
#
#   _blasius_fix_openblas_source(<out-var> <source> <work>)
#
# Sets <out-var> to the source tree the nested builds use. <source> can be the
# user's own folder (BLASIUS_OPENBLAS_SRC) or a cache other builds share, so it
# is never written to: <work> becomes a tree of symbolic links to it, in which
# only the corrected file is a real one. A <source> without the defect is
# returned as it is. test_gemmtr.c checks the result in the built libraries.
#
# The correction: interface/CMakeLists.txt builds ?gemmtr, the Reference BLAS
# name of ?gemmt, from gemm.c, so ?gemmtr_ and cblas_?gemmtr reject or misread
# their arguments. It is OpenBLAS's own fix, one line, from commit
# e1e6cae789c354c081741dc9588d910b0976ca89 (BSD-3-Clause, like the file it
# changes); 0.3.34 and older releases do not have it. Once the pinned release
# does, this file can go.

function(_blasius_fix_openblas_source out source work)
    set(_file interface/CMakeLists.txt)
    set(_wrong [[GenerateNamedObjects("gemm.c" "RNAME" "gemmtr" ${CBLAS_FLAG})]])
    set(_right [[GenerateNamedObjects("gemmt.c" "RNAME" "gemmtr" ${CBLAS_FLAG})]])

    file(READ "${source}/${_file}" _text)
    string(FIND "${_text}" "${_wrong}" _at)
    if(_at EQUAL -1)
        set(${out} "${source}" PARENT_SCOPE)
        return()
    endif()
    string(REPLACE "${_wrong}" "${_right}" _text "${_text}")

    # Links left from an earlier configure may name files that are gone.
    file(GLOB _old LIST_DIRECTORIES true "${work}/*" "${work}/interface/*")
    foreach(_path IN LISTS _old)
        if(IS_SYMLINK "${_path}")
            file(REMOVE "${_path}")
        endif()
    endforeach()
    file(MAKE_DIRECTORY "${work}/interface")
    file(GLOB _entries LIST_DIRECTORIES true RELATIVE "${source}" "${source}/*" "${source}/interface/*")
    list(REMOVE_ITEM _entries interface ${_file})
    foreach(_entry IN LISTS _entries)
        file(CREATE_LINK "${source}/${_entry}" "${work}/${_entry}" SYMBOLIC)
    endforeach()

    # Written only when it changes: a newer file makes the nested builds configure again.
    set(_old_text "")
    if(EXISTS "${work}/${_file}")
        file(READ "${work}/${_file}" _old_text)
    endif()
    if(NOT _old_text STREQUAL _text)
        file(WRITE "${work}/${_file}" "${_text}")
    endif()
    message(STATUS "Shipped baseline: OpenBLAS's ?gemmtr corrected in ${work} (openblas_fixes.cmake)")
    set(${out} "${work}" PARENT_SCOPE)
endfunction()
