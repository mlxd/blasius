// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_coexistence.cpp
 * @brief BLASius beside another library that forwards BLAS calls, in one process:
 *        each side's calls must be served by its own provider.
 *
 *   blasius_coexistence_test <scenario> <peer> <peer library> <order> <scope> [backend]
 *
 *   peer     lbt (libblastrampoline), flexiblas (FlexiBLAS, 32-bit integers) or
 *            flexiblas64 (FlexiBLAS, 64-bit integers)
 *   order    peer_first or blasius_first: which enters the process first
 *   scope    global or local: how the peer is opened (RTLD_GLOBAL, RTLD_LOCAL)
 *   backend  FlexiBLAS only: its own provider, NETLIB, OPENBLAS-SERIAL or
 *            OPENBLAS-SERIAL64, chosen through its environment variable
 *
 * Scenarios:
 *   serve    BLASius's providers sign their answers (provider.c), so a call that
 *            ends up on the wrong side gives a visibly wrong result. Swaps on one
 *            side and switches on the other are checked after every step.
 *   control  the same signed providers opened without BLASius while the peer is
 *            in global scope: their inner calls must be taken by the peer.
 *            Otherwise `serve` could not fail.
 *   real_lp64, real_ilp64
 *            BLASius runs LAPACK on the installed OpenBLAS at one width (its
 *            `openblas` word refuses both from plain names). Beside
 *            libblastrampoline, every name it has no library for counts its
 *            calls: none may arrive.
 *   real_control  libblastrampoline only: OpenBLAS opened without BLASius, where
 *            some must arrive.
 *
 * FlexiBLAS is LGPL. It is used only as installed: loaded by name, called through
 * the standard BLAS and CBLAS routines, and set up through its documented
 * environment variable. So no scenario changes its choice while the process runs.
 *
 * Exit codes: 0 pass, 1 fail, 77 skip (something is not installed; the reason is
 * printed). BLASIUS_EXPECT_PROVIDER=<peer> turns a skip into a failure.
 */
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <link.h>
#include <string>
#include <string_view>
#include <vector>

#include "blasius_consumer.hpp"

extern char** environ;

namespace {

using coexist::BlasiusConsumer;
using coexist::ProductFn;

constexpr bool LP64 = false;
constexpr bool ILP64 = true;

/** @brief A signed provider: its file, the suffix of its names, its width and its TAG (CMakeLists.txt). */
struct Signed {
    const char* path;
    const char* suffix;
    bool ilp64;
    double tag;
};
// BLASius's providers, two per width. The second ILP64 one has plain names, which are the peer's 32-bit ones.
constexpr std::array<Signed, 2> kLp64{
    {{COEXIST_A32, "", LP64, 1001}, {COEXIST_B32, "", LP64, 1002}}
};
constexpr std::array<Signed, 2> kIlp64{
    {{COEXIST_A64, "64_", ILP64, 1003}, {COEXIST_B64, "", ILP64, 1004}}
};
// What libblastrampoline forwards to: [first or second library][width].
constexpr std::array<std::array<Signed, 2>, 2> kForwarded{
    {{{{COEXIST_C32, "", LP64, 2001}, {COEXIST_C64, "64_", ILP64, 2003}}},
     {{{COEXIST_D32, "", LP64, 2002}, {COEXIST_D64, "64_", ILP64, 2004}}}}
};

int g_failures = 0;
bool g_skip_is_failure = false;

void check(bool ok, const std::string& what) {
    std::printf("  %-78s %s\n", what.c_str(), ok ? "ok" : "FAIL");
    g_failures += ok ? 0 : 1;
}

/** @brief Something the test needs is not on this machine. */
[[noreturn]] void skip(const std::string& why) {
    std::printf("%s: %s\n", g_skip_is_failure ? "FAIL, BLASIUS_EXPECT_PROVIDER is set" : "SKIP", why.c_str());
    std::exit(g_skip_is_failure ? 1 : 77);
}

/** @brief The test's own files are missing or broken. */
[[noreturn]] void die(const std::string& why) {
    std::printf("FAIL: %s\n", why.c_str());
    std::exit(1);
}

void* openOwn(const char* path, int flags) {
    void* h = dlopen(path, flags);
    if (h == nullptr) { die(dlerror()); }
    return h;
}

template <class Fn>
Fn symbol(void* handle, const char* name) {
    auto* p = reinterpret_cast<Fn>(dlsym(handle, name));
    if (p == nullptr) { die(std::string{"no symbol "} + name); }
    return p;
}

/** @brief Whether an object whose file name contains @p part is mapped. */
bool mapped(std::string_view part) {
    struct Query {
        std::string_view part;
        bool found;
    } q{part, false};
    dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* data) {
            auto& query = *static_cast<Query*>(data);
            const std::string_view path{info->dlpi_name};
            query.found |= path.substr(path.rfind('/') + 1).find(query.part) != std::string_view::npos;
            return 0;
        },
        &q);
    return q.found;
}

