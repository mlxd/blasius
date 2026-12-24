// SPDX-License-Identifier: Apache-2.0
/**
 * @file blasius_consumer.cpp
 * @brief The BLASius Consumer of the coexistence tests: a shared library linked to
 *        libblasius that calls only its prefixed names.
 */
#include "blasius_consumer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <blasius/blasius.h>
#include <blasius/blasius_config.h>
#include <blasius/blasius_runtime.h>

#ifdef COEXIST_FORTRAN_NAMES
extern "C" {
void blasius_dgemm_(const char*, const char*, const int*, const int*, const int*, const double*, const double*, const int*, const double*,
                    const int*, const double*, double*, const int*, std::size_t, std::size_t);
void blasius_dgemm_64_(const char*, const char*, const std::int64_t*, const std::int64_t*, const std::int64_t*, const double*,
                       const double*, const std::int64_t*, const double*, const std::int64_t*, const double*, double*, const std::int64_t*,
                       std::size_t, std::size_t);
}
#endif

namespace {

blasius_slot slot(bool ilp64) { return ilp64 ? BLASIUS_DENSE_ILP64 : BLASIUS_DENSE_LP64; }

const char* select(bool ilp64, const blasius_provider_spec& spec) {
    // On a Slot not used yet the first request is only a setting. Loading makes it the
    // Active provider, and the second request is then a Swap, whose status says what happened.
    if (const blasius_status st = blasius_set_provider(slot(ilp64), &spec); st != BLASIUS_STATUS_OK) { return blasius_status_string(st); }
    std::array<blasius_slot_status, 4> loaded{};
    std::size_t n = 0;
    (void)blasius_load_all(loaded.data(), loaded.size(), &n);
    return blasius_status_string(blasius_set_provider(slot(ilp64), &spec));
}

const char* swapTo(bool ilp64, const char* path, const char* suffix) {
    blasius_provider_spec s{};
    s.path = path;
    s.suffix = suffix;
    return select(ilp64, s);
}

const char* swapToWord(bool ilp64, const char* word) {
    blasius_provider_spec s{};
    s.name = word;
    return select(ilp64, s);
}

const char* provider(bool ilp64) {
    static std::string path;
    std::vector<char> buf(16384);
    blasius_slot_info info{};
    path.clear();
    if (blasius_get_slot_info(slot(ilp64), &info, buf.data(), buf.size(), nullptr) == BLASIUS_STATUS_OK && info.library_path != nullptr) {
        path = info.library_path;
    }
    return path.c_str();
}

long long dgesv(bool ilp64, int n, double* a, double* b) {
    if (ilp64) {
        std::vector<std::int64_t> pivots(static_cast<std::size_t>(n));
        return blasius_LAPACKE_dgesv_64(102, n, 1, a, n, pivots.data(), b, n);
    }
    std::vector<std::int32_t> pivots(static_cast<std::size_t>(n));
    return blasius_LAPACKE_dgesv(102, n, 1, a, n, pivots.data(), b, n);
}

long long dsyevd(bool ilp64, int n, double* a, double* w) {
    return ilp64 ? blasius_LAPACKE_dsyevd_64(102, 'V', 'U', n, a, n, w) : blasius_LAPACKE_dsyevd(102, 'V', 'U', n, a, n, w);
}

const coexist::BlasiusConsumer kConsumer{
    .cblas = {
              [](const double* a, const double* b, double* c) { blasius_cblas_dgemm(102, 111, 111, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2); },
              [](const double* a,                                                                                                                               const double* b, double* c) { blasius_cblas_dgemm_64(102, 111, 111, 2, 2, 2, 1.0, a, 2, b, 2, 0.0, c, 2); }},
#ifdef COEXIST_FORTRAN_NAMES
    .fortran = {[](const double* a, const double* b, double* c) {
                    const int n = 2;
                    const double one = 1.0;
                    const double zero = 0.0;
                    blasius_dgemm_("N", "N", &n, &n, &n, &one, a, &n, b, &n, &zero, c, &n, 1, 1);
                },                                                                        [](const double* a, const double* b, double* c) {
                    const std::int64_t n = 2;
                    const double one = 1.0;
                    const double zero = 0.0;
                    blasius_dgemm_64_("N", "N", &n, &n, &n, &one, a, &n, b, &n, &zero, c, &n, 1, 1);
                }                                                                          },
#else
    .fortran = {nullptr, nullptr},
#endif
    .swapTo = swapTo,
    .swapToWord = swapToWord,
    .provider = provider,
    .dgesv = dgesv,
    .dsyevd = dsyevd,
};

} // namespace

extern "C" const coexist::BlasiusConsumer* coexist_blasius_consumer() { return &kConsumer; }
