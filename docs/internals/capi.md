# C ABI layer

BLASius exports a C ABI only; the C++ wrapper and the Python bindings sit on top of it
([ADR 0005](../adr/0005-c-only-abi-with-header-only-cpp-wrapper.md)). This layer is the narrow middle of that hourglass: each exported configuration and
introspection function converts its C arguments, calls the C++ internals, and turns a
`blasius::expected` error into a `blasius_status`. No exception crosses it.
`blasius_private.h` holds the few entry points that only BLASius's own bindings use.

Terms: [Consumer](../glossary.md), [Slot](../glossary.md).

## `src/capi/capi_support.hpp`

```{doxygenfile} capi_support.hpp
:project: blasius-internals
```

## `src/capi/config_capi.cpp`

```{doxygenfile} config_capi.cpp
:project: blasius-internals
```

## `src/capi/runtime_capi.cpp`

```{doxygenfile} runtime_capi.cpp
:project: blasius-internals
```

## `src/capi/status.cpp`

```{doxygenfile} status.cpp
:project: blasius-internals
```

## `src/capi/lapack_info.cpp`

```{doxygenfile} lapack_info.cpp
:project: blasius-internals
```

## `src/capi/blasius_private.h`

```{doxygenfile} blasius_private.h
:project: blasius-internals
```
