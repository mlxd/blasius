// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_cblas_adapter_parity.cpp
 * @brief CBLAS Adapter parity: over a library that has both Fortran BLAS and a native CBLAS (the
 *        system OpenBLAS), the Adapter over the library's dgemm_-style names must match the
 *        library's own cblas_* for every routine, in both layouts, at both widths.
 *
 * Plus concurrent row- and column-major calls from many threads (the TSan
 * preset runs this too).
 *
 * Every routine is driven from BLASius's CBLAS table (cblas_functions.inc), as
 * the generated dense table reads it (mgr/generated/dense_signatures.hpp):
 * each argument is made from its name (dimensions, increments, enum values,
 * scalars) or, for a pointer, a buffer of deterministic values. Libraries
 * come from BLASIUS_ADAPTER_{REF,NATIVE}_{LP64,ILP64}; a test skips when its
 * library won't load.
 */
#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "cblas_adapter.hpp"
#include "mgr/generated/dense_signatures.hpp"
#include "stub_dispatch.hpp"

namespace cba = blasius::cblas_adapter;
namespace cfg = blasius::config;
using cba::IndexWidth;

namespace {

constexpr int kRowMajor = 101;
constexpr int kColMajor = 102;

template <class Int>
constexpr IndexWidth widthOf() {
    return sizeof(Int) == 4 ? IndexWidth::LP64 : IndexWidth::ILP64;
}

/**
 * @brief The reference library (Fortran BLAS, under the Adapter) and the native CBLAS to compare
 *        with, for one width.
 */
template <class Int>
struct Libraries {
    void* ref = nullptr;
    void* native = nullptr;
    std::unique_ptr<cba::FortranTable> table;

    Libraries() {
        // RTLD_NODELETE: the libraries stay mapped after dlclose, as BLASius keeps its providers.
        // Unloading the system OpenBLAS also unloaded its libgomp, orphaning what libgomp's
        // initialiser allocated; LeakSanitizer reported it with no module to suppress by.
        constexpr int kFlags = RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE;
        ref = dlopen(sizeof(Int) == 4 ? BLASIUS_ADAPTER_REF_LP64 : BLASIUS_ADAPTER_REF_ILP64, kFlags);
        native = dlopen(sizeof(Int) == 4 ? BLASIUS_ADAPTER_NATIVE_LP64 : BLASIUS_ADAPTER_NATIVE_ILP64, kFlags);
        if (ref != nullptr) {
            table =
                std::make_unique<cba::FortranTable>(widthOf<Int>(), cfg::FortranMangling{}, blasius::lapacke_adapter::dlsymResolver(ref));
        }
    }
    Libraries(const Libraries&) = delete;
    Libraries& operator=(const Libraries&) = delete;
    Libraries(Libraries&&) = delete;
    Libraries& operator=(Libraries&&) = delete;
    ~Libraries() {
        table.reset();
        if (native != nullptr) { dlclose(native); }
        if (ref != nullptr) { dlclose(ref); }
    }
    [[nodiscard]] bool ok() const { return ref != nullptr && native != nullptr; }
};

/**
 * @brief Deterministic values in [-0.25, 0.25): small enough that the triangular solves (unit
 *        diagonal) stay well conditioned.
 */
double nextValue(std::uint64_t& seed) {
    seed = (seed * 6364136223846793005ULL) + 1442695040888963407ULL;
    return ((static_cast<double>(seed >> 11) / static_cast<double>(1ULL << 53)) - 0.5) * 0.5;
}

/** @brief One choice of enum values and increments for a call. */
struct Choice {
    int layout = kColMajor;
    std::map<std::string, int, std::less<>> enums;
    long long inc_x = 1;
    long long inc_y = 1;
};

constexpr std::size_t kBufferReals = 2048;

/** @brief Makes the arguments of one call from their names; owns the buffers. */
template <class Int>
struct Maker {
    std::string_view routine;
    std::vector<std::string> names;
    Choice choice;
    std::vector<std::vector<double>> buffers; // per parameter (empty for a value)
    std::vector<bool> single;                 // buffer holds floats

