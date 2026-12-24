/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file enum_size_c.c
 * @brief The C11 half of the enum check: every public C header still compiles
 *        as strict C11, and every public C enum is still int-sized.
 *
 * The generated C headers declare plain C11 enums; the fixed `int` type exists only under C++,
 * where each is its `enum class … : int` definition (enum_int_base.cpp). Built with `-std=c11 -pedantic-errors`. The list
 * must name every enum in the headers under include/blasius/ (check_public_enums.py); the
 * unnamed `BLASIUS_LAPACK_INFO_BASE` enum is named by its enumerator, which C types as int.
 */
#include "blasius/blasius.h"
#include "blasius/blasius_config.h"
#include "blasius/blasius_export.h"
#include "blasius/blasius_lapack_info.h"
#include "blasius/blasius_provider_spec.h"
#include "blasius/blasius_runtime.h"
#include "blasius/blasius_sparse.h"
#include "blasius/blasius_status.h"
#include "blasius/blasius_types.h"
#include "blasius/blasius_width.h"

/* blasius_config.h */
_Static_assert(sizeof(blasius_slot) == sizeof(int), "blasius_slot is int-sized");
_Static_assert(sizeof(blasius_field) == sizeof(int), "blasius_field is int-sized");
_Static_assert(sizeof(blasius_on_missing) == sizeof(int), "blasius_on_missing is int-sized");
_Static_assert(sizeof(blasius_sparse_on_missing) == sizeof(int), "blasius_sparse_on_missing is int-sized");
_Static_assert(sizeof(blasius_fortran_unserved) == sizeof(int), "blasius_fortran_unserved is int-sized");
_Static_assert(sizeof(blasius_nancheck) == sizeof(int), "blasius_nancheck is int-sized");
_Static_assert(sizeof(blasius_row_major) == sizeof(int), "blasius_row_major is int-sized");
_Static_assert(sizeof(blasius_load) == sizeof(int), "blasius_load is int-sized");
_Static_assert(sizeof(blasius_preload) == sizeof(int), "blasius_preload is int-sized");
_Static_assert(sizeof(blasius_source) == sizeof(int), "blasius_source is int-sized");
_Static_assert(sizeof(blasius_shadow_reason) == sizeof(int), "blasius_shadow_reason is int-sized");
_Static_assert(sizeof(blasius_log_level) == sizeof(int), "blasius_log_level is int-sized");
_Static_assert(sizeof(blasius_log_event) == sizeof(int), "blasius_log_event is int-sized");
/* blasius_lapack_info.h */
_Static_assert(sizeof(BLASIUS_LAPACK_INFO_BASE) == sizeof(int), "BLASIUS_LAPACK_INFO_BASE is an int");
_Static_assert(sizeof(blasius_lapack_info) == sizeof(int), "blasius_lapack_info is int-sized");
_Static_assert(sizeof(blasius_lapack_info_kind) == sizeof(int), "blasius_lapack_info_kind is int-sized");
/* blasius_provider_spec.h */
_Static_assert(sizeof(blasius_binding) == sizeof(int), "blasius_binding is int-sized");
_Static_assert(sizeof(blasius_lapacke) == sizeof(int), "blasius_lapacke is int-sized");
_Static_assert(sizeof(blasius_omp) == sizeof(int), "blasius_omp is int-sized");
_Static_assert(sizeof(blasius_threading) == sizeof(int), "blasius_threading is int-sized");
_Static_assert(sizeof(blasius_fortran_returns) == sizeof(int), "blasius_fortran_returns is int-sized");
_Static_assert(sizeof(blasius_cblas) == sizeof(int), "blasius_cblas is int-sized");
_Static_assert(sizeof(blasius_backend) == sizeof(int), "blasius_backend is int-sized");
/* blasius_runtime.h */
_Static_assert(sizeof(blasius_thread_control) == sizeof(int), "blasius_thread_control is int-sized");
_Static_assert(sizeof(blasius_thread_control_kind) == sizeof(int), "blasius_thread_control_kind is int-sized");
_Static_assert(sizeof(blasius_route) == sizeof(int), "blasius_route is int-sized");
/* blasius_sparse.h */
_Static_assert(sizeof(blasius_sparse_status) == sizeof(int), "blasius_sparse_status is int-sized");
_Static_assert(sizeof(blasius_sparse_op) == sizeof(int), "blasius_sparse_op is int-sized");
_Static_assert(sizeof(blasius_sparse_layout) == sizeof(int), "blasius_sparse_layout is int-sized");
_Static_assert(sizeof(blasius_sparse_format) == sizeof(int), "blasius_sparse_format is int-sized");
_Static_assert(sizeof(blasius_sparse_dtype) == sizeof(int), "blasius_sparse_dtype is int-sized");
_Static_assert(sizeof(blasius_sparse_kind) == sizeof(int), "blasius_sparse_kind is int-sized");
_Static_assert(sizeof(blasius_sparse_fill) == sizeof(int), "blasius_sparse_fill is int-sized");
_Static_assert(sizeof(blasius_sparse_diag) == sizeof(int), "blasius_sparse_diag is int-sized");
_Static_assert(sizeof(blasius_sparse_task) == sizeof(int), "blasius_sparse_task is int-sized");
/* blasius_status.h */
_Static_assert(sizeof(blasius_status) == sizeof(int), "blasius_status is int-sized");
/* blasius_width.h */
_Static_assert(sizeof(blasius_width) == sizeof(int), "blasius_width is int-sized");

int main(void) { return 0; }
