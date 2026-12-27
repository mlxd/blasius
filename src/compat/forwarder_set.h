/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file forwarder_set.h
 * @brief Selects one forwarder set (BLASIUS_FWD_SET, see forwarder.h) for the table entries that
 *        follow.
 *
 * Deliberately has no include guard: override.c includes it once per set.
 */
/**
 * @name Forwarder sets
 * @brief The three sets a member or the override source selects with BLASIUS_FWD_SET.
 * @{
 */
#define BLASIUS_FWD_SET_LP64   1 /**< `cblas_dgemm` -> `blasius_cblas_dgemm` */
#define BLASIUS_FWD_SET_ILP64  2 /**< `cblas_dgemm` -> `blasius_cblas_dgemm_64` */
#define BLASIUS_FWD_SET_SUFFIX 3 /**< `cblas_dgemm_64` -> `blasius_cblas_dgemm_64` */
/** @} */

#undef BLASIUS_INT
#undef BLASIUS_FWD_ENTRY
#undef BLASIUS_FWD_FORTRAN_ENTRY

/**
 * @def BLASIUS_INT
 * @brief The integer type a table entry's parameters use in the selected set.
 *
 * @def BLASIUS_FWD_ENTRY
 * @brief Expand one table entry into its forwarder: the standard name and the stub it
 *        calls, per the selected set.
 *
 * @def BLASIUS_FWD_FORTRAN_ENTRY
 * @brief The same for an entry of the Fortran list, whose names end in an underscore.
 */
#if defined(BLASIUS_FWD_SET) && BLASIUS_FWD_SET == BLASIUS_FWD_SET_LP64
#define BLASIUS_INT                                              blasius_int
#define BLASIUS_FWD_ENTRY(attr, ret, name, params, args)         BLASIUS_FWD(attr, ret, name, blasius_##name, params, args)
#define BLASIUS_FWD_FORTRAN_ENTRY(attr, ret, name, params, args) BLASIUS_FWD(attr, ret, name##_, blasius_##name##_, params, args)
#elif defined(BLASIUS_FWD_SET) && BLASIUS_FWD_SET == BLASIUS_FWD_SET_ILP64
#define BLASIUS_INT                                              blasius_int64
#define BLASIUS_FWD_ENTRY(attr, ret, name, params, args)         BLASIUS_FWD(attr, ret, name, blasius_##name##_64, params, args)
#define BLASIUS_FWD_FORTRAN_ENTRY(attr, ret, name, params, args) BLASIUS_FWD(attr, ret, name##_, blasius_##name##_64_, params, args)
#elif defined(BLASIUS_FWD_SET) && BLASIUS_FWD_SET == BLASIUS_FWD_SET_SUFFIX
#define BLASIUS_INT                                              blasius_int64
#define BLASIUS_FWD_ENTRY(attr, ret, name, params, args)         BLASIUS_FWD(attr, ret, name##_64, blasius_##name##_64, params, args)
#define BLASIUS_FWD_FORTRAN_ENTRY(attr, ret, name, params, args) BLASIUS_FWD(attr, ret, name##_64_, blasius_##name##_64_, params, args)
#elif defined(BLASIUS_FWD_SET)
#error "BLASIUS_FWD_SET must be BLASIUS_FWD_SET_LP64, _ILP64 or _SUFFIX"
#endif
