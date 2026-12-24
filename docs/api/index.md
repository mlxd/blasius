# API reference

BLASius exports a C ABI ([ADR 0005](../adr/0005-c-only-abi-with-header-only-cpp-wrapper.md))
and ships a header-only C++20 wrapper over it, and a Python package over that. Every BLAS
and LAPACKE routine is exported under a `blasius_` prefix, with `_64` for the ILP64 width;
`<blasius/blasius.h>` maps the standard names onto them
([ADR 0002](../adr/0002-prefixed-exports-with-compat-libraries.md)). The Fortran names and modules
have a page of their own, [Fortran](../API_FORTRAN.md). The per-routine
declarations are generated tables (`cblas_functions.inc`, `lapacke_functions.inc`, `fortran_functions.inc`,
`blasius_int64_overloads.inc`, and `blasius_name_macros.h`, which only `blasius.h`
includes) and aren't listed here.

For how the library is built inside, see [Internals](../internals/index.md).

```{toctree}
:maxdepth: 2

c
cpp
python
```
