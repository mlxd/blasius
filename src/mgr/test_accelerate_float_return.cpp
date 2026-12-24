// SPDX-License-Identifier: Apache-2.0
/**
 * @file test_accelerate_float_return.cpp
 * @brief macOS only: every LAPACKE routine that returns `float`, served by the
 *        LAPACKE Adapter over Accelerate's `$NEWLAPACK` family, returns a
 *        correct `float`.
 *
 * Accelerate's legacy family follows the f2c convention, where a REAL
 * function returns `double`; the Adapter assumes `$NEWLAPACK` does not.
 * If a routine here fails, its Fortran routine returns `double` on this
 * macOS, and the Accelerate preset must list it as an exclusion so it
 * becomes a Gap.
 *
 * Inputs are small integers, so every expected value is exact in `float`.
 */
// The tests spell their 64-bit indices `long long`.
#define BLASIUS_INT64 long long
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <set>
#include <string>
#include <type_traits>
#include <utility>

#include "blasius/blasius.h"
#include "dispatch_table.hpp"
#include "generated/dense_signatures.hpp"
#include "test_presets.hpp"

using namespace blasius;
namespace cfg = blasius::config;

namespace {

/** @brief The result type of a function type. */
template <class F>
struct Result;
/** @brief The result type of `R(P...)`. */
template <class R, class... P>
struct Result<R(P...)> {
    using type = R; /**< `R`. */
};

/** @brief Whether each dense routine returns `float` (its LP64 type; the result does not depend on the width). */
template <std::size_t... I>
constexpr std::array<bool, sizeof...(I)> returnsFloat(std::index_sequence<I...> /*routines*/) {
    return {
        std::is_same_v<typename Result<detail::SignatureAt<static_cast<detail::DenseRoutine>(I), cfg::IndexWidth::LP64>>::type, float>...};
}

/** @brief Every LAPACKE routine in the generated table whose return type is `float`. */
std::set<std::string> floatReturning() {
    constexpr auto kFloat = returnsFloat(std::make_index_sequence<detail::kDenseRoutineCount>{});
    std::set<std::string> names;
    for (std::size_t i = detail::kCblasRoutineCount; i < detail::kDenseRoutineCount; ++i) {
        if (kFloat[i]) { names.emplace(detail::kRoutineNames[i]); }
    }
    return names;
}

/** @brief Swap the process-wide table to Accelerate at `width`. */
void useAccelerate(cfg::IndexWidth width) {
    const auto c = test::presetConfig("accelerate", width);
    REQUIRE_FALSE(c.lib_path.empty());
    REQUIRE(DispatchTable::instance().swap(c).has_value());
}

constexpr int kColMajor = 102;

// 2x2, column-major. Real: max |a| is 7, in the upper triangle. Complex: max
// |a| is |3+4i| = 5, in the upper triangle; the diagonal is real (Hermitian).
const float kReal[4] = {1.0F, 0.0F, -7.0F, 2.0F};
const blasius_complex_float kComplex[4] = {
    {.real = 2.0F, .imag = 0.0F},
    {.real = 0.0F, .imag = 0.0F},
    {.real = 3.0F, .imag = 4.0F},
    {.real = 1.0F, .imag = 0.0F},
};

} // namespace

