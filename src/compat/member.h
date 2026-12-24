/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file member.h
 * @brief One archive member of libblasius_compat.a / libblasius_compat64.a: a single hidden weak
 *        trampoline.
 *
 * CMake generates one tiny source per routine (a copy of the routine's table
 * entry after `#include "member.h"`) and compiles it with
 * `-DBLASIUS_FWD_SET=<set>`, so a Consumer that calls one routine pulls in one
 * member. See forwarder.h for the three sets.
 *
 * Hidden: the trampoline is settled at the Consumer's static link, so it never
 * appears in the Consumer's dynamic symbol table and nothing can capture it.
 * Weak: a strong definition of the same name (a provider archive linked first)
 * wins silently, which is the link-time Bypass of ADR 0002. On Mach-O hidden
 * is private-extern.
 */
#ifndef BLASIUS_COMPAT_MEMBER_H
#define BLASIUS_COMPAT_MEMBER_H

#include "forwarder.h"
#include "forwarder_set.h"

/** @brief Linkage of a compat member: hidden and weak (see the file comment for why). */
#define BLASIUS_COMPAT_FWD __attribute__((weak, visibility("hidden")))
/** @brief The table's entry macro, here one compat forwarder per entry. */
#define BL_FN(ret, name, params, args) BLASIUS_FWD_ENTRY(BLASIUS_COMPAT_FWD, ret, name, params, args)

#endif /* BLASIUS_COMPAT_MEMBER_H */
