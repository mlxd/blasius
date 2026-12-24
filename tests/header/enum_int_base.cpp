// SPDX-License-Identifier: Apache-2.0
/**
 * @file enum_int_base.cpp
 * @brief Every public C enum has the fixed underlying type `int` under C++.
 *
 * Under C++ each C enum name is its C++ definition, an `enum class … : int` (include/blasius/abi/),
 * so every int is a valid value of the enum and a C++ caller's `static_cast`
 * of an out-of-range int is well-defined (BLASius answers it with `BAD_VALUE` / `INVALID_ARG`).
 * The check is the compile: one `static_assert` per enum.
 *
 * The list below must name every enum in the headers under include/blasius/:
 * check_public_enums.py fails when one is missing here or in enum_size_c.c, the C11 half of
 * this check. An enum with no name in C (the `BLASIUS_LAPACK_INFO_BASE` constant) is a
 * `constexpr int` under C++, named by `decltype` of its enumerator.
 */
#include <type_traits>

#include "blasius/blasius.h"
#include "blasius/blasius_sparse.h"

namespace {

/** @brief Whether @p E's underlying type is exactly `int`. */
template <class E>
constexpr bool int_based = std::is_same_v<std::underlying_type_t<E>, int>;

/** @brief Whether @p T, the type of a constant, is `int`, as its C enumerator is. */
template <class T>
constexpr bool int_constant = std::is_same_v<std::remove_cv_t<T>, int>;

} // namespace

// blasius_config.h
static_assert(int_based<blasius_slot>);
static_assert(int_based<blasius_field>);
static_assert(int_based<blasius_on_missing>);
static_assert(int_based<blasius_sparse_on_missing>);
static_assert(int_based<blasius_fortran_unserved>);
static_assert(int_based<blasius_nancheck>);
static_assert(int_based<blasius_row_major>);
static_assert(int_based<blasius_load>);
static_assert(int_based<blasius_preload>);
static_assert(int_based<blasius_source>);
static_assert(int_based<blasius_shadow_reason>);
static_assert(int_based<blasius_log_level>);
static_assert(int_based<blasius_log_event>);
// blasius_lapack_info.h
static_assert(int_constant<decltype(BLASIUS_LAPACK_INFO_BASE)>);
static_assert(int_based<blasius_lapack_info>);
static_assert(int_based<blasius_lapack_info_kind>);
// blasius_provider_spec.h
static_assert(int_based<blasius_binding>);
static_assert(int_based<blasius_lapacke>);
static_assert(int_based<blasius_omp>);
static_assert(int_based<blasius_threading>);
static_assert(int_based<blasius_fortran_returns>);
static_assert(int_based<blasius_cblas>);
static_assert(int_based<blasius_backend>);
// blasius_runtime.h
static_assert(int_based<blasius_thread_control>);
static_assert(int_based<blasius_thread_control_kind>);
static_assert(int_based<blasius_route>);
// blasius_sparse.h
static_assert(int_based<blasius_sparse_status>);
static_assert(int_based<blasius_sparse_op>);
static_assert(int_based<blasius_sparse_layout>);
static_assert(int_based<blasius_sparse_format>);
static_assert(int_based<blasius_sparse_dtype>);
static_assert(int_based<blasius_sparse_kind>);
static_assert(int_based<blasius_sparse_fill>);
static_assert(int_based<blasius_sparse_diag>);
static_assert(int_based<blasius_sparse_task>);
// blasius_status.h
static_assert(int_based<blasius_status>);
// blasius_width.h
static_assert(int_based<blasius_width>);

int main() { return 0; }