TEST_CASE("Every float-returning LAPACKE routine returns float through the Adapter over Accelerate", "[accelerate][adapter_route]") {
    const auto expected = floatReturning();
    REQUIRE(expected.size() == 20);

    for (const auto width : {cfg::IndexWidth::LP64, cfg::IndexWidth::ILP64}) {
        useAccelerate(width);
        auto& table = DispatchTable::instance();
        for (const auto& name : expected) {
            INFO(name);
            const auto route = table.routeOf(name, width);
            REQUIRE(route.has_value());
            CHECK(route->route == Route::Adapter);
        }

        std::set<std::string> checked;
        float work[2] = {};
        const auto check = [&](const char* name, float got, float want) {
            INFO(name << " (" << (width == cfg::IndexWidth::ILP64 ? "ilp64" : "lp64") << ")");
            CHECK(got == want);
            checked.emplace(name);
        };
        // Accelerate's slapy3 is one unit in the last place off on x86_64.
        const auto check_near = [&](const char* name, float got, float want) {
            INFO(name << " (" << (width == cfg::IndexWidth::ILP64 ? "ilp64" : "lp64") << ")");
            CHECK(std::abs(got - want) <= FLT_EPSILON * want);
            checked.emplace(name);
        };
        if (width == cfg::IndexWidth::LP64) {
            check("LAPACKE_slange", LAPACKE_slange(kColMajor, 'M', 2, 2, kReal, 2), 7.0F);
            check("LAPACKE_slange_work", LAPACKE_slange_work(kColMajor, 'M', 2, 2, kReal, 2, work), 7.0F);
            check("LAPACKE_slansy", LAPACKE_slansy(kColMajor, 'M', 'U', 2, kReal, 2), 7.0F);
            check("LAPACKE_slansy_work", LAPACKE_slansy_work(kColMajor, 'M', 'U', 2, kReal, 2, work), 7.0F);
            check("LAPACKE_slantr", LAPACKE_slantr(kColMajor, 'M', 'U', 'N', 2, 2, kReal, 2), 7.0F);
            check("LAPACKE_slantr_work", LAPACKE_slantr_work(kColMajor, 'M', 'U', 'N', 2, 2, kReal, 2, work), 7.0F);
            check("LAPACKE_clange", LAPACKE_clange(kColMajor, 'M', 2, 2, kComplex, 2), 5.0F);
            check("LAPACKE_clange_work", LAPACKE_clange_work(kColMajor, 'M', 2, 2, kComplex, 2, work), 5.0F);
            check("LAPACKE_clanhe", LAPACKE_clanhe(kColMajor, 'M', 'U', 2, kComplex, 2), 5.0F);
            check("LAPACKE_clanhe_work", LAPACKE_clanhe_work(kColMajor, 'M', 'U', 2, kComplex, 2, work), 5.0F);
            check("LAPACKE_clansy", LAPACKE_clansy(kColMajor, 'M', 'U', 2, kComplex, 2), 5.0F);
            check("LAPACKE_clansy_work", LAPACKE_clansy_work(kColMajor, 'M', 'U', 2, kComplex, 2, work), 5.0F);
            check("LAPACKE_clantr", LAPACKE_clantr(kColMajor, 'M', 'U', 'N', 2, 2, kComplex, 2), 5.0F);
            check("LAPACKE_clantr_work", LAPACKE_clantr_work(kColMajor, 'M', 'U', 'N', 2, 2, kComplex, 2, work), 5.0F);
            check("LAPACKE_slapy2", LAPACKE_slapy2(3.0F, 4.0F), 5.0F);
            check("LAPACKE_slapy2_work", LAPACKE_slapy2_work(3.0F, 4.0F), 5.0F);
            check_near("LAPACKE_slapy3", LAPACKE_slapy3(2.0F, 3.0F, 6.0F), 7.0F);
            check_near("LAPACKE_slapy3_work", LAPACKE_slapy3_work(2.0F, 3.0F, 6.0F), 7.0F);
            check("LAPACKE_slamch", LAPACKE_slamch('O'), FLT_MAX);
            check("LAPACKE_slamch_work", LAPACKE_slamch_work('O'), FLT_MAX);
            // Relative machine precision: 2^-24 with rounding (LAPACK 3.x), or FLT_EPSILON.
            const float eps = LAPACKE_slamch('E');
            CHECK((eps == FLT_EPSILON * 0.5F || eps == FLT_EPSILON));
        } else {
            check("LAPACKE_slange", LAPACKE_slange_64(kColMajor, 'M', 2, 2, kReal, 2), 7.0F);
            check("LAPACKE_slange_work", LAPACKE_slange_work_64(kColMajor, 'M', 2, 2, kReal, 2, work), 7.0F);
            check("LAPACKE_slansy", LAPACKE_slansy_64(kColMajor, 'M', 'U', 2, kReal, 2), 7.0F);
            check("LAPACKE_slansy_work", LAPACKE_slansy_work_64(kColMajor, 'M', 'U', 2, kReal, 2, work), 7.0F);
            check("LAPACKE_slantr", LAPACKE_slantr_64(kColMajor, 'M', 'U', 'N', 2, 2, kReal, 2), 7.0F);
            check("LAPACKE_slantr_work", LAPACKE_slantr_work_64(kColMajor, 'M', 'U', 'N', 2, 2, kReal, 2, work), 7.0F);
            check("LAPACKE_clange", LAPACKE_clange_64(kColMajor, 'M', 2, 2, kComplex, 2), 5.0F);
            check("LAPACKE_clange_work", LAPACKE_clange_work_64(kColMajor, 'M', 2, 2, kComplex, 2, work), 5.0F);
            check("LAPACKE_clanhe", LAPACKE_clanhe_64(kColMajor, 'M', 'U', 2, kComplex, 2), 5.0F);
            check("LAPACKE_clanhe_work", LAPACKE_clanhe_work_64(kColMajor, 'M', 'U', 2, kComplex, 2, work), 5.0F);
            check("LAPACKE_clansy", LAPACKE_clansy_64(kColMajor, 'M', 'U', 2, kComplex, 2), 5.0F);
            check("LAPACKE_clansy_work", LAPACKE_clansy_work_64(kColMajor, 'M', 'U', 2, kComplex, 2, work), 5.0F);
            check("LAPACKE_clantr", LAPACKE_clantr_64(kColMajor, 'M', 'U', 'N', 2, 2, kComplex, 2), 5.0F);
            check("LAPACKE_clantr_work", LAPACKE_clantr_work_64(kColMajor, 'M', 'U', 'N', 2, 2, kComplex, 2, work), 5.0F);
            check("LAPACKE_slapy2", LAPACKE_slapy2_64(3.0F, 4.0F), 5.0F);
            check("LAPACKE_slapy2_work", LAPACKE_slapy2_work_64(3.0F, 4.0F), 5.0F);
            check_near("LAPACKE_slapy3", LAPACKE_slapy3_64(2.0F, 3.0F, 6.0F), 7.0F);
            check_near("LAPACKE_slapy3_work", LAPACKE_slapy3_work_64(2.0F, 3.0F, 6.0F), 7.0F);
            check("LAPACKE_slamch", LAPACKE_slamch_64('O'), FLT_MAX);
            check("LAPACKE_slamch_work", LAPACKE_slamch_work_64('O'), FLT_MAX);
        }
        // Every float-returning routine in the table was called.
        CHECK(checked == expected);
    }
}
