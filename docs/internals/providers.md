# Provider registry and discovery

Where a provider comes from. The registry (`registry.hpp`) answers two questions: which
libraries the Default search tries, and which one is the Baseline provider. By default it
is the Shipped baseline beside libblasius, built from source with its symbols renamed and
localised ([ADR 0006](../adr/0006-shipped-baseline-built-from-source-with-rename-and-localize.md)), and the Default search tries it first ([ADR 0007](../adr/0007-default-search-is-baseline-first-with-auto-opt-in.md)).

A one-word provider (`openblas`, `mkl`, ...) is found by Discovery (`discovery.hpp`):
glob expansion over the word's known locations, ordered by version. The shared library
registry opens each configured path once and shares the handle across Surfaces. A
provider linked statically registers its symbol table at build time instead
(`static_registry.hpp`, [ADR 0003](../adr/0003-link-time-providers-register-a-symbol-table.md)).

Terms: [Provider](../glossary.md), [Baseline provider](../glossary.md), [Shipped baseline](../glossary.md),
[Default search](../glossary.md), [Best-available search](../glossary.md).

## `src/providers/registry.hpp`

```{doxygenfile} registry.hpp
:project: blasius-internals
```

## `src/providers/registry.cpp`

```{doxygenfile} registry.cpp
:project: blasius-internals
```

## `src/providers/discovery.hpp`

```{doxygenfile} discovery.hpp
:project: blasius-internals
```

## `src/providers/discovery.cpp`

```{doxygenfile} discovery.cpp
:project: blasius-internals
```

## `src/providers/library_registry.hpp`

```{doxygenfile} library_registry.hpp
:project: blasius-internals
```

## `src/providers/library_registry.cpp`

```{doxygenfile} library_registry.cpp
:project: blasius-internals
```

## `src/providers/static_registry.hpp`

```{doxygenfile} static_registry.hpp
:project: blasius-internals
```

## `src/providers/static_registry.cpp`

```{doxygenfile} static_registry.cpp
:project: blasius-internals
```

## `src/providers/BLProvider.hpp`

```{doxygenfile} BLProvider.hpp
:project: blasius-internals
```
