/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file mangled_reg.c
 * @brief A preset-less provider registered through blasius/register_provider.h:
 *        fake_mangled.c, prefix fk_, suffix 64_, ILP64.
 */
#define BLASIUS_PROVIDER_NAME   "fakeblas"
#define BLASIUS_PROVIDER_WIDTH  BLASIUS_WIDTH_ILP64
#define BLASIUS_PROVIDER_PREFIX fk_
#define BLASIUS_PROVIDER_SUFFIX 64_
#include "blasius/register_provider.h"
