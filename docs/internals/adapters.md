# Adapters

An Adapter serves a Surface over a provider that only has Fortran-style routines. The
CBLAS Adapter is C++ generated from upstream netlib CBLAS ([ADR 0012](../adr/0012-cblas-adapter-generated-cpp-from-upstream-netlib.md)): each wrapper reorders
arguments, maps enums to Fortran characters and calls the provider's Fortran routine
through a per-thread table. The LAPACKE Adapter compiles netlib LAPACKE once per width over
generated Fortran thunks, with a small internal C ABI between its C and C++ halves
(`blasius_lpk_abi.h`). The provider's Fortran return convention and Fortran Symbol
mangling come from its Provider spec.

Dispatch reaches both Adapters through one seam (`lapacke_route.hpp`), so a build
without Adapters (`BLASIUS_FORTRAN_ADAPTERS=OFF`) swaps in `lapacke_route_none.cpp`. The
pool of pinned entries gives a spec or named lookup a stable address per (routine, width), and
one slot holds the entries of both Surfaces for a provider. A pin library adds a slot at run time or
at link time ([ADR 0005](../adr/0005-c-only-abi-with-header-only-cpp-wrapper.md#pinned-adapter-entries));
its code is [`src/mgr/pin_library.cpp`](../../src/mgr/pin_library.cpp).

Terms: [Adapter](../glossary.md), [Surface](../glossary.md), [Fortran return convention](../glossary.md),
[Fortran Symbol mangling](../glossary.md).

## `src/cblas_adapter/cblas_adapter.hpp`

```{doxygenfile} cblas_adapter.hpp
:project: blasius-internals
```

## `src/cblas_adapter/cblas_adapter_support.hpp`

```{doxygenfile} cblas_adapter_support.hpp
:project: blasius-internals
```

## `src/cblas_adapter/cblas_adapter.cpp`

```{doxygenfile} cblas_adapter.cpp
:project: blasius-internals
```

## `src/lapacke_adapter/lapacke_adapter.hpp`

```{doxygenfile} lapacke_adapter.hpp
:project: blasius-internals
```

## `src/lapacke_adapter/lapacke_adapter.cpp`

```{doxygenfile} lapacke_adapter.cpp
:project: blasius-internals
```

## `src/lapacke_adapter/include/blasius_lpk_abi.h`

```{doxygenfile} blasius_lpk_abi.h
:project: blasius-internals
```

## `src/lapacke_adapter/include/lapacke_mangling.h`

```{doxygenfile} lapacke_mangling.h
:project: blasius-internals
```

## `src/lapacke_adapter/adapter_support.c`

```{doxygenfile} adapter_support.c
:project: blasius-internals
```

## `src/lapacke_adapter/fortran_thunks.c`

```{doxygenfile} fortran_thunks.c
:project: blasius-internals
```

## `src/mgr/lapacke_route.hpp`

```{doxygenfile} lapacke_route.hpp
:project: blasius-internals
```

## `src/mgr/lapacke_route_none.cpp`

```{doxygenfile} lapacke_route_none.cpp
:project: blasius-internals
```

## `src/mgr/lapacke_composite.cpp`

```{doxygenfile} lapacke_composite.cpp
:project: blasius-internals
```

## `src/mgr/lapacke_pinned.hpp`

```{doxygenfile} lapacke_pinned.hpp
:project: blasius-internals
```

## `src/mgr/lapacke_pinned_slot.hpp`

```{doxygenfile} lapacke_pinned_slot.hpp
:project: blasius-internals
```

## `src/mgr/lapacke_pinned.cpp`

```{doxygenfile} lapacke_pinned.cpp
:project: blasius-internals
```

## `src/mgr/pin_library_abi.hpp`

```{doxygenfile} pin_library_abi.hpp
:project: blasius-internals
```