// ------------------------------------------------------------------ the two sides

constexpr std::array<double, 4> kA{1, 2, 3, 4};
constexpr std::array<double, 4> kB{5, 6, 7, 8};
constexpr double kProduct = 0; /**< Stands for the true product, as opposed to a TAG. */

/** @brief Who answered: the TAG in C[0], kProduct for the true product, -1 for anything else. */
double servedBy(ProductFn f) {
    std::array<double, 4> c{};
    f(kA.data(), kB.data(), c.data());
    if (c == std::array<double, 4>{23, 34, 31, 46}) { return kProduct; }
    return c[1] == 0 && c[2] == 0 && c[3] == 0 && c[0] > 1000 ? c[0] : -1;
}

/** @brief Calls that reached a libblastrampoline name with no library behind it. */
std::atomic<long> g_trapped{0};
void trap() { ++g_trapped; }

/** @brief The other library and the program part that calls it by the standard names. */
struct Peer {
    std::string name;
    const char* library;
    int scope;
    std::string backend; /**< FlexiBLAS's own provider, by its name for it; empty for its default. */
    void* handle = nullptr;
    struct Width {
        const char* label;
        ProductFn fortran;
        ProductFn cblas;
        double want;
    };
    std::vector<Width> widths;

    [[nodiscard]] bool isLbt() const { return name == "lbt"; }

    void addWidth(const char* label, const char* consumer, double want) {
        void* c = openOwn(consumer, RTLD_NOW | scope); // needs the peer by soname, which is mapped by now
        widths.push_back({label, symbol<ProductFn>(c, "plain_fortran"), symbol<ProductFn>(c, "plain_cblas"), want});
    }

    /** @brief libblastrampoline's own switch: both widths now go to library pair @p which. */
    void forward(std::size_t which) {
        auto* lbt_forward = symbol<std::int32_t (*)(const char*, std::int32_t, std::int32_t, const char*)>(handle, "lbt_forward");
        for (std::size_t w = 0; w < 2; ++w) {
            const Signed& to = kForwarded[which][w];
            // The second argument clears what both widths forward to: the first call only.
            check(lbt_forward(to.path, w == 0 ? 1 : 0, 0, nullptr) > 0,
                  std::string{"lbt_forward to "} + std::to_string(static_cast<int>(to.tag)));
            if (w < widths.size()) { widths[w].want = to.tag; }
        }
    }

    /** @brief Whether FlexiBLAS took its setting: an unknown name makes it load its default instead. */
    [[nodiscard]] bool backendTaken() const {
        std::string object = "libflexiblas_" + backend + ".so";
        for (char& ch : object) {
            ch = ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
        }
        // Its Netlib object is mapped whatever the setting, so an OpenBLAS one beside it says NETLIB was not taken.
        return mapped(object) && mapped("libflexiblas_openblas") == backend.starts_with("OPENBLAS");
    }

    void open() {
        if (!backend.empty()) { setenv(name == "flexiblas" ? "FLEXIBLAS" : "FLEXIBLAS64", backend.c_str(), 1); }
        handle = dlopen(library, RTLD_NOW | scope);
        if (handle == nullptr) { skip(name + " is not installed: " + dlerror()); }
        if (!backend.empty() && !backendTaken()) { skip(name + " has no " + backend + " here"); }
        if (isLbt()) {
            addWidth("LP64", COEXIST_PLAIN_LBT32, 0);
            addWidth("ILP64", COEXIST_PLAIN_LBT64, 0);
            symbol<void (*)(const void*)>(handle, "lbt_set_default_func")(reinterpret_cast<const void*>(trap));
            forward(0);
        } else if (name == "flexiblas") {
            addWidth("LP64", COEXIST_PLAIN_FLEXIBLAS32, kProduct);
        } else {
            addWidth("ILP64", COEXIST_PLAIN_FLEXIBLAS64, kProduct);
        }
    }

    void round(const std::string& when) const {
        for (const Width& w : widths) {
            check(servedBy(w.fortran) == w.want, name + " " + w.label + " dgemm_ " + when);
            check(servedBy(w.cblas) == w.want, name + " " + w.label + " cblas_dgemm " + when);
        }
    }
};

/** @brief The BLASius Consumer and what each Slot should answer. */
struct Blasius {
    const BlasiusConsumer* calls = nullptr;
    std::array<double, 2> want{kProduct, kProduct};
    std::array<std::string, 2> path;

