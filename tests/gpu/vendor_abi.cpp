// SPDX-License-Identifier: Apache-2.0
/**
 * @file vendor_abi.cpp
 * @brief Compares cublas.hpp, which states cuBLAS's ABI in BLASius's own words, with the vendor's
 *        own header: every signature, name, enum value and status number.
 *
 * The comparison is in static assertions, so compiling this file is the check (check_vendor_abi.py).
 * It is no part of the build, which needs no CUDA toolkit. `WIDE_INDEX` is the integer type expected
 * of the 64-bit names; the test sets it to a wrong one to see the check fail.
 */
#include <cstdint>
#include <cublas_v2.h>
#include <type_traits>

#include "cublas.hpp"

#ifndef WIDE_INDEX
#define WIDE_INDEX std::int64_t
#endif

namespace {

namespace cublas = blasius::gpu::cublas;
using blasius::abi::complex_double;
using blasius::abi::complex_float;

/** @brief A parameter type as the calling convention sees it: any pointer is `void*`, an enum its integer. */
template <class T>
struct Plain {
    using type = T;
};
template <class T>
    requires std::is_pointer_v<T>
struct Plain<T> {
    using type = void*;
};
template <class T>
    requires std::is_enum_v<T>
struct Plain<T> {
    static_assert(sizeof(T) == sizeof(int));
    using type = int;
};

/** @brief A function pointer type with every type made Plain. */
template <class F>
struct Signature;
template <class R, class... A>
struct Signature<R (*)(A...)> {
    using type = typename Plain<R>::type (*)(typename Plain<A>::type...);
};

/** @brief Whether two function pointer types are called the same way. */
template <class Ours, class Theirs>
constexpr bool kSame = std::is_same_v<typename Signature<Ours>::type, typename Signature<Theirs>::type>;

static_assert(kSame<cublas::Create, decltype(&cublasCreate_v2)>);
static_assert(kSame<cublas::Destroy, decltype(&cublasDestroy_v2)>);
static_assert(kSame<cublas::SetStream, decltype(&cublasSetStream_v2)>);

// One routine under both names. The preprocessor is what can turn a name into both a string and a symbol.
#define CHECK_ROUTINE(Type, T, stem, name)                               \
    static_assert(cublas::routineName<T>(stem, false) == #name "_v2");   \
    static_assert(kSame<cublas::Type<T, int>, decltype(&name##_v2)>);    \
    static_assert(cublas::routineName<T>(stem, true) == #name "_v2_64"); \
    static_assert(kSame<cublas::Type<T, WIDE_INDEX>, decltype(&name##_v2_64)>)

// The header renames the plain names to the _v2 ones, which would get in the way of the pasting.
#undef cublasSgemm
#undef cublasDgemm
#undef cublasCgemm
#undef cublasZgemm
#undef cublasStrsm
#undef cublasDtrsm
#undef cublasCtrsm
#undef cublasZtrsm
#undef cublasSgemv
#undef cublasDgemv
#undef cublasCgemv
#undef cublasZgemv

CHECK_ROUTINE(Gemm, float, "gemm", cublasSgemm);
CHECK_ROUTINE(Gemm, double, "gemm", cublasDgemm);
CHECK_ROUTINE(Gemm, complex_float, "gemm", cublasCgemm);
CHECK_ROUTINE(Gemm, complex_double, "gemm", cublasZgemm);
CHECK_ROUTINE(Trsm, float, "trsm", cublasStrsm);
CHECK_ROUTINE(Trsm, double, "trsm", cublasDtrsm);
CHECK_ROUTINE(Trsm, complex_float, "trsm", cublasCtrsm);
CHECK_ROUTINE(Trsm, complex_double, "trsm", cublasZtrsm);
CHECK_ROUTINE(Gemv, float, "gemv", cublasSgemv);
CHECK_ROUTINE(Gemv, double, "gemv", cublasDgemv);
CHECK_ROUTINE(Gemv, complex_float, "gemv", cublasCgemv);
CHECK_ROUTINE(Gemv, complex_double, "gemv", cublasZgemv);

// The datatypes behind the pointers.
static_assert(sizeof(complex_float) == sizeof(cuComplex));
static_assert(sizeof(complex_double) == sizeof(cuDoubleComplex));
static_assert(alignof(cublas::Scalar<complex_float>) >= alignof(cuComplex));
static_assert(alignof(cublas::Scalar<complex_double>) >= alignof(cuDoubleComplex));

static_assert(cublas::operation(111) == CUBLAS_OP_N);
static_assert(cublas::operation(112) == CUBLAS_OP_T);
static_assert(cublas::operation(113) == CUBLAS_OP_C);
static_assert(cublas::fillMode(121) == CUBLAS_FILL_MODE_UPPER);
static_assert(cublas::fillMode(122) == CUBLAS_FILL_MODE_LOWER);
static_assert(cublas::diagType(131) == CUBLAS_DIAG_NON_UNIT);
static_assert(cublas::diagType(132) == CUBLAS_DIAG_UNIT);
static_assert(cublas::sideMode(141) == CUBLAS_SIDE_LEFT);
static_assert(cublas::sideMode(142) == CUBLAS_SIDE_RIGHT);

static_assert(cublas::kSuccess == CUBLAS_STATUS_SUCCESS);
static_assert(cublas::kInvalidValue == CUBLAS_STATUS_INVALID_VALUE);
static_assert(cublas::kArchMismatch == CUBLAS_STATUS_ARCH_MISMATCH);
static_assert(cublas::kNotSupported == CUBLAS_STATUS_NOT_SUPPORTED);

} // namespace
