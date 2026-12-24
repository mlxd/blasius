# Internal: BLASius as a subproject

Built by `add_subdirectory` and linked against the `blasius` target. See
[the examples overview](../examples.md) for how to build and run them.

## `examples/CMakeLists.txt`

The entry point for the internal and benchmark sets, from the top level
(`-DBLASIUS_EXAMPLES=ON`) or standalone (`cmake -S examples`).

```{literalinclude} ../../examples/CMakeLists.txt
:language: cmake
```

## `CMakeLists.txt`

```{literalinclude} ../../examples/internal/CMakeLists.txt
:language: cmake
```

## `dense_dispatch.c`

```{literalinclude} ../../examples/internal/dense_dispatch.c
:language: c
```

## `programmatic_provider.cpp`

```{literalinclude} ../../examples/internal/programmatic_provider.cpp
:language: cpp
```

## `preload_client.c`

```{literalinclude} ../../examples/internal/preload_client.c
:language: c
```

## `sparse_csr.c`

```{literalinclude} ../../examples/internal/sparse_csr.c
:language: c
```

## `counting_provider.cpp`

```{literalinclude} ../../examples/internal/counting_provider.cpp
:language: cpp
```

## `counting_client.cpp`

```{literalinclude} ../../examples/internal/counting_client.cpp
:language: cpp
```
