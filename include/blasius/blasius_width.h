/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file blasius_width.h
 * @brief The index-width enum, shared by every Surface (dense and sparse).
 *
 * BLAS and LAPACK pass sizes and indices as integers, and providers ship two
 * builds that differ only in how wide those integers are: LP64 (32-bit `int`)
 * and ILP64 (64-bit). BLASius serves both in one process, each width as its
 * own Slot with its own Active provider (see GLOSSARY.md, "Slot"), so every
 * call that names one width takes a ::blasius_width.
 *
 * The constants are spelled `BLASIUS_WIDTH_*` on purpose: `BLASIUS_ILP64` is
 * the blasius.h switch macro (ADR 0002) and the `BLASIUS_SPARSE_*` names
 * belong to the sparse API and the configuration Slots.
 */
/* Generated from abi/width.hpp by tools/gen_c_headers.py: do not edit (docs/DEVELOPMENT.md). */
#ifndef BLASIUS_WIDTH_H
#define BLASIUS_WIDTH_H

#include "blasius_export.h"

#ifdef __cplusplus
#include "abi/c_enumerator.hpp"
#include "abi/width.hpp"

using blasius_width = ::blasius::abi::width;
constexpr ::blasius::abi::c_enumerator<blasius_width> BLASIUS_WIDTH_LP64(blasius_width::lp64);
constexpr ::blasius::abi::c_enumerator<blasius_width> BLASIUS_WIDTH_ILP64(blasius_width::ilp64);
#else

/**
 * @brief An index width: which of a routine's two entry points, and which
 *        Slot of a Surface.
 */
typedef enum blasius_width {
    BLASIUS_WIDTH_LP64 = 0,  /**< 32-bit indices (`blasius_int`). */
    BLASIUS_WIDTH_ILP64 = 1, /**< 64-bit indices (`blasius_int64`). */
} blasius_width;

#endif

#endif /* BLASIUS_WIDTH_H */
