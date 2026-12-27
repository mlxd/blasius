// SPDX-License-Identifier: Apache-2.0
/**
 * @file gaussian_process.cpp
 * @brief A smooth curve with error bars through noisy points, on BLASius.
 *
 * Gaussian process regression: from 400 noisy measurements of a curve we work out the curve at five
 * new points, and how sure we are at each. Then we do it again on every library you name:
 *
 * ./gaussian_process [LIBRARY]...
 *
 * docs/tutorials/cpp.md goes through it, and shows how to build and run it.
 */
#include <cmath>
#include <cstddef>
#include <exception>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <blasius/blasius.hpp>

namespace {

using numbers = std::vector<double>;

// The standard CBLAS values: BLASius takes plain integers.
constexpr int col_major = 102, no_trans = 111, trans = 112, lower = 122, non_unit = 131, left = 141;

// How alike the points of a and b are: 1 at the same place, less further away.
// The result is a matrix, column by column, with a row for each a and a column for each b.
numbers kernel(const numbers& a, const numbers& b) {
    numbers k;
    k.reserve(a.size() * b.size());
    for (const double q : b) {
        for (const double p : a) {
            k.push_back(std::exp(-(p - q) * (p - q) / 2));
        }
    }
    return k;
}

// Works out the curve and its error bars at five new points, and prints them.
void print_curve() {
    // 400 measurements of sin(x), each a little off.
    constexpr int n = 400;
    numbers x(n);
    numbers y(n);
    for (std::size_t i = 0; i < x.size(); ++i) {
        x[i] = 10.0 * static_cast<double>(i) / (n - 1);
        y[i] = std::sin(x[i]) + (0.1 * std::cos(37 * x[i]));
    }

    // Every point against every other one. The 0.01 says how noisy the measurements are.
    numbers k = kernel(x, x);
    for (std::size_t i = 0; i < k.size(); i += n + 1) {
        k[i] += 0.01;
    }

    // Find the weights for which k times the weights is y. L takes the place of k, and the weights that of y.
    if (LAPACKE_dpotrf(col_major, 'L', n, k.data(), n) != 0) {
        throw std::runtime_error("the Cholesky factorisation failed; more noise on the diagonal helps");
    }
    cblas_dtrsv(col_major, lower, no_trans, non_unit, n, k.data(), n, y.data(), 1);
    cblas_dtrsv(col_major, lower, trans, non_unit, n, k.data(), n, y.data(), 1);

    // The curve and its error bars at five new points.
    const numbers points{0.5, 2.5, 5.0, 7.5, 9.5};
    const int m = static_cast<int>(points.size());
    numbers v = kernel(x, points);
    numbers mean(points.size());
    cblas_dgemv(col_major, trans, n, m, 1.0, v.data(), n, y.data(), 1, 0.0, mean.data(), 1);
    cblas_dtrsm(col_major, left, lower, no_trans, non_unit, n, m, 1.0, k.data(), n, v.data(), n);

    std::cout << "     x   sin(x)    curve  error bar\n";
    for (std::size_t j = 0; j < points.size(); ++j) {
        const double* column = v.data() + (j * n);
        const double error = 2 * std::sqrt(1 - cblas_ddot(n, column, 1, column, 1));
        std::cout << std::format("{:6.4f}  {:7.4f}  {:7.4f}     {:6.4f}\n", points[j], std::sin(points[j]), mean[j], error);
    }
}

// Asks BLASius which library does the work.
std::string provider() {
    const auto info = blasius::get_slot_info(blasius::dense_lp64);
    if (!info) { throw std::runtime_error(std::string(blasius::status_string(info.error()))); }
    return info->provider_name.value_or("no library yet");
}

// Switches to another library, named as you'd name it in BLASIUS_DENSE_PROVIDER.
void switch_to(std::string_view name) {
    std::vector<char> text(name.size() + 1); // holds the strings of `spec`
    const auto spec = blasius::provider_spec::parse(name, text);
    if (!spec) { throw std::runtime_error(std::format("can't read '{}': {}", name, blasius::status_string(spec.error()))); }
    if (const auto done = blasius::set_provider(blasius::dense_lp64, *spec); !done) {
        throw std::runtime_error(std::format("can't use '{}': {}", name, blasius::status_string(done.error())));
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        print_curve();
        std::cout << "BLASius used " << provider() << '\n';

        for (const std::string_view name : std::vector<std::string_view>(argv + 1, argv + argc)) {
            switch_to(name);
            print_curve();
            std::cout << "BLASius used " << provider() << '\n';
        }
    } catch (const std::exception& problem) {
        std::cerr << problem.what() << '\n';
        return 1;
    }
    return 0;
}
