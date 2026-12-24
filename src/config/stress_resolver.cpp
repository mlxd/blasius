// SPDX-License-Identifier: Apache-2.0
/**
 * @file stress_resolver.cpp
 * @brief Concurrency stress for the resolver: many threads calling every kind of entry point at
 *        once.
 *
 * Built with -fsanitize=thread, so a data race is a test failure. Free-threaded
 * Python calls the C layer without the GIL, so this is the shape of load the
 * resolver must survive.
 */
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg): a command-line tool whose report is printf-formatted
#include <atomic>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "resolver.hpp"

using namespace blasius::config;
using blasius::provider_spec;

namespace {

constexpr int kThreads = 8;
constexpr int kIterations = 1500;

std::atomic<long> g_messages{0};
std::atomic<int> g_failures{0};

/** @brief Fail the run with a message when `ok` is false. */
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "stress check failed: %s\n", what);
        g_failures.fetch_add(1);
    }
}

/** @brief A spec naming a provider word. */
provider_spec word(const char* w) {
    provider_spec s;
    s.name = w;
    return s;
}

const char* const kWords[] = {"mkl", "openblas", "aocl", "netlib", "scipy-openblas", "accelerate"};
const slot kSlots[] = {slot::dense_lp64, slot::dense_ilp64, slot::dense_all, slot::sparse_lp64, slot::sparse_ilp64, slot::sparse_all};

/** @brief One thread's mix of requests and reads. */
void mixed(resolver& r, int id) {
    const caller_info who{.object = "stress" + std::to_string(id), .file = {}};
    unsigned x = 12345U + (static_cast<unsigned>(id) * 7919U);
    const auto next = [&] { return x = (x * 1664525U) + 1013904223U; };
    for (int i = 0; i < kIterations; ++i) {
        const unsigned k = next() >> 8;
        const slot sl = kSlots[k % 6];
        const char* w = kWords[(k >> 3) % 6];
        const width wid = ((k & 1) != 0U) ? width::lp64 : width::ilp64;
        const surface surf = ((k & 2) != 0U) ? surface::dense : surface::sparse;
        switch (k % 16) {
            case 0: (void)r.provider(tier::consumer_default, sl, word(w), who); break;
            case 1: (void)r.provider(tier::application, sl, word(w), who); break;
            case 2: (void)r.baseline(tier::consumer_default, sl, word(w), who); break;
            case 3: (void)r.threads(((i % 2) != 0) ? tier::application : tier::consumer_default, 1 + (k % 16), who); break;
            case 4: (void)r.nancheck(tier::consumer_default, ((k & 64) != 0U) ? nancheck::on : nancheck::off, who); break;
            case 5: (void)r.apply_text(tier::consumer_default, "dense.lp64.provider", w, who); break;
            case 6: (void)r.set_config_text("threads = 3\ndense.provider = \"mkl\"\n", who); break;
            case 7: (void)r.set_config_file("/nonexistent/blasius.toml", who); break;
            case 8: expect(!r.explain().empty(), "explain is not empty"); break;
            case 9: (void)r.view(surf, wid); break;
            case 10: (void)r.resolve(surf, wid); break;
            case 11: (void)r.process_view(); break;
            case 12: (void)r.is_resolved(surf, wid); break;
            case 13: (void)r.load(tier::consumer_default, ((k & 64) != 0U) ? load_mode::eager : load_mode::lazy, who); break;
            case 14: {
                const std::string_view order[] = {"mkl", "openblas"};
                (void)r.auto_order(tier::consumer_default, sl, order, who);
                break;
            }
            default: (void)r.resolve_process(); break;
        }
    }
}

} // namespace

/** @brief Run the threads and check the resolver stays consistent. */
int main() {
    // Phase 1: everything at once.
    {
        resolver_options o;
        o.sink = [](const log_entry&) { g_messages.fetch_add(1); };
        resolver r(std::move(o));
        std::vector<std::thread> ts;
        ts.reserve(kThreads);
        for (int t = 0; t < kThreads; ++t) {
            ts.emplace_back(mixed, std::ref(r), t);
        }
        for (auto& t : ts) {
            t.join();
        }
        expect(!r.explain().empty(), "explain after the mixed phase");
        std::fprintf(stderr, "phase mixed done\n");
    }

    // Phase 2: Consumer defaults racing a first use. The Slot resolves once;
    // every thread must see the same answer afterwards.
    {
        resolver_options o;
        o.sink = [](const log_entry&) { g_messages.fetch_add(1); };
        resolver r(std::move(o));
        std::vector<std::string> seen(kThreads);
        std::vector<std::thread> ts;
        ts.reserve(kThreads);
        for (int t = 0; t < kThreads; ++t) {
            ts.emplace_back([&, t] {
                const caller_info who{.object = "racer" + std::to_string(t), .file = {}};
                for (int i = 0; i < 200; ++i) {
                    (void)r.provider(tier::consumer_default, slot::dense_lp64, word(kWords[(t + i) % 6]), who);
                    if (i == 100) { (void)r.resolve(surface::dense, width::lp64); }
                }
                seen[t] = r.resolve(surface::dense, width::lp64).provider.stated.to_string();
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        for (int t = 1; t < kThreads; ++t) {
            expect(seen[t] == seen[0], "all threads see one resolved provider");
        }
        expect(!seen[0].empty(), "a Consumer default won");
        std::fprintf(stderr, "phase race done\n");
    }

    // Phase 3: the process resolver, first used from many threads at once.
    {
        std::vector<std::thread> ts;
        ts.reserve(kThreads);
        for (int t = 0; t < kThreads; ++t) {
            ts.emplace_back([t] {
                auto& r = process_resolver();
                for (int i = 0; i < 50; ++i) {
                    (void)r.process_view();
                    (void)r.view(surface::dense, width::lp64);
                    (void)r.threads(tier::consumer_default, 1 + t, caller_info{.object = "p" + std::to_string(t), .file = {}});
                }
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        std::fprintf(stderr, "phase singleton done\n");
    }

    if (g_failures.load() != 0) { return 1; }
    std::fprintf(stderr, "ok (%ld messages)\n", g_messages.load());
    return 0;
}
// NOLINTEND(cppcoreguidelines-pro-type-vararg)
