// SPDX-License-Identifier: Apache-2.0
/**
 * @file probe.cpp
 * @brief A Consumer extension module that calls into libblasius: the version, and one BLAS call
 *        that loads the Shipped baseline.
 */
#include <nanobind/nanobind.h>
#include <string_view>

#include <blasius/blasius.h>
#include <blasius/blasius.hpp>

namespace nb = nanobind;

NB_MODULE(_probe, m) {
    m.def("version", [] {
        const std::string_view v = blasius::version();
        return nb::str(v.data(), v.size());
    });
    m.def("ddot", [] {
        const double x[3] = {1.0, 2.0, 3.0};
        const double y[3] = {4.0, 5.0, 6.0};
        return cblas_ddot(3, x, 1, y, 1);
    });
}
