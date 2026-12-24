// SPDX-License-Identifier: Apache-2.0
/**
 * @file netlib_shim.cpp
 * @brief Test only: the cblas_* functions netlib's CBLAS test drivers
 *        (CBLAS/testing, ext/ref-lapack.pin) call, each served by the CBLAS Adapter over a real
 *        Fortran BLAS (BLASIUS_NETLIB_FORTRAN_BLAS, dlopen'd).
 *
 * Compiled once per width (BLASIUS_NETLIB_ILP64 for 64-bit integers).
 *
 * The harness reads two things netlib's CBLAS library would give it:
 *   - RowMajorStrg and CBLAS_CallFromC, netlib's globals. The harness sets
 *     RowMajorStrg itself before each error-exit call and its xerbla_ reads
 *     it; they are defined here because the Adapter has no such globals.
 *   - Argument errors through cblas_xerbla (the harness's, c_xerbla.c). The
 *     Adapter logs a bad enum argument instead; a log sink hands each such
 *     record to cblas_xerbla with its routine and argument number. Errors the
 *     Fortran BLAS catches reach the harness's xerbla_ directly (the drivers
 *     export it, so it interposes the library's own).
 *
 * A library that won't load skips the suite: the driver prints the skip line
 * the ctest SKIP_REGULAR_EXPRESSION looks for and exits.
 */
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <memory>
#include <string>
#include <string_view>

#include "cblas_adapter.hpp"
#include "logging.hpp"

namespace cba = blasius::cblas_adapter;

namespace {
/**
 * @typedef Int
 * @brief The drivers' integer type: 64-bit when the suite is built ILP64, else int.
 * @var kWidth
 * @brief The index width the suite runs the Adapter at.
 */
#ifdef BLASIUS_NETLIB_ILP64
using Int = long long;
constexpr cba::IndexWidth kWidth = cba::IndexWidth::ILP64;
#else
using Int = int;
constexpr cba::IndexWidth kWidth = cba::IndexWidth::LP64;
#endif
} // namespace

extern "C" {
// NOLINTBEGIN(misc-use-internal-linkage): netlib's globals, read by the harness's C files
int RowMajorStrg = 0;
int CBLAS_CallFromC = 0;
// NOLINTEND(misc-use-internal-linkage)

/** @brief The harness's error handler (c_xerbla.c); weak, since the level 1 drivers have none. */
__attribute__((weak)) void cblas_xerbla(Int info, const char* rout, const char* form, ...);
}

namespace {

/**
 * @brief Log sink: "CBLAS: parameter <n> to routine <name> was incorrect ..." -> cblas_xerbla(n, name).
 *
 * The drivers check bad-argument handling through their own cblas_xerbla; the
 * Adapter reports through the BLASius logger, so this sink translates.
 */
void toXerbla(void* /*user*/, const blasius_log_record* rec) {
    if (cblas_xerbla == nullptr || rec == nullptr || rec->event != BLASIUS_LOG_EVENT_XERBLA || rec->routine == nullptr) { return; }
    const std::string_view msg{rec->message};
    constexpr std::string_view kLead{"CBLAS: parameter "};
    if (!msg.starts_with(kLead)) { return; }
    Int info = 0;
    std::from_chars(msg.data() + kLead.size(), msg.data() + msg.size(), info);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): the harness's cblas_xerbla is variadic, as netlib's is
    cblas_xerbla(info, rec->routine, "");
}

/** @brief The reference Fortran BLAS the suite runs the Adapter over, and its FortranTable. */
struct Provider {
    void* handle = nullptr;                   /**< the dlopen handle of the Fortran BLAS */
    std::unique_ptr<cba::FortranTable> table; /**< its Fortran table, at kWidth */

    /** @brief Load the library (or skip the whole suite, exit 0, when it is absent) and install the sink. */
    Provider() {
        handle = dlopen(BLASIUS_NETLIB_FORTRAN_BLAS, RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            std::fputs("netlib CBLAS suite skipped: " BLASIUS_NETLIB_FORTRAN_BLAS " did not load\n", stdout);
            std::fflush(stdout);
            std::_Exit(0);
        }
        table = std::make_unique<cba::FortranTable>(kWidth, blasius::config::FortranMangling{},
                                                    blasius::lapacke_adapter::dlsymResolver(handle));
        blasius::setLogSink(blasius::SinkTier::Application, &toXerbla, nullptr, "netlib_shim", __FILE__);
    }
    Provider(const Provider&) = delete;
    Provider& operator=(const Provider&) = delete;
    Provider(Provider&&) = delete;
    Provider& operator=(Provider&&) = delete;
    ~Provider() = default; // the library stays loaded until exit
};

/** @brief The one Provider, built on first use. */
const Provider& provider() {
    static const Provider p;
    return p;
}

/** @brief Load (or skip) before the driver's PROGRAM runs. */
[[maybe_unused]] const Provider& g_provider = provider();

/** @brief The Adapter's entry for `name`, called inside a binding of the table. */
template <class Sig, class... Args>
auto call(const char* name, Args... args) {
    const cba::BoundTable bound(*provider().table);
    auto* fn = reinterpret_cast<Sig*>(cba::entry(kWidth, name));
    if (fn == nullptr) {
        std::fputs("netlib CBLAS shim: the Adapter has no routine ", stderr);
        std::fputs(name, stderr);
        std::abort();
    }
    return fn(args...);
}

} // namespace

// One extern "C" cblas_* per routine of BLASius's CBLAS table.
// NOLINTBEGIN(bugprone-macro-parentheses,readability-avoid-return-with-void-value,misc-use-internal-linkage): BL_FN's arguments are a type and parenthesised lists; `return call()` forwards void too; the drivers call these
#define BLASIUS_INT Int
#define BL_FN(ret, name, params, args) \
    extern "C" ret name params { return call<ret params>(#name, BLASIUS_UNPAREN args); }
#define BLASIUS_UNPAREN(...) __VA_ARGS__
#include "blasius/cblas_functions.inc"
#undef BLASIUS_UNPAREN
#undef BL_FN
#undef BLASIUS_INT
// NOLINTEND(bugprone-macro-parentheses,readability-avoid-return-with-void-value,misc-use-internal-linkage)

/**
 * @brief Fortran `cscal`, which the complex level 1 driver (c_cblat1.f) also calls directly.
 *
 * It reaches the loaded library's.
 */
// NOLINTNEXTLINE(misc-use-internal-linkage): the driver calls it by its Fortran name
extern "C" void cscal_(const Int* n, const void* a, void* x, const Int* incx) {
    using Cscal = void(const Int*, const void*, void*, const Int*);
    auto* fn = reinterpret_cast<Cscal*>(provider().table->routine("cscal"));
    if (fn == nullptr) { std::abort(); }
    fn(n, a, x, incx);
}

// ?gemmtr: the level 3 drivers' C files call them, but BLASius's CBLAS
// Surface does not carry them, so their input turns them off (CMakeLists.txt)
// and these are never reached.
extern "C" {
// NOLINTBEGIN(misc-use-internal-linkage): link-time stand-ins the drivers' C files name
void cblas_sgemmtr() { std::abort(); }
void cblas_dgemmtr() { std::abort(); }
void cblas_cgemmtr() { std::abort(); }
void cblas_zgemmtr() { std::abort(); }
// NOLINTEND(misc-use-internal-linkage)
}
