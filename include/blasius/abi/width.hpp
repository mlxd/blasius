/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file abi/width.hpp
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
#ifndef BLASIUS_ABI_WIDTH_HPP
#define BLASIUS_ABI_WIDTH_HPP

// NOLINTBEGIN(performance-enum-size): a C API enum is int-sized, as its C enum is

#include "../blasius_export.h"

// NOLINTNEXTLINE(modernize-concat-nested-namespaces): C++11, the floor for C++ readers of the C headers
namespace blasius {
namespace abi {
/**
 * @brief An index width: which of a routine's two entry points, and which
 *        Slot of a Surface.
 */
enum class width : int {
    lp64 = 0,  /**< 32-bit indices (`blasius_int`). */
    ilp64 = 1, /**< 64-bit indices (`blasius_int64`). */
};
} // namespace abi
} // namespace blasius

// NOLINTEND(performance-enum-size)

#endif /* BLASIUS_ABI_WIDTH_HPP */
