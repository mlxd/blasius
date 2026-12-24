// SPDX-License-Identifier: Apache-2.0
/**
 * @file provider_isolation.hpp
 * @brief The provider load pipeline's isolation steps (ADR 0001, ADR 0003),
 *        wired into Swap prepare.
 *
 *        Linux load sequence, all inside one Swap prepare:
 *
 *            refuse_conflicts -> preload_runtime -> open -> prime -> rebind -> init -> ...
 *              -> detect_thread_control -> refuse_runtime -> ...
 *
 *        - refuse_conflicts: before anything is mapped, refuse the same
 *          provider in both widths when both widths' objects export the same
 *          names. It has its own Status; the old provider stays Active.
 *        - preload_runtime: for a threaded file with no DT_NEEDED on its OpenMP
 *          runtime (ArmPL `_mp`), preload the runtime the preset's
 *          `openmp_family` names with RTLD_GLOBAL before the file is opened;
 *          an LLVM-family preload that a different serving or started
 *          LLVM-family object conflicts with is refused before any dlopen.
 *          See stepPreloadRuntime.
 *        - refuse_runtime: once the thread-control step has measured which
 *          OpenMP runtime object serves the provider, and before anything
 *          can start it, refuse a second LLVM-family runtime object
 *          (two would abort with `OMP: Error #15`); see stepRefuseRuntime.
 *        - open: `dlopen(RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE)`. A provider
 *          already mapped (dynamic link, or a load elsewhere such as a wheel's
 *          RTLD_GLOBAL) is adopted through RTLD_NOLOAD and reported as
 *          BindingMode::DynamicLink.
 *        - prime: the preset's minimal call, so a provider that loads its
 *          layers lazily (MKL) has them mapped before rebinding.
 *        - rebind: targeted rebinding of the objects the load brought in (or,
 *          for an adopted provider, its DT_NEEDED closure). An adopted
 *          provider's exports are also scanned against the other loaded
 *          objects: a collision logs one Warning, or Info when the provider is
 *          in a Consumer's DT_NEEDED, and is reported by slotInfo().
 *        - init: the provider's own guarded initialiser (OpenBLAS
 *          `gotoblas_init`), repairing a constructor hijacked inside dlopen.
 *
 *        The `preload` source (preload_source.hpp) adopts its object like a
 *        dynamic link, never opening one (BindingMode::Preload). While an
 *        unprefixed provider is preloaded, a second unprefixed provider loaded
 *        by path is rebound (primed first where its preset has a prime hook),
 *        or refused where rebinding is unavailable (ADR 0001).
 *
 *        macOS: RTLD_LOCAL is always passed explicitly, a flat-namespace
 *        provider is warned about, and nothing is rebound.
 */
#ifndef BLASIUS_MGR_PROVIDER_ISOLATION_HPP
#define BLASIUS_MGR_PROVIDER_ISOLATION_HPP

#include "dispatch_table.hpp"

namespace blasius::detail {

/** @brief The `refuse_conflicts` prepare step (runs before `open`). */
Outcome stepRefuseConflicts(PrepareContext& ctx);

/** @brief The `preload_runtime` prepare step (runs after `refuse_conflicts`, before `open`). */
Outcome stepPreloadRuntime(PrepareContext& ctx);

/** @brief The body of the `open` prepare step: snapshot, adopt or dlopen. */
Outcome openProvider(PrepareContext& ctx);

/** @brief The `refuse_runtime` prepare step (runs after `detect_thread_control`, before the thread count is applied). */
Outcome stepRefuseRuntime(PrepareContext& ctx);

/** @brief Insert prime, rebind and init after `open`, and refuse_runtime after `detect_thread_control`, in @p table's prepare sequence. */
void installIsolationSteps(DispatchTable& table);

/**
 * @brief Test hook: false turns the refuse_runtime step into a no-op, so a fixture can show the
 *        `OMP: Error #15` the check prevents.
 *
 * Process-wide; defaults to true.
 */
void setRuntimeCheckForTesting(bool enabled);

/**
 * @brief Test hook: false turns the rebind step into a no-op, so a fixture can show what happens
 *        without it.
 *
 * Process-wide; defaults to true.
 */
void setRebindForTesting(bool enabled);

/**
 * @brief Test hook: true makes rebinding answer "unsupported", as on a platform it does not handle,
 *        so the refusal that stands in for it can be exercised.
 *
 * Process-wide; defaults to false.
 */
void setRebindUnsupportedForTesting(bool unsupported);

} // namespace blasius::detail

#endif // BLASIUS_MGR_PROVIDER_ISOLATION_HPP
