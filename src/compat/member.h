/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file member.h
 * @brief One archive member of libblasius_compat.a, libblasius_fortran.a and their 64-bit
 *        counterparts: a single hidden weak forwarder.
 *
 * CMake generates one tiny source per routine (a copy of the routine's table
 * entry after `#include "member.h"`) and compiles it with
 * `-DBLASIUS_FWD_SET=<set>`, so a Consumer that calls one routine pulls in one
 * member. See forwarder.h for the three sets.
 *
 * Hidden: the forwarder is settled at the Consumer's static link, so it never
 * appears in the Consumer's dynamic symbol table and nothing can capture it.
 * Weak: a strong definition of the same name (a provider archive linked first)
 * wins silently, which is the link-time Bypass of ADR 0002. On Mach-O hidden
 * is private-extern.
 */
#ifndef BLASIUS_COMPAT_MEMBER_H
#define BLASIUS_COMPAT_MEMBER_H

#include "forwarder.h"
#include "forwarder_set.h"

/** @brief Linkage of a member: hidden and weak (see the file comment for why). */
#define BLASIUS_COMPAT_FWD __attribute__((weak, visibility("hidden")))
/** @brief The table's entry macro, here one compat forwarder per entry. */
#define BL_FN(ret, name, params, args) BLASIUS_FWD_ENTRY(BLASIUS_COMPAT_FWD, ret, name, params, args)

/** @brief The same for a row of the Fortran list. Its kinds differ in the stub, and COMPLEX ones in the result (forwarder.h). */
#define BL_FORTRAN_FN(ret, name, params, args) BLASIUS_FWD_FORTRAN_ENTRY(BLASIUS_COMPAT_FWD, ret, name, params, args)
#define BL_FORTRAN_TEXT                        BL_FORTRAN_FN
#define BL_FORTRAN_INFO                        BL_FORTRAN_FN

#endif /* BLASIUS_COMPAT_MEMBER_H */
