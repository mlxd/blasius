# C API

Valid C and C++. Include `<blasius/blasius.h>` for all of it.

## Umbrella header: dispatch entry points and the name switches

`<blasius/blasius.h>`

```{doxygenfile} blasius.h
:project: blasius
```

## Configuration requests, statuses and provenance

`<blasius/blasius_config.h>`

```{doxygenfile} blasius_config.h
:project: blasius
```

## Introspection, lookups, coverage and eager load

`<blasius/blasius_runtime.h>`

```{doxygenfile} blasius_runtime.h
:project: blasius
```

## Provider specs

`<blasius/blasius_provider_spec.h>`

```{doxygenfile} blasius_provider_spec.h
:project: blasius
```

## Status codes

`<blasius/blasius_status.h>`

```{doxygenfile} blasius_status.h
:project: blasius
```

## LAPACKE `info` band

`<blasius/blasius_lapack_info.h>`

```{doxygenfile} blasius_lapack_info.h
:project: blasius
```

## Shared types

`<blasius/blasius_types.h>`

```{doxygenfile} blasius_types.h
:project: blasius
```

The two index types, `blasius_int` and `blasius_int64`, are in `<blasius/blasius_int.h>`, which
`blasius_types.h` includes (the `BLASIUS_INT64` switch is a preprocessor choice, so it stays
hand-written; the C API headers with BLASius's own types and functions are generated from C++,
[ADR 0005](../adr/0005-c-only-abi-with-header-only-cpp-wrapper.md)).

```{doxygenfile} blasius_int.h
:project: blasius
```

## Index widths

`<blasius/blasius_width.h>`

```{doxygenfile} blasius_width.h
:project: blasius
```

## Sparse surface

`<blasius/blasius_sparse.h>`

```{doxygenfile} blasius_sparse.h
:project: blasius
```

## GPU library

`<blasius/blasius_gpu.h>` declares the functions of `libblasius_gpu`, a library of its own that is
built only with `BLASIUS_GPU` ([GPU.md](../GPU.md)).

```{doxygenfile} blasius_gpu.h
:project: blasius
```

## Export macro

`<blasius/blasius_export.h>`

```{doxygenfile} blasius_export.h
:project: blasius
```

## Static registration of link-time providers

`<blasius/register_provider.h>` is included by a provider's registration object, not
called: it builds the provider's symbol table and registers it before `main`
([ADR 0003](../adr/0003-link-time-providers-register-a-symbol-table.md)). Its settings are
the `BLASIUS_PROVIDER_*` macros below.

```{doxygenfile} register_provider.h
:project: blasius
```

## Redirecting an unchanged CBLAS/LAPACKE source

`<blasius/redirect.h>` is force-included (`-include blasius/redirect.h`) into a
translation unit written against a stock `cblas.h` or `lapacke.h`, and moves every call
onto the prefixed names ([ADR 0002](../adr/0002-prefixed-exports-with-compat-libraries.md)).
It is generated, one `#pragma redefine_extname` per routine; only its usage is shown here.

```{doxygenfile} redirect.h
:project: blasius
```