    [[nodiscard]] bool singlePrecision(std::string_view type_hint) const {
        if (type_hint == "float") { return true; }
        if (type_hint == "double") { return false; }
        // void*: complex, of the routine's precision (cblas_c*, cblas_sc*, cblas_ic*).
        const auto r = routine.substr(6);
        return r.starts_with('c') || r.starts_with("sc") || r.starts_with("ic");
    }

    template <class T>
    T make(std::size_t i) {
        const std::string& name = names[i];
        if constexpr (std::is_pointer_v<T>) {
            using Elem = std::remove_const_t<std::remove_pointer_t<T>>;
            const bool f = std::is_same_v<Elem, float> || (std::is_void_v<Elem> && singlePrecision("void"));
            auto& buf = buffers[i];
            buf.assign(kBufferReals, 0.0);
            single[i] = f;
            std::uint64_t seed = (i + 1) * 0x9E3779B97F4A7C15ULL;
            if (f) {
                auto* p = reinterpret_cast<float*>(buf.data());
                for (std::size_t k = 0; k < kBufferReals; ++k) {
                    p[k] = static_cast<float>(nextValue(seed));
                }
            } else {
                for (auto& v : buf) {
                    v = nextValue(seed);
                }
            }
            return reinterpret_cast<T>(buf.data());
        } else if constexpr (std::is_floating_point_v<T>) {
            static const std::map<std::string, double, std::less<>> scalars{
                {"alpha", 0.7},
                {"beta",  0.3},
                {"c",     0.6},
                {"s",     0.8},
                {"b2",    0.5},
            };
            return static_cast<T>(scalars.at(name));
        } else {
            if (name == "order" || name == "Order") { return static_cast<T>(choice.layout); }
            if (const auto it = choice.enums.find(name); it != choice.enums.end()) { return static_cast<T>(it->second); }
            static const std::map<std::string, long long, std::less<>> ints{
                {"M",   5},
                {"N",   4},
                {"K",   3},
                {"KL",  1},
                {"KU",  2},
                {"lda", 8},
                {"ldb", 8},
                {"ldc", 8},
            };
            if (name == "incX") { return static_cast<T>(choice.inc_x); }
            if (name == "incY") { return static_cast<T>(choice.inc_y); }
            return static_cast<T>(ints.at(name));
        }
    }
};

template <class Sig>
struct FnTraits;
template <class R, class... P>
struct FnTraits<R(P...)> {
    using Ret = R;
    template <class Int, std::size_t... I>
    static std::tuple<P...> build(Maker<Int>& m, std::index_sequence<I...> /*unused*/) {
        return std::tuple<P...>{m.template make<P>(I)...};
    }
    static constexpr std::size_t arity = sizeof...(P);
};

/** @brief Parameter names from a comma-separated list, "order, M, N, ..." (SignatureOf::kParameters). */
std::vector<std::string> paramNames(std::string_view params) {
    std::vector<std::string> out;
    while (!params.empty()) {
        const auto comma = params.find(',');
        auto p = params.substr(0, comma);
        while (!p.empty() && p.front() == ' ') {
            p.remove_prefix(1);
        }
        out.emplace_back(p);
        params = comma == std::string_view::npos ? std::string_view{} : params.substr(comma + 1);
    }
    return out;
}

template <class T>
bool close(T a, T b) {
    const double tol = std::is_same_v<T, float> ? 2e-5 : 1e-12;
    return std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= tol * (1.0 + std::fabs(static_cast<double>(b)));
}

/** @brief Every enum and increment choice that makes a valid call of `routine`. */
std::vector<Choice> choices(std::string_view routine, const std::vector<std::string>& names) {
    const auto has = [&names](std::string_view n) { return std::ranges::find(names, n) != names.end(); };
    const auto r = routine.substr(6);
    const bool complex = r.starts_with('c') || r.starts_with('z');
    std::vector<int> trans{111, 112, 113};
    if (r.ends_with("herk") || r.ends_with("her2k")) { trans = {111, 113}; }
    if (complex && (r.ends_with("syrk") || r.ends_with("syr2k"))) { trans = {111, 112}; }
    const bool solve = r.ends_with("sv") || r.ends_with("trsm");
    const std::map<std::string, std::vector<int>> values{
        {"TransA", trans                                                     },
        {"TransB", trans                                                     },
        {"Trans",  trans                                                     },
        {"Uplo",   {121, 122}                                                },
        {"Side",   {141, 142}                                                },
        {"Diag",   solve ? std::vector<int>{132} : std::vector<int>{131, 132}},
    };

    std::vector<Choice> out{Choice{}};
    if (has("order") || has("Order")) { out = {Choice{.layout = kColMajor}, Choice{.layout = kRowMajor}}; }
    for (const auto& [name, vs] : values) {
        if (!has(name)) { continue; }
        std::vector<Choice> next;
        for (const auto& c : out) {
            for (const int v : vs) {
                auto d = c;
                d.enums[name] = v;
                next.push_back(d);
            }
        }
        out = std::move(next);
    }
    // i?amax takes a positive increment only: for another one the reference returns 0, a native CBLAS anything.
    if (has("incX") && !r.ends_with("amax")) {
        std::vector<Choice> next;
        for (const auto& c : out) {
            next.push_back(c);
            auto d = c;
            d.inc_x = -2;
            d.inc_y = 3;
            next.push_back(d);
        }
        out = std::move(next);
    }
    return out;
}

template <class Int>
struct Runner {
    Libraries<Int>& libs;
    int routines_run = 0;
    int calls = 0;

