// SPDX-License-Identifier: Apache-2.0
/**
 * @file thread_pool.h
 * @brief Stands in for JAX's header of this name, which needs parts of XLA that no jaxlib ships.
 *
 * JAX's lapack_kernels.cc takes one function from it, to spread the matrices of a batch over threads.
 * This one needs only the thread pool of XLA's public FFI headers.
 */
#ifndef BLASIUS_JAX_THREAD_POOL_H
#define BLASIUS_JAX_THREAD_POOL_H

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <latch>
#include <memory>

#include "absl/functional/function_ref.h"
#include "xla/ffi/api/ffi.h"

namespace jax {

/**
 * @brief Calls fn(first, n) for consecutive pieces of [0, count), each of at most `chunk_size` items,
 *        on the threads of `pool` and on the calling one. Returns when all of them are done.
 */
inline xla::ffi::Error ParallelFor(xla::ffi::ThreadPool pool, std::int64_t count, std::int64_t chunk_size,
                                   absl::FunctionRef<void(std::int64_t, std::int64_t)> fn) {
    if (count <= 0) { return xla::ffi::Error::Success(); }
    chunk_size = std::max<std::int64_t>(1, chunk_size);
    if (chunk_size >= count || pool.num_threads() <= 1) {
        fn(0, count);
        return xla::ffi::Error::Success();
    }

    const std::int64_t chunks = (count - 1) / chunk_size + 1;
    struct State {
        explicit State(std::int64_t n) : done(n) {}
        std::atomic<std::int64_t> next{0};
        std::latch done;
    };
    // Shared, because a thread of the pool may start only after this function has returned. It then
    // finds no chunk left, and so never touches `fn`, which is gone by that time.
    auto state = std::make_shared<State>(chunks);
    auto work = [state, chunks, chunk_size, count, fn] {
        for (std::int64_t i = state->next.fetch_add(1); i < chunks; i = state->next.fetch_add(1)) {
            fn(i * chunk_size, std::min(chunk_size, count - i * chunk_size));
            state->done.count_down();
        }
    };
    const std::int64_t threads = std::min<std::int64_t>(chunks, pool.num_threads());
    for (std::int64_t t = 1; t < threads; ++t) {
        pool.Schedule([work] { work(); });
    }
    // The caller works too, so a batch gets done even when every thread of the pool is busy.
    work();
    state->done.wait();
    return xla::ffi::Error::Success();
}

} // namespace jax

#endif // BLASIUS_JAX_THREAD_POOL_H
