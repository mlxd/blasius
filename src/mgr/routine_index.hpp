// SPDX-License-Identifier: Apache-2.0
/**
 * @file routine_index.hpp
 * @brief Dense routine index: one dense number per dispatched routine of the
 *        dense Surface (CBLAS, then LAPACKE), in `.inc` order.
 *
 * Stubs index a provider's symbol table with it, so the hot path never
 * hashes or compares a name. The enum and the name table are generated
 * from the same CBLAS and LAPACKE tables as the stubs
 * (generated/dense_routines.hpp, tools/gen_dense_cpp.py), so they cannot
 * drift from the stubs that use them; lint.codegen checks they are current.
 *
 * The Fortran entry points have an index of their own, FortranRoutine, into a
 * separate array of the same symbol table (ADR 0014).
 */
#ifndef BLASIUS_MGR_ROUTINE_INDEX_HPP
#define BLASIUS_MGR_ROUTINE_INDEX_HPP
#include <cstddef>
#include <optional>
#include <string_view>

// DenseRoutine, kCblasRoutineCount, kRoutineNames and kDenseRoutineCount, generated from the
// CBLAS and LAPACKE tables by tools/gen_dense_cpp.py.
#include "generated/dense_routines.hpp"
// FortranRoutine, kFortranRoutines and kFortranRoutineCount, generated from Reference-LAPACK by
// tools/gen_fortran_names.py.
#include "generated/fortran_routines.hpp"

namespace blasius::detail {

/** @brief Whether `routine` is on the CBLAS Surface (the rest of the dense Surface is LAPACKE). */
constexpr bool onCblasSurface(DenseRoutine routine) { return static_cast<std::size_t>(routine) < kCblasRoutineCount; }

/** @brief Canonical base name of a routine, the input to Symbol mangling. */
const char* routineName(DenseRoutine routine);

/** @brief Name of a Fortran routine (`dgemm`), the input to Fortran Symbol mangling. */
constexpr const char* routineName(FortranRoutine routine) { return kFortranRoutines[static_cast<std::size_t>(routine)].name.data(); }

/**
 * @brief Routine for a canonical base name, or nullopt for a name that is not a dispatched dense
 *        routine.
 *
 * Off the hot path (hash lookup).
 */
std::optional<DenseRoutine> findDenseRoutine(std::string_view base_name);

} // namespace blasius::detail

#endif // BLASIUS_MGR_ROUTINE_INDEX_HPP