    template <class Sig>
    void run(std::string_view routine, std::string_view params) {
        using Traits = FnTraits<Sig>;
        const auto names = paramNames(params);
        REQUIRE(names.size() == Traits::arity);
        // Called as a stub calls them: the Adapter's 64-bit index is `long long`, and the stub's is not.
        const blasius::detail::ProviderFn<Sig> native{reinterpret_cast<Sig*>(dlsym(libs.native, std::string(routine).c_str()))};
        const blasius::detail::ProviderFn<Sig> adapter{reinterpret_cast<Sig*>(cba::entry(widthOf<Int>(), routine))};
        if (native.fn == nullptr) {
            WARN(std::string(routine) << ": not in the native library; skipped");
            return;
        }
        REQUIRE(adapter.fn != nullptr);
        REQUIRE(cba::available(*libs.table, routine));
        ++routines_run;
        for (const auto& choice : choices(routine, names)) {
            Maker<Int> a{.routine = routine, .names = names, .choice = choice, .buffers = {}, .single = {}};
            a.buffers.resize(names.size());
            a.single.resize(names.size());
            Maker<Int> n = a;
            auto args_a = Traits::build(a, std::make_index_sequence<Traits::arity>{});
            auto args_n = Traits::build(n, std::make_index_sequence<Traits::arity>{});
            INFO(routine << " layout " << choice.layout << " incX " << choice.inc_x);
            for (const auto& [k, v] : choice.enums) {
                INFO(k << "=" << v);
            }
            ++calls;
            if constexpr (std::is_void_v<typename Traits::Ret>) {
                {
                    const cba::BoundTable bound(*libs.table);
                    std::apply(adapter, args_a);
                }
                std::apply(native, args_n);
            } else {
                typename Traits::Ret ra{};
                {
                    const cba::BoundTable bound(*libs.table);
                    ra = std::apply(adapter, args_a);
                }
                const auto rn = std::apply(native, args_n);
                if constexpr (std::is_floating_point_v<typename Traits::Ret>) {
                    CHECK(close(ra, rn));
                } else {
                    CHECK(ra == rn);
                }
            }
            for (std::size_t i = 0; i < names.size(); ++i) {
                if (a.buffers[i].empty()) { continue; }
                INFO("argument " << names[i]);
                bool same = true;
                if (a.single[i]) {
                    const auto* pa = reinterpret_cast<const float*>(a.buffers[i].data());
                    const auto* pn = reinterpret_cast<const float*>(n.buffers[i].data());
                    for (std::size_t k = 0; k < kBufferReals && same; ++k) {
                        same = close(pa[k], pn[k]);
                    }
                } else {
                    for (std::size_t k = 0; k < kBufferReals && same; ++k) {
                        same = close(a.buffers[i][k], n.buffers[i][k]);
                    }
                }
                CHECK(same);
            }
        }
    }
};

/**
 * @brief Runs every CBLAS routine: the first kCblasRoutineCount entries of the generated dense
 *        table, each with its C type at this width (SignatureAt) and its parameter names.
 */
template <class Int, std::size_t... I>
void runAll(Runner<Int>& r, std::index_sequence<I...> /*routines*/) {
    using blasius::detail::DenseRoutine;
    (r.template run<blasius::detail::SignatureAt<static_cast<DenseRoutine>(I), widthOf<Int>()>>(
         blasius::detail::kRoutineNames[I], blasius::detail::SignatureOf<static_cast<DenseRoutine>(I)>::kParameters),
     ...);
}

} // namespace

