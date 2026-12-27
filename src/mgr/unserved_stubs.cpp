// SPDX-License-Identifier: Apache-2.0
/**
 * @file unserved_stubs.cpp
 * @brief The typed Unserved stubs (unserved_stubs.hpp), instantiated from the generated table.
 *
 * Each stub is one instantiation of `unserved<Routine, Int, Params...>`: the
 * routine's own parameter types at one index width, so the stub surface calls
 * it through exactly the type it was declared with. The routine is a template
 * argument only to give each routine its own function, which a debugger or a
 * backtrace then names. generated/unserved_stubs.inc lists the instantiations,
 * one per LAPACKE routine that returns `lapack_int`.
 *
 * The Fortran stubs are instantiations of `reportInInfo<Int, Before...>`, one per position of INFO
 * and width.
 */
#include "unserved_stubs.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "blasius/blasius_lapack_info.h"
#include "blasius/blasius_types.h" // blasius_complex_float/double, blasius_select_fn: the generated parameter types

namespace blasius::detail {

namespace {

/**
 * @brief An Unserved call to `R` at index type `Int`: reads and writes no argument, so every output
 *        stays untouched, and returns the reserved `info`, sign-extended at ILP64.
 */
template <DenseRoutine R, class Int, class... Params>
Int unserved(Params... /*untouched*/) {
    return static_cast<Int>(BLASIUS_LAPACK_INFO_UNSERVED);
}

/** @brief A stub as a symbol-table entry: the generic pointer every entry holds. */
template <class Fn>
void* erase(Fn* fn) {
    return reinterpret_cast<void*>(fn);
}

/** @brief One row of the generated table. */
struct UnservedStub {
    DenseRoutine routine;
    void* stub;
};

// The generated table and its lookup: unservedStubFor<Int>(routine).
#include "generated/unserved_stubs.inc"

/** @brief The type of the I-th argument ahead of INFO: an address, as every FORTRAN 77 argument is. */
template <std::size_t I>
using Argument = const void*;

/**
 * @brief An Unserved call to a Fortran routine whose INFO follows sizeof...(Before) other arguments.
 *
 * The parameters put `info` where the platform's calling convention has it, in a register or on the
 * stack. The hidden lengths of CHARACTER arguments follow INFO; the caller passes and removes them,
 * so a function that declares none returns correctly.
 */
template <class Int, std::size_t... Before>
void reportInInfo(Argument<Before>... /*untouched*/, Int* info) {
    *info = static_cast<Int>(BLASIUS_LAPACK_INFO_UNSERVED);
}

/** @brief The stub for INFO as argument sizeof...(Before) + 1. */
template <class Int, std::size_t... Before>
void* infoStubAfter(std::index_sequence<Before...> /*before*/) {
    return erase(&reportInInfo<Int, Before...>);
}

/** @brief The last position of INFO in any routine. */
constexpr std::size_t kLastInfo = std::ranges::max(kFortranRoutines, {}, &FortranRoutineInfo::info).info;

/** @brief The stub for INFO as argument `info`, from 1 to kLastInfo. */
template <class Int>
void* infoStub(std::size_t info) {
    const auto stubs = []<std::size_t... I>(std::index_sequence<I...> /*positions*/) {
        return std::array<void*, kLastInfo>{infoStubAfter<Int>(std::make_index_sequence<I>{})...};
    }(std::make_index_sequence<kLastInfo>{});
    return stubs[info - 1];
}

} // namespace

void* unservedStub(DenseRoutine routine, config::IndexWidth width) {
    // The stub surfaces' own integer types (lapacke_stubs.cpp): `int`, and `long long` at ILP64.
    return width == config::IndexWidth::ILP64 ? unservedStubFor<long long>(routine) : unservedStubFor<int>(routine);
}

void* unservedStub(FortranRoutine routine, config::IndexWidth width) {
    const std::size_t info = kFortranRoutines[static_cast<std::size_t>(routine)].info;
    if (info == 0) { return nullptr; }
    return width == config::IndexWidth::ILP64 ? infoStub<std::int64_t>(info) : infoStub<std::int32_t>(info);
}

} // namespace blasius::detail