    void open() {
        calls = symbol<coexist::BlasiusConsumerFn>(openOwn(COEXIST_BLASIUS_CONSUMER, RTLD_NOW | RTLD_LOCAL), "coexist_blasius_consumer")();
    }

    void swap(bool ilp64, const Signed& to) {
        const std::string status = calls->swapTo(ilp64, to.path, to.suffix);
        check(status == "ok",
              std::string{ilp64 ? "ILP64" : "LP64"} + " Swap to " + std::to_string(static_cast<int>(to.tag)) + ": " + status);
        want[ilp64 ? 1 : 0] = to.tag;
        path[ilp64 ? 1 : 0] = to.path;
    }

    void round(const std::string& when) const {
        for (const bool ilp64 : {LP64, ILP64}) {
            const std::size_t w = ilp64 ? 1 : 0;
            const std::string label = std::string{"BLASius "} + (ilp64 ? "ILP64 " : "LP64 ");
            check(servedBy(calls->cblas[w]) == want[w], label + "cblas_dgemm " + when);
            if (calls->fortran[w] != nullptr) { check(servedBy(calls->fortran[w]) == want[w], label + "dgemm_ " + when); }
            if (!path[w].empty()) { check(path[w] == calls->provider(ilp64), label + "provider unchanged " + when); }
        }
    }
};

// ------------------------------------------------------------------ scenarios

void serve(Peer& peer, bool peer_first) {
    Blasius blasius;
    const auto both = [&](const std::string& when) {
        blasius.round(when);
        peer.round(when);
    };
    if (peer_first) {
        peer.open();
        peer.round("alone");
        blasius.open();
    } else {
        blasius.open();
        // ILP64 is prepared but not called yet: its provider's inner call is still
        // unbound when the peer's names arrive.
        blasius.swap(LP64, kLp64[0]);
        blasius.swap(ILP64, kIlp64[0]);
        check(servedBy(blasius.calls->cblas[0]) == blasius.want[0], "BLASius LP64 cblas_dgemm alone");
        peer.open();
        both("after the peer loads");
    }
#ifdef COEXIST_SHIPPED_BASELINE
    if (peer_first) { both("on the Shipped baseline"); }
#endif
    blasius.swap(LP64, kLp64[0]);
    blasius.swap(ILP64, kIlp64[0]);
    both("after a Swap");
    blasius.swap(LP64, kLp64[1]);
    blasius.swap(ILP64, kIlp64[1]);
    both("after a second Swap");
    if (!peer.isLbt()) { return; }
    peer.forward(1);
    both("after the peer switches");
    // One library file under both sides, then BLASius leaves it.
    blasius.swap(LP64, kForwarded[1][0]);
    blasius.swap(ILP64, kForwarded[1][1]);
    both("on one shared library");
    peer.forward(0);
    both("after the peer leaves it");
    blasius.swap(LP64, kLp64[0]);
    blasius.swap(ILP64, kIlp64[0]);
    both("after BLASius leaves it");
}

/** @brief The product through the CBLAS dgemm @p name of @p library, called directly. */
template <class Int>
void callCblas(void* library, const std::string& name, std::array<double, 4>& c) {
    using Fn = void (*)(int, int, int, Int, Int, Int, double, const double*, Int, const double*, Int, double, double*, Int);
    symbol<Fn>(library, name.c_str())(102, 111, 111, 2, 2, 2, 1.0, kA.data(), 2, kB.data(), 2, 0.0, c.data(), 2);
}

void control(Peer& peer) {
    peer.open();
    peer.round("alone");
    // The providers whose names this peer defines at the same width.
    for (const Signed& s : {kLp64[0], kIlp64[0], kIlp64[1]}) {
        const bool takeable = peer.isLbt() ? s.ilp64 == (*s.suffix != '\0') : s.ilp64 == (peer.name == "flexiblas64") && *s.suffix == '\0';
        if (!takeable) { continue; }
        void* h = openOwn(s.path, RTLD_NOW | RTLD_LOCAL);
        const std::string name = std::string{"cblas_dgemm"} + s.suffix;
        std::array<double, 4> c{};
        s.ilp64 ? callCblas<std::int64_t>(h, name, c) : callCblas<int>(h, name, c);
        check(c[0] != s.tag, "without BLASius, " + peer.name + " takes the inner call of " + std::to_string(static_cast<int>(s.tag)));
    }
}

constexpr int kN = 96;

