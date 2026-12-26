# GPU library

`libblasius_gpu` (`<blasius/blasius_gpu.h>`; [how to use it](../GPU.md)) is two files. It shares only
headers with `libblasius`: the C API's types, and `dl.hpp` for the platform's loader.

- `cublas.hpp` describes cuBLAS: names, signatures, enum values and status numbers.
- `gpu_capi.cpp` opens libraries, keeps contexts, and turns each call into the vendor's.

A provider is an opened library with the entry points found in it. Providers are in a list that only
grows, because contexts point into it, and one atomic pointer names the provider of new contexts. So a
Swap ([ADR 0009](../adr/0009-swap-is-prepare-then-publish-over-immutable-symbol-tables.md)) is a push
to the list and one store, and a context needs no lock to read its provider.

Each routine has two entry points, with 64-bit and with 32-bit integers. `call()` uses the first where
the library has it, else checks that every size fits the second. It finds the sizes by their type,
`int64_t`; the flags are `int`.

Row-major calls become column-major ones by changing arguments:

| Routine | Row-major becomes |
|---|---|
| `gemm` | A and B change places, with their flags; m and n change places |
| `trsm` | the other side and the other triangle; m and n change places |
| `gemv` | the other transpose flag; m and n change places. A complex `ConjTrans` has no counterpart |

## Tests

| Test | What it checks | Needs |
|---|---|---|
| `src/gpu/test_gpu.cpp` | contexts, both layouts, errors, Gaps, sizes and Swap, on a stand-in for cuBLAS in host memory whose streams run late (`test_fake_cublas.cpp`) | nothing |
| its `cuBLAS:` cases | the same routines on real libraries, all in one process and on one stream | an NVIDIA GPU, and `BLASIUS_TEST_CUBLAS` |
| `gpu.vendor_abi` | `cublas.hpp` against the vendor's header | a CUDA toolkit's headers |
| `gpu.library` | the exports are the header's functions, and no CUDA library is needed to load it | nothing |

`ctest -L gpu` runs them all. [Running every test](../DEVELOPMENT.md#running-every-test) says how to name
the libraries.

Why there is a library of its own:
[ADR 0019](../adr/0019-gpu-blas-is-a-separate-library-on-the-callers-stream.md).

Terms: [GPU context](../glossary.md), [Backend](../glossary.md), [Gap](../glossary.md), [Swap](../glossary.md).

## `src/gpu/cublas.hpp`

```{doxygenfile} cublas.hpp
:project: blasius-internals
```

## `src/gpu/gpu_capi.cpp`

```{doxygenfile} gpu_capi.cpp
:project: blasius-internals
```
