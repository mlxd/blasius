// SPDX-License-Identifier: Apache-2.0
/**
 * @file thread_control.hpp
 * @brief The thread endpoint's machinery: a provider's thread-control family, the setters it needs,
 *        and the per-thread re-apply hook (docs/CONFIGURATION.md "Thread control").
 *
 * BLASius keeps one **requested count** N for the process. A provider honours a count in one of
 * two scopes: process-wide (OpenBLAS pthreads, MKL INTEL and GNU: one call when N is set or a
 * provider is published) or per calling thread (OpenMP-served providers, AOCL, Accelerate: the
 * setter changes only the thread that calls it). The per-thread families would silently ignore N
 * on any thread that never called the setter, so BLASius re-applies it there: a process-wide
 * **generation** is bumped whenever N changes, a Swap publishes, or a `fork()` child starts, and
 * each stub call compares it with a thread-local copy before dispatch. A match costs one TLS read
 * and a compare (+1.8 to 2.4 ns with the default TLS model); a mismatch calls
 * syncThreadCount() once per thread per generation.
 *
 * The family is the preset's `thread_control` fact (presets/providers.toml), not a symbol probe.
 * Two facts the preset cannot state are read from the provider at prepare: OpenBLAS's build model
 * (`openblas_get_parallel`: sequential, pthreads or OpenMP, since distribution builds vary), and
 * MKL's threading layer (INTEL, GNU, TBB or sequential, chosen by MKL at run time). A provider
 * loaded by path with no preset keeps the symbol probe it always had.
 *
 * Calls through a looked-up pointer (blasius_lookup, a pinned Adapter entry) skip the hook, as ADR
 * 0005 documents; so does a provider the Consumer calls directly.
 */
#ifndef BLASIUS_MGR_THREAD_CONTROL_HPP
#define BLASIUS_MGR_THREAD_CONTROL_HPP
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "provider_config.hpp"

namespace blasius {

/**
 * @brief The thread-control family of a provider.
 *
 * It names the setters BLASius calls, not the library: an OpenMP-built OpenBLAS is OpenMP, never
 * OpenBLAS (its `openblas_set_num_threads` is a no-op, or hangs inside a Consumer's parallel
 * region on 0.3.34).
 */
enum class ThreadControlKind : std::uint8_t {
    Unknown,    /**< not probed yet, or no Active provider */
    None,       /**< nothing to control: sequential, MKL TBB, `serial` baseline, or no control API */
    OpenBLAS,   /**< openblas_set_num_threads (provider-mangled), process-wide */
    MKL,        /**< MKL_Set_Num_Threads, process-wide (INTEL and GNU layers) */
    OpenMP,     /**< omp_set_num_threads on the serving runtime, per calling thread */
    Aocl,       /**< bli_thread_set_num_threads, then bli_..._local and fla_thread_set_num_threads per thread */
    Accelerate, /**< BLASSetThreading per calling thread: single or multi, never a count */
};

/** @brief What a Slot's provider does with a requested count. */
enum class ThreadControlMode : std::uint8_t {
    None,  /**< ignores it */
    Count, /**< honours N */
    OnOff, /**< Accelerate: N == 1 is single-threaded, N > 1 is "Accelerate's choice" */
};

namespace detail {

/**
 * @brief The setters of one provider, found at prepare. Written before the table is published and
 *        read-only after.
 */
struct ThreadControlState {
    ThreadControlKind kind{ThreadControlKind::Unknown};
    ThreadControlMode mode{ThreadControlMode::None};
    void (*process_set)(int){nullptr};   /**< once per set and publish: OpenBLAS, MKL, AOCL's bli_thread_set_num_threads */
    void (*thread_set)(int){nullptr};    /**< on each calling thread: omp_set_num_threads, or AOCL's bli_..._local */
    void (*thread_set2)(int){nullptr};   /**< on each calling thread, after thread_set: AOCL's fla_thread_set_num_threads */
    int (*thread_get2)(){nullptr};       /**< called before thread_set2 (libflame drops the first set on a cold thread) */
    int (*accelerate_set)(int){nullptr}; /**< BLASSetThreading */
    int (*get)(){nullptr};               /**< the provider's own count as the calling thread sees it; diagnostics only */
    std::string serving_runtime;         /**< path of the OpenMP runtime object that serves the provider; empty when none */
    const void* serving_base{nullptr};   /**< where that object is mapped (`dli_fbase`); null when none */

