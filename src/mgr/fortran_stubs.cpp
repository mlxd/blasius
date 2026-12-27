// SPDX-License-Identifier: Apache-2.0
/**
 * @file fortran_stubs.cpp
 * @brief The Fortran entry points: one typed function per routine and width.
 *
 * `blasius_dgemm_` takes 32-bit integers and `blasius_dgemm_64_` 64-bit ones. The build makes a list
 * of their signatures, one row per routine, from a record of what Reference-LAPACK declares
 * (tools/gen_fortran_signatures.py). Each kind of row is a macro below, because only the preprocessor can make a function's
 * name, and the call into the provider is a template. The list is included once per width.
 *
 * A stub passes on the arguments that the pinned release declares, and no others. The hidden length
 * of a CHARACTER argument is one that a Fortran caller passes and most C callers leave out. So a stub
 * doesn't declare it, and passes 1 for each CHARACTER(1) argument, as LAPACK's own lapack.h does. The
 * few routines that take text of any length declare theirs, and their callers must pass them.
 *
 * Six routines have a COMPLEX result, for which standard C++ has no type that matches Fortran's. C has one,
 * so fortran_complex.c defines those entry points and this file has the half that calls the provider.
 */
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "blasius/blasius_types.h"
#include "fortran_complex.h"
#include "stub_dispatch.hpp"

using blasius::config::IndexWidth;
using blasius::detail::DenseRoutine;
using blasius::detail::FortranRoutine;
using blasius::detail::ProviderFn;
using blasius::detail::stubTarget;

namespace {

/** @brief A width's INTEGER. */
template <IndexWidth W>
using FortranInt = std::conditional_t<W == IndexWidth::LP64, std::int32_t, std::int64_t>;

/**
 * @brief A dot product with a COMPLEX result, through the CBLAS routine that writes the result to
 *        an address.
 *
 * How a Fortran function returns COMPLEX depends on the compiler (`fortran_returns` in a provider's
 * preset). The entry points offer one convention, gfortran's and Flang's (fortran_complex.c). The CBLAS
 * form is the same for every provider, and the CBLAS route already calls each provider's Fortran
 * function by that provider's convention when it has no CBLAS.
 */
template <IndexWidth W, DenseRoutine R>
void dot(FortranInt<W> n, const void* x, FortranInt<W> incx, const void* y, FortranInt<W> incy, void* result) {
    using Sig = void(FortranInt<W>, const void*, FortranInt<W>, const void*, FortranInt<W>, void*);
    ProviderFn<Sig>{reinterpret_cast<Sig*>(stubTarget(W, R))}(n, x, incx, y, incy, result);
}

/**
 * @brief x / y through the provider's ?LADIV subroutine for the matching REAL type, which stores the
 *        two parts of the quotient.
 *
 * The reference's CLADIV and ZLADIV do the same, and a subroutine has no return convention.
 */
template <IndexWidth W, FortranRoutine R, class Real>
void divide(const void* x, const void* y, void* result) {
    using Sig = void(const Real*, const Real*, const Real*, const Real*, Real*, Real*);
    const auto* a = static_cast<const Real*>(x);
    const auto* b = static_cast<const Real*>(y);
    auto* q = static_cast<Real*>(result);
    ProviderFn<Sig>{reinterpret_cast<Sig*>(stubTarget(W, R))}(a, a + 1, b, b + 1, q, q + 1);
}

/**
 * @brief The Active provider's routine.
 *
 * One copy per width, and not one in each of its two thousand stubs. That makes 0.62 MB of code out
 * of 1.26 MB, and costs a call about a nanosecond. noexcept, because the lookup must not unwind into Fortran.
 */
template <IndexWidth W>
[[gnu::noinline]] void* target(FortranRoutine routine) noexcept {
    return stubTarget(W, routine);
}

/** @brief Calls the provider's routine with exactly the arguments given. */
template <IndexWidth W, FortranRoutine R, class Ret>
struct CallAsDeclared {
    template <class... P>
    Ret operator()(P... args) const {
        using Sig = Ret(P...);
        return ProviderFn<Sig>{reinterpret_cast<Sig*>(target<W>(R))}(args...);
    }
};

/** @brief The type of the hidden length of the I-th CHARACTER argument: the same for each. */
template <std::size_t I>
using HiddenLength = std::size_t;

/**
 * @brief Calls the provider's routine with a hidden length of 1 for each CHARACTER(1) argument.
 *
 * Fortran compilers pass the lengths after all other arguments. A provider without them doesn't look
 * there.
 */
template <IndexWidth W, FortranRoutine R, class Ret>
struct CallWithLengths {
    template <class... P>
    Ret operator()(P... args) const {
        constexpr auto kLengths = (std::size_t{0} + ... + std::size_t{std::is_same_v<P, char*>});
        return [&]<std::size_t... I>(std::index_sequence<I...> /*lengths*/) {
            return CallAsDeclared<W, R, Ret>{}(args..., HiddenLength<I>{1}...);
        }(std::make_index_sequence<kLengths>{});
    }
};

/**
 * @brief Calls the provider's ?LASYF_AA or ?LAHEF_AA with an INFO of the stub's own ahead of the
 *        hidden length.
 *
 * LAPACK 3.7.0 had an INFO at the end of these six, and later releases don't. oneMKL still has it, and
 * its 32-bit interface writes there. Called with the arguments of LAPACK 3.12.1 alone, it would take the
 * hidden length for the address of INFO. A provider without INFO finds an address where the length would
 * be, and doesn't read it: UPLO is one character whatever the length says. So one call serves both, and a
 * caller that passes oneMKL's INFO gets nothing back in it.
 */
template <IndexWidth W, FortranRoutine R, class Ret>
struct CallWithSpareInfo {
    template <class... P>
    Ret operator()(P... args) const {
        FortranInt<W> spare = 0;
        return CallAsDeclared<W, R, Ret>{}(args..., &spare, std::size_t{1});
    }
};

} // namespace

