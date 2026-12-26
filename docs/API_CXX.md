# C++ interface

`<blasius/blasius.hpp>` is a header-only C++20 wrapper over the [C interface](API_C.md). It links
`BLASius::blasius` and nothing more, and works with any compiler and standard library, because
`libblasius` itself exports C only ([ADR 0005](adr/0005-c-only-abi-with-header-only-cpp-wrapper.md)).
This page shows how the C calls look in C++; [the C page](API_C.md) explains what they do. The
[C++ API reference](api/cpp.md) has every name.

The names are those of C in `namespace blasius`: `blasius_set_provider` is `blasius::set_provider`,
and `BLASIUS_THREADING_SERIAL` is `blasius::threading::serial`. A C++ keyword gets an underscore at the
end (`lapacke::auto_`). The Slots are `blasius::dense_lp64`, `blasius::dense_all` and so on.

## Results

Nothing throws, and everything works under `-fno-exceptions`. A call that can fail returns a
`blasius::expected`:

| C | C++ |
|---|-----|
| a status, and an output | `expected<T, status>`: the output, or the status |
| a status only (`set_<field>`, `default_<field>`, `set_num_threads`) | `expected<status, status>`: `ok`, `shadowed` and `swapped_with_bypass` are values, every other status is the error. So `if (!r)` means a real failure |
| an output struct in your buffer | the struct, with `std::string` and `std::vector` of its own |
| a `const char*` that may be `NULL` | `std::optional<std::string>` in results, `std::string_view` in arguments |
| `blasius_provider_spec` | `blasius::provider_spec`, whose fields are `std::optional`: `std::nullopt` is not stated, `""` is a stated empty value |

`blasius::expected` is `std::expected` where the standard library has it (C++23), else BLASius's own
type with the same members. Check a result before `value()`: on an error, BLASius's own type stops the
process, and `std::expected` throws.

If your own C++ API passes `blasius` types between translation units, build them all with one C++
standard. Otherwise the two kinds of `expected` make the link fail.

## Configure

```cpp
#include <blasius/blasius.hpp>

// The application, for the whole process:
auto st = blasius::set_provider(blasius::dense_all, {.name = "mkl", .threading = blasius::threading::serial});
if (!st) { std::fprintf(stderr, "no oneMKL: %s\n", blasius::status_string(st.error()).data()); }
st = blasius::set_num_threads(8);
const std::array<std::string_view, 2> order{"mkl", "openblas"};
st = blasius::set_auto_order(blasius::dense_lp64, order);

// A library, at its start, before any BLAS call:
if (auto r = blasius::default_provider(blasius::dense_lp64, {.name = "accelerate"}); !r) {
    /* r.error() == already_resolved: too late, it never Swaps */
} else if (*r == blasius::status::shadowed) {
    /* recorded, but another library's different default came first */
}

// Text from a user. The spec's strings point into `storage`.
char storage[256];
if (const auto spec = blasius::provider_spec::parse("mkl,threading=serial", storage)) {
    st = blasius::set_provider(blasius::dense_lp64, *spec);   // a Swap once the Slot is in use
}
```

## Inspect

```cpp
if (const auto info = blasius::get_slot_info(blasius::dense_lp64); info && info->active) {
    std::printf("%s, %llu Swaps\n", info->provider_name->c_str(), static_cast<unsigned long long>(info->swap_count));
}
if (const auto p = blasius::explain(blasius::field::provider, blasius::dense_lp64)) {
    std::printf("provider = %s\n", p->value.value_or("").c_str());
    for (const auto& lost : p->shadowed) { std::printf("  lost: %s\n", lost.value.value_or("").c_str()); }
}
```

`get_coverage`, `get_route`, `get_bypasses`, `scan_bypasses`, `get_build_info` and `load_all` work the
same way.

## Look up a routine

`lookup`, `lookup_raw` and `lookup_named` take the function type. The [rules for the
pointer](API_C.md#lookups-from-c) are those of C:

```cpp
using dgemm_t = void(int, int, int, int, int, int, double, const double*, int, const double*, int, double, double*, int);
if (const auto dgemm = blasius::lookup<dgemm_t>("cblas_dgemm", blasius::width::lp64)) {
    (*dgemm)(102, 111, 111, m, n, k, 1.0, a, m, b, k, 0.0, c, m);
}
const auto max_threads = blasius::lookup_raw<int()>("MKL_Get_Max_Threads", blasius::width::lp64);
```

## Log sink

A sink is any callable that takes a `blasius::log_record`. The wrapper keeps it until you replace or
clear it:

```cpp
st = blasius::set_log_sink([](const blasius::log_record& r) {
    if (r.event == blasius::log_event::provider_substituted) {
        my_log.warn("BLASius used {} instead of {}: {}", r.baseline, r.provider, r.message);
    }
});
st = blasius::set_log_sink(nullptr); // back to the Consumer default, or stderr
```

The [contract of a sink](API_C.md#log-sink-from-c) is that of C. A set from inside a sink returns
`status::unsupported`.

## Check a LAPACK `info`

`blasius::lapack_info_result` wraps any LAPACKE call. A positive `info` never reads as plain success:

```cpp
auto r = blasius::lapack_info_result(LAPACKE_dgesv(102 /* column-major */, n, nrhs, a, lda, ipiv, b, ldb));
if (!r) {
    std::println(stderr, "dgesv failed: info {}", r.error().info);  // b is not a solution
} else if (r->kind == blasius::lapack_info_kind::numerical) {
    std::println(stderr, "dgesv: U({0},{0}) is exactly zero", r->info);
}
```

[FAILURES.md](FAILURES.md#read-every-info) says what the values mean.

## 64-bit index pointers in C++

`int64_t` is `long` on Linux and `long long` on macOS, so in C a pointer of the other type needs a
cast. The wrapper has overloads of every ILP64 routine that takes such a pointer, for `long*` and
`long long*`. They pass it on without a copy:

```cpp
std::vector<long long> ipiv(n);
blasius_int64 info = LAPACKE_dgesv_64(101 /*RowMajor*/, n, 1, a, n, ipiv.data(), b, 1);   // no cast
```

That holds for `blasius_X_64`, for `X_64`, and for the plain `X` under `BLASIUS_ILP64`. The
[switches of `blasius.h`](CONSUMING.md#the-switches-of-blasiush) apply to this header too.

## Complete programs

[programmatic_provider.cpp](../examples/internal/programmatic_provider.cpp) Swaps between providers,
and [consume_installed.cpp](../examples/external/consume_installed.cpp) uses an installed BLASius. The
sparse wrapper is in [SPARSE.md](SPARSE.md#sparse-from-c).