    /** @brief Whether the family needs a call on each calling thread. */
    [[nodiscard]] bool perThread() const { return thread_set != nullptr || accelerate_set != nullptr; }
};

/** @brief Call the process-wide setter, if the family has one. */
void applyProcessWide(const ThreadControlState& tc, int count);

/** @brief Call the per-thread setters on the calling thread, if the family has any. */
void applyOnThisThread(const ThreadControlState& tc, int count);

/**
 * @brief The Accelerate setting for a count: N == 1 is single-threaded, anything else multi.
 *
 * `BLASSetThreading` takes `BLAS_THREADING_MULTI_THREADED` (0) or `BLAS_THREADING_SINGLE_THREADED`
 * (1).
 */
constexpr int accelerateThreading(int count) { return count == 1 ? 1 : 0; }

/**
 * @brief The OpenMP runtime object that serves a provider, and its setter and getter.
 * @details Bound the way the provider's own relocations bind: its `GOMP_parallel` or
 *          `__kmpc_fork_call`, global scope first, then the provider's own scope (macOS: its own
 *          scope first, since a two-level reference ignores global scope); `dladdr` names the
 *          object that defines it, which is reopened with `RTLD_NOLOAD` and asked for
 *          `omp_set_num_threads` / `omp_get_max_threads`. That is the runtime that runs the
 *          provider's parallel regions, which may differ from the one it was built against or the
 *          one mapped beside it (for example a GCC-built provider served by LLVM libomp).
 */
struct ServingRuntime {
    std::string path;          /**< the object; empty when none was found */
    const void* base{nullptr}; /**< where it is mapped (`dli_fbase`), which names the object even when two copies share a file name */
    void (*set)(int){nullptr}; /**< its omp_set_num_threads */
    int (*get)(){nullptr};     /**< its omp_get_max_threads */
};

/**
 * @brief Find the serving runtime of the provider behind `handle` (null for none, as a static
 *        provider has).
 */
ServingRuntime findServingRuntime(void* handle);

/**
 * @brief Physical cores in a CPU set.
 * @details `topology(cpu)` gives `{physical_package_id, core_id}` of a CPU, or nullopt when it is
 *          unknown; a CPU of unknown topology counts as a core of its own. SMT siblings share both
 *          ids, so they count once.
 */
int countPhysicalCores(const std::vector<int>& cpus, const std::function<std::optional<std::pair<int, int>>(int)>& topology);

/**
 * @brief The physical cores in the process's CPU affinity mask, now; at least 1.
 * @details Linux: `sched_getaffinity` and sysfs `topology/core_id`, `physical_package_id`. macOS:
 *          `hw.physicalcpu`. Elsewhere: the hardware concurrency.
 */
int physicalCoresInAffinity();

/** @brief The process-wide generation: bumped on set, on every Swap publish and in a `fork()` child. */
inline constinit std::atomic<std::uint64_t> g_thread_generation{0};

/**
 * @brief The generation this thread last re-applied, per dense Slot (LP64, ILP64).
 *
 * Constant-initialised, so reading it costs no guard. The default TLS model is kept.
 */
inline constinit thread_local std::array<std::uint64_t, 2> t_thread_generation{};

/** @brief Bump the generation: every thread re-applies on its next call. */
inline void bumpThreadGeneration() { g_thread_generation.fetch_add(1, std::memory_order_acq_rel); }

/** @brief Register the `fork()` child handler that bumps the generation; once. */
void registerForkHandler();

} // namespace detail
} // namespace blasius

#endif // BLASIUS_MGR_THREAD_CONTROL_HPP
