/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file test_asm_label.h
 * @brief ASM_LABEL("name"): the `__asm__` text that gives a fixture's function the C symbol `name`.
 *
 * An asm label is taken as written, and Mach-O puts an underscore before every C name.
 */
#ifndef BLASIUS_MGR_TEST_ASM_LABEL_H
#define BLASIUS_MGR_TEST_ASM_LABEL_H

#define ASM_LABEL_STRING_(x) #x
#define ASM_LABEL_STRING(x)  ASM_LABEL_STRING_(x)
#define ASM_LABEL(name)      ASM_LABEL_STRING(__USER_LABEL_PREFIX__) name

#endif
