// SPDX-License-Identifier: Apache-2.0
/**
 * @file unserved_stubs.hpp
 * @brief The stub an Unserved LAPACKE or Fortran LAPACK routine's symbol-table entry takes.
 *
 * An Unserved routine is one neither the Active provider nor the Baseline
 * provider serves (GLOSSARY.md). For a LAPACKE routine that returns
 * `lapack_int`, a call returns BLASIUS_LAPACK_INFO_UNSERVED instead of
 * aborting (ADR 0008). The stub that does
 * it has the routine's own signature, reads and writes no argument, and is
 * stored in the entry like any provider pointer, so later calls are a plain
 * call and log nothing.
 *
 * The stubs are generated from include/blasius/lapacke_functions.inc by
 * tools/gen_unserved_stubs.py (generated/unserved_stubs.inc).
 *
 * A Fortran routine with an INFO argument reports the same value through that
 * argument. Its stub needs only the argument's position and width, so routines
 * share one per position and width.
 */
#ifndef BLASIUS_MGR_UNSERVED_STUBS_HPP
#define BLASIUS_MGR_UNSERVED_STUBS_HPP

#include "provider_config.hpp"
#include "routine_index.hpp"

namespace blasius::detail {

/**
 * @brief The typed Unserved stub for `routine` at `width`.
 * @return The stub, or null for a routine with no `info` channel to report through: every CBLAS
 *         routine and the LAPACKE entries that return a float, `void` or `int`. An Unserved call to
 *         one of those aborts.
 */
void* unservedStub(DenseRoutine routine, config::IndexWidth width);

/**
 * @brief The Unserved stub for a Fortran routine: sets INFO, an integer of `width`, to
 *        BLASIUS_LAPACK_INFO_UNSERVED and returns, with no other argument read or written.
 * @return The stub, or null for a routine with no INFO argument to set, whose Unserved call aborts.
 */
void* unservedStub(FortranRoutine routine, config::IndexWidth width);

} // namespace blasius::detail

#endif // BLASIUS_MGR_UNSERVED_STUBS_HPP
