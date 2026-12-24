// SPDX-License-Identifier: Apache-2.0
/**
 * @file counting_provider.cpp
 * @brief Example 6 — a provider that wraps another one and counts the calls to each routine.
 *
 * To BLASius this library is an ordinary provider: it exports every CBLAS and LAPACKE routine, the
 * LP64 ones under their plain names and the ILP64 ones with the suffix `_64`. Each function counts
 * the call and passes it on to the wrapped provider. Select it to count; Swap away and nothing of it
 * is left in the call path.
 *
 *   BLASIUS_DENSE_LP64_PROVIDER=/path/libexample_counting_provider.so ./my_app
 *   BLASIUS_DENSE_ILP64_PROVIDER=/path/libexample_counting_provider.so,suffix=_64 ./my_app
 *
 * The wrapped provider is named by provider spec text in BLASIUS_COUNTED_LP64_PROVIDER and
 * BLASIUS_COUNTED_ILP64_PROVIDER; the Shipped baseline when unset. The counts are printed to stderr
 * when the process exits, and counting_provider_calls() reads one while it runs.
 *
 * Limit: BLASius sees this library, not the provider behind it. The counting provider exports no
 * thread-control API, so blasius_set_num_threads() does not control the wrapped provider's threads
 * while this one is Active. Set the count with the wrapped provider's own environment variable.
 */
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <blasius/blasius_runtime.h>
#include <blasius/blasius_types.h>

namespace {

/** @brief Report an error of this library and end the process: a routine has no way to return one. */
[[noreturn]] void fail(const char* what, const char* detail, blasius_status status) {
    std::fprintf(stderr, "counting provider: %s '%s': %s\n", what, detail, blasius_status_string(status));
    std::abort();
}

/** @brief The routine `name` of the provider wrapped at `width`. */
void (*wrapped(const char* name, blasius_width width))() {
    const char* text = std::getenv(width == BLASIUS_WIDTH_LP64 ? "BLASIUS_COUNTED_LP64_PROVIDER" : "BLASIUS_COUNTED_ILP64_PROVIDER");
    if (text == nullptr || *text == '\0') { text = "shipped-baseline"; }

    blasius_provider_spec spec{};
    std::string storage(std::strlen(text) + 1, '\0');
    blasius_status status = blasius_provider_spec_parse(text, &spec, storage.data(), storage.size(), nullptr);
    if (status != BLASIUS_STATUS_OK) { fail("not a provider spec", text, status); }

    // A named lookup opens the provider as a Swap would, isolation and Gaps included, but does not
    // make it Active.
    void (*fn)() = nullptr;
    status = blasius_lookup_named(&spec, width, name, &fn);
    if (status != BLASIUS_STATUS_OK) { fail("no routine in the wrapped provider for", name, status); }
    return fn;
}

/** @brief One routine: the wrapped entry point and its count. Constructed at the routine's first call. */
class Routine {
  public:
    Routine(const char* symbol, const char* name, blasius_width width) : symbol_(symbol), fn_(wrapped(name, width)), next_(first.load()) {
        while (!first.compare_exchange_weak(next_, this)) {}
    }

    /** @brief Count one call, and return the function to pass it on to. */
    auto count() {
        calls_.fetch_add(1, std::memory_order_relaxed);
        return fn_;
    }

    [[nodiscard]] const char* symbol() const { return symbol_; }
    [[nodiscard]] std::uint64_t calls() const { return calls_.load(std::memory_order_relaxed); }
    [[nodiscard]] const Routine* next() const { return next_; }

    /** @brief Every routine called so far, as a linked list; the latest comes first. */
    static inline constinit std::atomic<Routine*> first{nullptr};

  private:
    const char* symbol_;
    void (*fn_)();
    std::atomic<std::uint64_t> calls_{0};
    Routine* next_;
};

/** @brief Prints the counts when the process exits. */
struct Report {
    ~Report() {
        for (const Routine* r = Routine::first.load(); r != nullptr; r = r->next()) {
            std::fprintf(stderr, "counting provider: %s %llu\n", r->symbol(), static_cast<unsigned long long>(r->calls()));
        }
    }
} const report;

} // namespace

/** @brief The calls counted for an exported name, e.g. `cblas_ddot` or `cblas_ddot_64`. Found with blasius_lookup_raw(). */
extern "C" [[gnu::visibility("default")]] std::uint64_t counting_provider_calls(const char* symbol) {
    for (const Routine* r = Routine::first.load(); r != nullptr; r = r->next()) {
        if (std::strcmp(r->symbol(), symbol) == 0) { return r->calls(); }
    }
    return 0;
}

// BLASius answers these two itself, and calls a provider's own LAPACKE_set_nancheck in the middle of
// a Swap, where this library may not look anything up. Not exporting them under their standard names
// keeps them out of it.
#define LAPACKE_set_nancheck    unused_set_nancheck
#define LAPACKE_get_nancheck    unused_get_nancheck
#define LAPACKE_set_nancheck_64 unused_set_nancheck_64
#define LAPACKE_get_nancheck_64 unused_get_nancheck_64

// One exported function per line of BLASius's routine tables, for each width.
#define COUNTED(symbol, name, width, ret, params, args)               \
    extern "C" [[gnu::visibility("default")]] ret symbol params {     \
        static Routine routine{#symbol, #name, width};                \
        return reinterpret_cast<ret(*) params>(routine.count()) args; \
    }

#define BLASIUS_INT                    int
#define BL_FN(ret, name, params, args) COUNTED(name, name, BLASIUS_WIDTH_LP64, ret, params, args)
#include <blasius/cblas_functions.inc>
#include <blasius/lapacke_functions.inc>
#undef BL_FN
#undef BLASIUS_INT

#define BLASIUS_INT                    std::int64_t
#define BL_FN(ret, name, params, args) COUNTED(name##_64, name, BLASIUS_WIDTH_ILP64, ret, params, args)
#include <blasius/cblas_functions.inc>
#include <blasius/lapacke_functions.inc>
#undef BL_FN
#undef BLASIUS_INT
