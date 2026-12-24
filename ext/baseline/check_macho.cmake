# SPDX-License-Identifier: Apache-2.0
#
# Test (cmake -P): the Mach-O branch of rename.cmake, as far as a Linux host
# allows. Apple's ld (which runs the -alias_list / -exported_symbols_list step)
# exists only on macOS, so this builds a small arm64 Mach-O archive with clang,
# runs rename.cmake up to its lists, and applies the rename list to the archive
# with llvm-objcopy (its --redefine-syms format matches ld's -alias_list).
# The full link runs wherever the baseline is built on macOS.
#
# Variables: CLANG, LLVM_AR, LLVM_NM, LLVM_OBJCOPY, OPENBLAS_SOURCE_DIR,
# RENAME_SCRIPT, WORK_DIR.

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

# Stand-ins for an OpenBLAS archive: API names plus internals that must not
# be exported.
file(WRITE "${WORK_DIR}/fake.c" [=[
double cblas_ddot(int n, const double *x, int incx, const double *y, int incy) { return 0; }
double ddot_(const int *n, const double *x, const int *incx, const double *y, const int *incy) { return 0; }
int LAPACKE_dgesv(int l, int n, int r, double *a, int lda, int *p, double *b, int ldb) { return 0; }
void openblas_set_num_threads(int n) {}
int gotoblas_internal_state;
void dgemm_kernel_NEOVERSEN1(void) {}
]=])

function(_run)
    execute_process(COMMAND ${ARGV} RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "failed (${_rc}): ${ARGV}\n${_out}\n${_err}")
    endif()
    set(_run_out "${_out}" PARENT_SCOPE)
endfunction()

_run("${CLANG}" --target=arm64-apple-macos11 -c "${WORK_DIR}/fake.c" -o "${WORK_DIR}/fake.o")
_run("${LLVM_AR}" rcs "${WORK_DIR}/libopenblas.a" "${WORK_DIR}/fake.o")
_run("${CMAKE_COMMAND}" -DFORMAT=MACHO "-DARCHIVE=${WORK_DIR}/libopenblas.a"
     "-DOUTPUT=${WORK_DIR}/out.o" -DPREFIX=blasius_lp64_
     "-DOPENBLAS_SOURCE_DIR=${OPENBLAS_SOURCE_DIR}" "-DCC=${CLANG}" "-DNM=${LLVM_NM}"
     -DLISTS_ONLY=ON -P "${RENAME_SCRIPT}")

file(READ "${WORK_DIR}/out.rename/rename.txt" _rename)
file(READ "${WORK_DIR}/out.rename/keep.txt" _keep)
foreach(_line IN ITEMS "_cblas_ddot _blasius_lp64_cblas_ddot" "_ddot_ _blasius_lp64_ddot_"
                       "_LAPACKE_dgesv _blasius_lp64_LAPACKE_dgesv"
                       "_openblas_set_num_threads _blasius_lp64_openblas_set_num_threads")
    string(FIND "${_rename}" "${_line}\n" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "alias list lacks '${_line}':\n${_rename}")
    endif()
endforeach()
if(_rename MATCHES "gotoblas|kernel" OR _keep MATCHES "gotoblas|kernel")
    message(FATAL_ERROR "internal symbols reached the export lists:\n${_rename}\n${_keep}")
endif()
string(REGEX MATCHALL "[^\n]+" _keep_lines "${_keep}")
list(LENGTH _keep_lines _nkeep)
if(NOT _nkeep EQUAL 4)
    message(FATAL_ERROR "expected 4 exported names, got ${_nkeep}:\n${_keep}")
endif()

# Apply the alias list with LLVM's Mach-O objcopy and confirm the new names.
_run("${LLVM_OBJCOPY}" "--redefine-syms=${WORK_DIR}/out.rename/rename.txt"
     "${WORK_DIR}/libopenblas.a" "${WORK_DIR}/librenamed.a")
_run("${LLVM_NM}" -g --defined-only -P "${WORK_DIR}/librenamed.a")
foreach(_name IN LISTS _keep_lines)
    string(FIND "${_run_out}" "${_name} " _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "renamed Mach-O archive lacks ${_name}:\n${_run_out}")
    endif()
endforeach()
message(STATUS "Mach-O rename lists: 4 API names, internals excluded, applied by llvm-objcopy")
