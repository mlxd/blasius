// SPDX-License-Identifier: Apache-2.0
/**
 * @file counting_client.cpp
 * @brief Example 6 — count the calls several threads make, turn counting off with a Swap, and on again.
 *
 *   counting_client COUNTING-PROVIDER [--lp64]
 *
 * COUNTING-PROVIDER is the path of the library built from counting_provider.cpp. A program needs
 * none of this to be counted: the environment variables in that file select the library for any
 * program. This one knows how many calls it makes, so it can check that the counts are exact.
 */
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <blasius/blasius.hpp>

namespace {

constexpr int n_threads = 8;
constexpr int n_dots = 1000;
constexpr int n_solves = 10;

int failures = 0;

void check(std::string_view what, std::uint64_t got, std::uint64_t want) {
    std::printf("  %-34.*s %6llu (expected %6llu) %s\n", static_cast<int>(what.size()), what.data(), static_cast<unsigned long long>(got),
                static_cast<unsigned long long>(want), got == want ? "ok" : "MISMATCH");
    failures += got == want ? 0 : 1;
}

void select(blasius::slot slot, const blasius::provider_spec& spec) {
    const auto set = blasius::set_provider(slot, spec);
    if (!set) {
        std::printf("set_provider: %s\n", blasius::status_string(set.error()).data());
        std::exit(1);
    }
}

/** @brief The same calls from every thread at once: `n_dots` dot products and `n_solves` linear solves each. */
void work(bool ilp64) {
    const auto one_thread = [ilp64] {
        const std::array<double, 3> x{1, 2, 3};
        double sum = 0;
        for (int i = 0; i < n_dots; ++i) {
            sum += ilp64 ? cblas_ddot_64(3, x.data(), 1, x.data(), 1) : cblas_ddot(3, x.data(), 1, x.data(), 1);
        }
        for (int i = 0; i < n_solves; ++i) {
            // 2x + y = 5, x + 3y = 10: x = 1, y = 3.
            std::array<double, 4> a{2, 1, 1, 3};
            std::array<double, 2> b{5, 10};
            std::array<int, 2> pivots{};
            std::array<blasius_int64, 2> pivots_64{};
            const auto info = ilp64 ? LAPACKE_dgesv_64(101, 2, 1, a.data(), 2, pivots_64.data(), b.data(), 1)
                                    : LAPACKE_dgesv(101, 2, 1, a.data(), 2, pivots.data(), b.data(), 1);
            sum += info == 0 ? b[0] + b[1] : 1e6;
        }
        return sum;
    };
    std::array<double, n_threads> sums{};
    std::vector<std::thread> threads;
    for (double& sum : sums) {
        threads.emplace_back([&sum, &one_thread] { sum = one_thread(); });
    }
    for (auto& t : threads) {
        t.join();
    }
    std::uint64_t right = 0;
    for (const double sum : sums) {
        right += std::abs(sum - (14.0 * n_dots + 4.0 * n_solves)) < 1e-6 ? 1 : 0;
    }
    check("threads with the right results", right, n_threads);
}

/** @brief Count at one width, with the counting provider under the mangling `counting` names. */
void run(const blasius::provider_spec& counting, bool ilp64) {
    const auto slot = ilp64 ? blasius::dense_ilp64 : blasius::dense_lp64;
    const auto width = ilp64 ? blasius::width::ilp64 : blasius::width::lp64;
    const std::string dot = ilp64 ? "cblas_ddot_64" : "cblas_ddot";
    const std::string solve = ilp64 ? "LAPACKE_dgesv_64" : "LAPACKE_dgesv";

    std::printf("== %s: counting ==\n", ilp64 ? "ILP64" : "LP64");
    select(slot, counting);
    const auto calls = blasius::lookup_raw<std::uint64_t(const char*)>("counting_provider_calls", width);
    if (!calls) {
        std::printf("not the counting provider: %s\n", blasius::status_string(calls.error()).data());
        std::exit(1);
    }
    work(ilp64);
    check(dot, (*calls)(dot.c_str()), n_threads * n_dots);
    // Only calls that go through BLASius count: the BLAS calls a provider makes inside dgesv don't.
    check(solve, (*calls)(solve.c_str()), n_threads * n_solves);

    // What the wrapping hides: BLASius cannot set the wrapped provider's thread count.
    const auto info = blasius::get_slot_info(slot);
    check("thread control hidden", info && info->thread_control == blasius::thread_control::none ? 1 : 0, 1);

    std::puts("after a Swap to the provider itself, not counted:");
    const char* text = std::getenv(ilp64 ? "BLASIUS_COUNTED_ILP64_PROVIDER" : "BLASIUS_COUNTED_LP64_PROVIDER");
    std::array<char, 1024> storage{};
    const auto itself = blasius::provider_spec::parse(text != nullptr ? text : "shipped-baseline", storage);
    if (!itself) {
        std::printf("'%s' is not a provider spec\n", text);
        std::exit(1);
    }
    select(slot, *itself);
    work(ilp64);
    check(dot, (*calls)(dot.c_str()), n_threads * n_dots);

    std::puts("after a Swap back, counting goes on:");
    select(slot, counting);
    work(ilp64);
    check(dot, (*calls)(dot.c_str()), 2 * n_threads * n_dots);
    check(solve, (*calls)(solve.c_str()), 2 * n_threads * n_solves);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::puts("usage: counting_client COUNTING-PROVIDER [--lp64]");
        return 2;
    }
    run({.path = argv[1]}, false);
    if (argc < 3 || std::string_view(argv[2]) != "--lp64") { run({.path = argv[1], .suffix = "_64"}, true); }
    std::puts(failures == 0 ? "all checks passed" : "FAILED");
    return failures == 0 ? 0 : 1;
}
