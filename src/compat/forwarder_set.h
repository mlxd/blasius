/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file forwarder_set.h
 * @brief Selects one forwarder set (BLASIUS_FWD_SET, see forwarder.h) for the table entries that
 *        follow.
 *
 * Deliberately has no include guard: override.c includes it once per set.
 */
#undef BLASIUS_INT
#undef BLASIUS_FWD_ENTRY

/**
 * @def BLASIUS_INT
 * @brief The integer type a table entry's parameters use in the selected set.
 *
 * @def BLASIUS_FWD_ENTRY
 * @brief Expand one table entry into its forwarder: the standard name and the stub it
 *        calls, per the selected set.
 */
#if defined(BLASIUS_FWD_SET) && BLASIUS_FWD_SET == BLASIUS_FWD_SET_LP64
#define BLASIUS_INT                                      blasius_int
#define BLASIUS_FWD_ENTRY(attr, ret, name, params, args) BLASIUS_FWD(attr, ret, name, blasius_##name, params, args)
#elif defined(BLASIUS_FWD_SET) && BLASIUS_FWD_SET == BLASIUS_FWD_SET_ILP64
#define BLASIUS_INT                                      blasius_int64
#define BLASIUS_FWD_ENTRY(attr, ret, name, params, args) BLASIUS_FWD(attr, ret, name, blasius_##name##_64, params, args)
#elif defined(BLASIUS_FWD_SET) && BLASIUS_FWD_SET == BLASIUS_FWD_SET_SUFFIX
#define BLASIUS_INT                                      blasius_int64
#define BLASIUS_FWD_ENTRY(attr, ret, name, params, args) BLASIUS_FWD(attr, ret, name##_64, blasius_##name##_64, params, args)
#elif defined(BLASIUS_FWD_SET)
#error "BLASIUS_FWD_SET must be BLASIUS_FWD_SET_LP64, _ILP64 or _SUFFIX"
#endif
