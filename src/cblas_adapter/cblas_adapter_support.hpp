// SPDX-License-Identifier: Apache-2.0
/**
 * @file cblas_adapter_support.hpp
 * @brief What the CBLAS Adapter's generated wrappers
 *        (generated/cblas_wrappers.inc) are written in: typed access to the
 *        bound Fortran table, enum-to-character mapping, the conjugation
 *        helpers of netlib's row-major paths, and error reporting.
 *
 * Included by cblas_adapter.cpp only.
 */
#ifndef BLASIUS_CBLAS_ADAPTER_CBLAS_ADAPTER_SUPPORT_HPP
#define BLASIUS_CBLAS_ADAPTER_CBLAS_ADAPTER_SUPPORT_HPP
#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string_view>

#include "cblas_adapter.hpp"
#include "cblas_adapter/generated/fortran_blas.hpp"
#include "compiler.hpp"

namespace blasius::cblas_adapter::detail {

/** @brief How the provider's Fortran functions return a REAL or COMPLEX result. */
using Returns = config::FortranReturns;

/**
 * @brief A hidden Fortran string length (gfortran and Flang: size_t, after the arguments).
 *
 * Always passed, 1 per char.
 */
using FLen = std::size_t;

/**
 * @brief A Fortran COMPLEX result.
 *
 * Returned by value, a struct of two floats or two doubles is classified like C `_Complex` on the
 * x86-64 SysV and AAPCS64 ABIs (the `gnu` convention); the other conventions write it through a
 * hidden first argument.
 */
template <class T>
struct Complex {
    T re; /**< real part */
    T im; /**< imaginary part */
};

/** @brief The index width of a wrapper's integer type (int: LP64, long long: ILP64). */
template <class Int>
constexpr IndexWidth widthOf() {
    static_assert(sizeof(Int) == 4 || sizeof(Int) == 8, "CBLAS integers are 32 or 64 bits");
    return sizeof(Int) == 4 ? IndexWidth::LP64 : IndexWidth::ILP64;
}

// Defined in cblas_adapter.cpp.

/**
 * @brief BLAS routine `index` (blas::kNames) of the table bound to this thread at `width`.
 *
 * Never null: a missing table or routine is logged and aborts, since a wrapper has no way to report
 * it (the Adapter-or-Gap check runs first).
 */
[[nodiscard]] void* boundBlas(IndexWidth width, int index);
/**
 * @brief Fortran return convention of the table bound to this thread at `width`; aborts like
 *        boundBlas when none is bound.
 */
[[nodiscard]] Returns boundReturns(IndexWidth width);
/** @brief Logs a bad enum argument: `argno` is its position in the CBLAS call. */
void reportBadArg(IndexWidth width, std::string_view routine, int argno, int value);
/** @brief Logs a failed allocation of a row-major conjugated copy. */
void reportNoMemory(IndexWidth width, std::string_view routine);

/** @brief A Fortran routine callable as the function type `Sig`; defined for `R(A...)` below. */
template <class Sig>
class FortranFn;

/**
 * @brief A provider's Fortran routine, called through the Adapter's spelling of its signature.
 *
 * The Adapter spells a routine's types its own way: the ILP64 index is `long long` and a COMPLEX
 * result is detail::Complex. A provider spells them its own way (`int64_t`, which is `long` on
 * LP64 Linux; a struct of its own, or C `_Complex`): distinct types with the same representation
 * and calling convention, which the Adapter cannot know. Clang's function-type check (UBSan
 * `function`) compares the two when the callee was itself compiled with it, which only BLASius's
 * own Fortran fixtures are, never a real provider. So the one call into the provider is made here,
 * with the check off, as the LAPACKE composite does (lapacke_composite.cpp).
 *
 * @tparam R The routine's result type.
 * @tparam A The routine's parameter types.
 */
template <class R, class... A>
class FortranFn<R(A...)> {
  public:
    /** @brief The routine at `fn`, which must have the signature `R(A...)` up to type spelling. */
    explicit FortranFn(void* fn) noexcept : fn_{reinterpret_cast<R (*)(A...)>(fn)} {}

    /** @brief Calls the routine. */
    BLASIUS_NO_SANITIZE_FUNCTION R operator()(A... args) const { return fn_(args...); }