/** @brief N on the diagonal plus one everywhere: solves and eigenvalues are known. */
std::vector<double> matrix() {
    std::vector<double> a(static_cast<std::size_t>(kN) * kN, 1.0);
    for (std::size_t i = 0; i < kN; ++i) {
        a[i * (kN + 1)] = kN + 1.0;
    }
    return a;
}

void lapack(const BlasiusConsumer& blasius, bool ilp64, const std::string& when) {
    const std::string label = ilp64 ? "ILP64 " : "LP64 ";
    std::vector<double> a = matrix();
    std::vector<double> b(kN, 1.0);
    bool right = blasius.dgesv(ilp64, kN, a.data(), b.data()) == 0;
    for (const double x : b) {
        right = right && std::fabs(x - 1.0 / (2 * kN)) < 1e-12;
    }
    check(right, label + "dgesv right " + when);
    a = matrix();
    right = blasius.dsyevd(ilp64, kN, a.data(), b.data()) == 0 && std::fabs(b[kN - 1] - 2.0 * kN) < 1e-9 && std::fabs(b[0] - kN) < 1e-9;
    check(right, label + "dsyevd right " + when);
}

void real(Peer& peer, bool peer_first, bool ilp64) {
    if (peer_first) { peer.open(); }
    Blasius blasius;
    blasius.open();
    const std::string status = blasius.calls->swapToWord(ilp64, "openblas");
    if (status == "library_not_found") { skip(std::string{"no OpenBLAS for "} + (ilp64 ? "ILP64" : "LP64")); }
    std::string& path = blasius.path[ilp64 ? 1 : 0];
    path = blasius.calls->provider(ilp64);
    check(status == "ok" && path.find("libopenblas") != std::string::npos, "Swap to openblas: " + status + ", " + path);
    if (!peer_first) { peer.open(); }
    lapack(*blasius.calls, ilp64, "beside " + peer.name);
    check(servedBy(blasius.calls->cblas[ilp64 ? 1 : 0]) == kProduct, "BLASius cblas_dgemm on OpenBLAS");
    check(path == blasius.calls->provider(ilp64), "BLASius provider unchanged");
    peer.round("beside OpenBLAS");
    if (peer.isLbt()) { check(g_trapped == 0, "calls from OpenBLAS that reached the peer: " + std::to_string(g_trapped)); }
}

void realControl(Peer& peer) {
    peer.open();
    void* openblas = dlopen("libopenblas.so.0", RTLD_NOW | RTLD_LOCAL);
    if (openblas == nullptr) { skip(std::string{"no OpenBLAS: "} + dlerror()); }
    std::vector<double> a = matrix();
    std::vector<double> w(kN);
    symbol<int (*)(int, char, char, int, double*, int, double*)>(openblas, "LAPACKE_dsyevd")(102, 'V', 'U', kN, a.data(), kN, w.data());
    check(g_trapped > 0, "without BLASius, OpenBLAS calls that reached the peer: " + std::to_string(g_trapped));
}

/** @brief Drop every BLASIUS_* and LBT_* setting that could configure either side. */
void cleanEnvironment() {
    std::vector<std::string> names;
    for (char** e = environ; *e != nullptr; ++e) {
        const std::string_view entry{*e};
        const std::string_view name = entry.substr(0, entry.find('='));
        if (name.starts_with("BLASIUS_") || (name.starts_with("LBT_") && name != "LBT_USE_RTLD_DEEPBIND")) { names.emplace_back(name); }
    }
    for (const std::string& n : names) {
        unsetenv(n.c_str());
    }
    setenv("BLASIUS_CONFIG", "", 1); // empty: no config file
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 6 && argc != 7) {
        std::fprintf(stderr, "usage: %s <scenario> <peer> <peer library> <order> <scope> [backend]\n", argv[0]);
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string scenario = argv[1];
    Peer peer{.name = argv[2],
              .library = argv[3],
              .scope = std::strcmp(argv[5], "global") == 0 ? RTLD_GLOBAL : RTLD_LOCAL,
              .backend = argc == 7 ? argv[6] : ""};
    const bool peer_first = std::strcmp(argv[4], "peer_first") == 0;
    const char* expected = std::getenv("BLASIUS_EXPECT_PROVIDER");
    g_skip_is_failure = expected != nullptr && peer.name == expected;
    cleanEnvironment();

    if (scenario == "serve") {
        serve(peer, peer_first);
    } else if (scenario == "control") {
        control(peer);
    } else if (scenario == "real_lp64" || scenario == "real_ilp64") {
        real(peer, peer_first, scenario == "real_ilp64");
    } else if (scenario == "real_control") {
        realControl(peer);
    } else {
        die("unknown scenario " + scenario);
    }
    std::printf("%s\n", g_failures == 0 ? "passed" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