extern "C" {

// One stub per row of the list, exported as `stub`; `rule` names one of the three calls above.
// STUB_WIDTH and STUB_NAME say which width the list is read for.
#define BLASIUS_FORTRAN_STUB(rule, ret, stub, name, params, args)                           \
    BLASIUS_API ret stub params {                                                           \
        constexpr Call##rule<IndexWidth::STUB_WIDTH, FortranRoutine::name, ret> provider{}; \
        return provider args;                                                               \
    }
#define BL_FORTRAN_FN(ret, name, params, args)      BLASIUS_FORTRAN_STUB(WithLengths, ret, STUB_NAME(name), name, params, args)
#define BL_FORTRAN_TEXT(ret, name, params, args)    BLASIUS_FORTRAN_STUB(AsDeclared, ret, STUB_NAME(name), name, params, args)
#define BL_FORTRAN_INFO(ret, name, params, args)    BLASIUS_FORTRAN_STUB(WithSpareInfo, ret, STUB_NAME(name), name, params, args)
#define BL_FORTRAN_COMPLEX(ret, name, params, args) // fortran_complex.c

#define BLASIUS_INT                                 std::int32_t
#define STUB_WIDTH                                  LP64
#define STUB_NAME(name)                             blasius_##name##_
#include "generated/fortran_signatures.inc"
#undef BLASIUS_INT
#undef STUB_WIDTH
#undef STUB_NAME

#define BLASIUS_INT     std::int64_t
#define STUB_WIDTH      ILP64
#define STUB_NAME(name) blasius_##name##_64_
#include "generated/fortran_signatures.inc"
#undef BLASIUS_INT
#undef STUB_WIDTH
#undef STUB_NAME

#undef BL_FORTRAN_FN
#undef BL_FORTRAN_TEXT
#undef BL_FORTRAN_INFO
#undef BL_FORTRAN_COMPLEX
#undef BLASIUS_FORTRAN_STUB

// What fortran_complex.c calls for the six with a COMPLEX result. First a dot product, both widths.
#define BLASIUS_FORTRAN_DOT(name)                                                                                                        \
    void blasius_detail_##name##_(std::int32_t n, const void* x, std::int32_t incx, const void* y, std::int32_t incy, void* result) {    \
        dot<IndexWidth::LP64, DenseRoutine::cblas_##name##_sub>(n, x, incx, y, incy, result);                                            \
    }                                                                                                                                    \
    void blasius_detail_##name##_64_(std::int64_t n, const void* x, std::int64_t incx, const void* y, std::int64_t incy, void* result) { \
        dot<IndexWidth::ILP64, DenseRoutine::cblas_##name##_sub>(n, x, incx, y, incy, result);                                           \
    }

BLASIUS_FORTRAN_DOT(cdotc)
BLASIUS_FORTRAN_DOT(cdotu)
BLASIUS_FORTRAN_DOT(zdotc)
BLASIUS_FORTRAN_DOT(zdotu)

#undef BLASIUS_FORTRAN_DOT

void blasius_detail_cladiv_(const void* x, const void* y, void* result) {
    divide<IndexWidth::LP64, FortranRoutine::sladiv, float>(x, y, result);
}
void blasius_detail_cladiv_64_(const void* x, const void* y, void* result) {
    divide<IndexWidth::ILP64, FortranRoutine::sladiv, float>(x, y, result);
}
void blasius_detail_zladiv_(const void* x, const void* y, void* result) {
    divide<IndexWidth::LP64, FortranRoutine::dladiv, double>(x, y, result);
}
void blasius_detail_zladiv_64_(const void* x, const void* y, void* result) {
    divide<IndexWidth::ILP64, FortranRoutine::dladiv, double>(x, y, result);
}

} // extern "C"