  private:
    R (*fn_)(A...);
};

/** @brief The Fortran routine at `fn`, callable as the function type `Sig` (FortranFn). */
template <class Sig>
FortranFn<Sig> as(void* fn) {
    return FortranFn<Sig>{fn};
}

/** @brief BLAS routine `index` of the table bound at the width of `Int`. */
template <class Int>
void* fortranSymbol(int index) {
    return boundBlas(widthOf<Int>(), index);
}

/** @brief BLAS routine `index` of the bound table, as the Fortran signature `Sig`. */
template <class Sig, class Int>
FortranFn<Sig> fortran(int index) {
    return as<Sig>(fortranSymbol<Int>(index));
}

/** @brief boundReturns() at the width of `Int`. */
template <class Int>
Returns boundReturns() {
    return boundReturns(widthOf<Int>());
}

/** @brief reportBadArg() at the width of `Int`. */
template <class Int>
void badArg(std::string_view routine, int argno, int value) {
    reportBadArg(widthOf<Int>(), routine, argno, value);
}

/** @brief reportNoMemory() at the width of `Int`. */
template <class Int>
void noMemory(std::string_view routine) {
    reportNoMemory(widthOf<Int>(), routine);
}

/** @brief One row of an enum-to-character mapping. */
struct CharCode {
    int value; /**< the CBLAS enum value, as int */
    char code; /**< the Fortran character it maps to */
};

/** @brief The Fortran character `map` gives `value`, or '\0' for a value it lacks. */
constexpr char encode(int value, std::initializer_list<CharCode> map) {
    for (const auto& c : map) {
        if (c.value == value) { return c.code; }
    }
    return '\0';
}

/** @brief `conj(*s)` for a complex scalar passed as `const void*`. */
template <class T>
std::array<T, 2> conjugated(const void* s) {
    std::array<T, 2> v{};
    std::memcpy(v.data(), s, sizeof v);
    v[1] = -v[1];
    return v;
}

/** @brief Conjugates the `n` complex elements of a vector with stride `inc` in place. */
template <class T, class Int>
void conjInPlace(void* v, Int n, Int inc) {
    if (n <= 0) { return; }
    auto* p = static_cast<T*>(v);
    const Int step = 2 * (inc < 0 ? -inc : inc);
    const Int count = inc == 0 ? 1 : n; // a zero stride names one element
    for (Int k = 0; k < count; ++k) {
        p[(k * step) + 1] = -p[(k * step) + 1];
    }
}

/**
 * @brief The conjugated copy netlib's row-major paths make.
 *
 * The `n` complex elements of a vector with stride `inc`, conjugated, in
 * order, into a buffer from plain malloc (stride 1). With n <= 0 nothing is
 * copied and the vector itself is passed. malloc, as netlib does, so a failed
 * allocation is something the wrapper reports (noMemory()) and returns from,
 * not an exception thrown into a C caller.
 *
 * @tparam T   The real type of one component (float or double).
 * @tparam Int The wrapper's integer type.
 */
template <class T, class Int>
class ConjCopy {
  public:
    /**
     * @brief Copy and conjugate the vector; check operator bool() before use.
     * @param[in] v The vector's first element; not modified, and must outlive the copy.
     * @param n     Number of complex elements.
     * @param inc   Stride in complex elements; may be negative or zero.
     */
    ConjCopy(const void* v, Int n, Int inc) : source_{v}, inc_{inc} {
        if (n <= 0) { return; }
        // NOLINTNEXTLINE(bugprone-sizeof-expression): two reals per complex element
        buffer_ = static_cast<T*>(std::malloc(sizeof(T) * 2 * static_cast<std::size_t>(n)));
        if (buffer_ == nullptr) {
            failed_ = true;
            return;
        }
        const auto* src = static_cast<const T*>(v);
        const Int step = 2 * (inc < 0 ? -inc : inc);
        for (Int k = 0; k < n; ++k) {
            // Element k of a vector with a negative stride is the (n-1-k)th in memory.
            const Int from = (inc < 0 ? n - 1 - k : k) * step;
            buffer_[2 * k] = src[from];
            buffer_[(2 * k) + 1] = -src[from + 1];
        }
        inc_ = 1;
    }
    ~ConjCopy() { std::free(buffer_); }
    ConjCopy(const ConjCopy&) = delete;
    ConjCopy& operator=(const ConjCopy&) = delete;
    ConjCopy(ConjCopy&&) = delete;
    ConjCopy& operator=(ConjCopy&&) = delete;

    /** @brief False when malloc failed; the wrapper then reports it and returns. */
    explicit operator bool() const noexcept { return !failed_; }
    /** @brief The vector to pass on: the copy, or the original when nothing was copied. */
    [[nodiscard]] const void* data() const noexcept { return buffer_ != nullptr ? buffer_ : source_; }
    /** @brief The stride to pass on (1 for the copy), by address as Fortran takes it. */
    [[nodiscard]] const Int* inc() const noexcept { return &inc_; }

  private:
    const void* source_;
    T* buffer_ = nullptr;
    Int inc_;
    bool failed_ = false;
};

/** @brief One routine of the generated table. */
struct RoutineRow {
    std::string_view name; /**< "cblas_dgemm" */
    std::string_view deps; /**< space-separated Fortran routines, "dgemm" */
    Entry lp64;            /**< the LP64 instantiation of the wrapper */
    Entry ilp64;           /**< the ILP64 instantiation */
};

/** @brief A wrapper instantiation, type-erased for the routine table. */
template <class Fn>
Entry toEntry(Fn* fn) {
    return reinterpret_cast<Entry>(fn);
}

} // namespace blasius::cblas_adapter::detail

#endif // BLASIUS_CBLAS_ADAPTER_CBLAS_ADAPTER_SUPPORT_HPP