// The index types are the stubs' own (blasius::detail::IndexType), so SignatureAt names each routine's type.
TEMPLATE_TEST_CASE("Adapter over Fortran BLAS matches the native CBLAS, every routine, both layouts", "[cblas_adapter][parity]", int,
                   std::int64_t) {
    using Int = TestType;
    static_assert(std::is_same_v<Int, blasius::detail::IndexType<widthOf<Int>()>>);
    Libraries<Int> libs;
    if (!libs.ok()) { SKIP("reference/native library for this width did not load"); }
    Runner<Int> r{.libs = libs};
    runAll(r, std::make_index_sequence<blasius::detail::kCblasRoutineCount>{});
    CHECK(r.routines_run == 142);
    CHECK(r.calls > 1000);
}

TEMPLATE_TEST_CASE("Concurrent row- and column-major calls share nothing", "[cblas_adapter][threads]", int, long long) {
    using Int = TestType;
    Libraries<Int> libs;
    if (!libs.ok()) { SKIP("reference library for this width did not load"); }
    using Zgemv = void(int, int, Int, Int, const void*, const void*, Int, const void*, Int, const void*, void*, Int);
    using Zher = void(int, int, Int, double, const void*, Int, void*, Int);
    auto* zgemv = reinterpret_cast<Zgemv*>(cba::entry(widthOf<Int>(), "cblas_zgemv"));
    auto* zher = reinterpret_cast<Zher*>(cba::entry(widthOf<Int>(), "cblas_zher"));
    REQUIRE((zgemv != nullptr && zher != nullptr));

    constexpr Int kM = 6;
    constexpr Int kN = 5;
    std::uint64_t seed = 42;
    std::vector<double> a(std::size_t{2} * 8 * 8);
    std::vector<double> x(std::size_t{2} * 8);
    for (auto& v : a) {
        v = nextValue(seed);
    }
    for (auto& v : x) {
        v = nextValue(seed);
    }
    const std::array<double, 2> alpha{0.5, -0.25};
    const std::array<double, 2> beta{0.0, 0.0};

    // One call of each kind, single-threaded: the expected bits.
    const auto once = [&](int layout, int trans, std::vector<double>& y, std::vector<double>& h) {
        const cba::BoundTable bound(*libs.table);
        zgemv(layout, trans, kM, kN, alpha.data(), a.data(), 8, x.data(), -1, beta.data(), y.data(), 1);
        zher(layout, 121, kN, 0.75, x.data(), 1, h.data(), 8);
    };
    const std::array<std::pair<int, int>, 4> kinds{
        {{kRowMajor, 113}, {kColMajor, 113}, {kRowMajor, 111}, {kColMajor, 112}},
    };
    std::vector<std::vector<double>> want_y(kinds.size(), std::vector<double>(std::size_t{2} * 8));
    std::vector<std::vector<double>> want_h(kinds.size(), std::vector<double>(std::size_t{2} * 8 * 8));
    for (std::size_t k = 0; k < kinds.size(); ++k) {
        once(kinds[k].first, kinds[k].second, want_y[k], want_h[k]);
    }

    std::atomic<int> mismatches{0};
    std::vector<std::thread> threads;
    threads.reserve(8);
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 200; ++i) {
                const auto k = static_cast<std::size_t>((t + i) % static_cast<int>(kinds.size()));
                std::vector<double> y(std::size_t{2} * 8);
                std::vector<double> h(std::size_t{2} * 8 * 8);
                once(kinds[k].first, kinds[k].second, y, h);
                if (y != want_y[k] || h != want_h[k]) { mismatches.fetch_add(1); }
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    CHECK(mismatches.load() == 0);
}
