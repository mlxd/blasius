# Configuration

Every configuration source (the C, C++ and Python setters, the environment and the
`blasius.toml` file) feeds one resolver (`resolver.hpp`), which merges them into one
configuration per Slot plus the process-wide fields, and records where each value came
from so `explain` can say. There are two programmatic tiers: a Consumer default, which a
library sets for itself, and an Application override, which the program sets and which
wins ([ADR 0004](../adr/0004-two-programmatic-configuration-tiers.md)). `configuration.hpp` wires resolved requests to the dense and sparse Slots.

A provider is named by a Provider spec (`provider_spec.hpp`): a library, its Symbol
mangling and its Fortran conventions, written as text in configuration and parsed here.
`blasius_toml.hpp` reads the subset of TOML the config file uses and writes it back
preserving lines.

Terms: [Consumer default](../glossary.md), [Application override](../glossary.md), [Provider spec](../glossary.md),
[Symbol mangling](../glossary.md), [Fortran Symbol mangling](../glossary.md), [Backend](../glossary.md).

## `src/config/resolver.hpp`

```{doxygenfile} resolver.hpp
:project: blasius-internals
```

## `src/config/resolver_impl.hpp`

```{doxygenfile} resolver_impl.hpp
:project: blasius-internals
```

## `src/config/resolver.cpp`

```{doxygenfile} resolver.cpp
:project: blasius-internals
```

## `src/config/resolver_sources.cpp`

```{doxygenfile} resolver_sources.cpp
:project: blasius-internals
```

## `src/config/resolver_explain.cpp`

```{doxygenfile} resolver_explain.cpp
:project: blasius-internals
```

## `src/mgr/configuration.hpp`

```{doxygenfile} configuration.hpp
:project: blasius-internals
```

## `src/mgr/configuration.cpp`

```{doxygenfile} configuration.cpp
:project: blasius-internals
```

## `src/config/provider_spec.hpp`

```{doxygenfile} provider_spec.hpp
:project: blasius-internals
```

## `src/config/provider_spec.cpp`

```{doxygenfile} provider_spec.cpp
:project: blasius-internals
```

## `src/config/provider_config.hpp`

```{doxygenfile} provider_config.hpp
:project: blasius-internals
```

## `src/config/shipped_baseline_build.cpp`

```{doxygenfile} shipped_baseline_build.cpp
:project: blasius-internals
```

## `src/config/fortran_mangling.hpp`

```{doxygenfile} fortran_mangling.hpp
:project: blasius-internals
```

## `src/config/device_types.hpp`

```{doxygenfile} device_types.hpp
:project: blasius-internals
```

## `src/config/blasius_toml.hpp`

```{doxygenfile} blasius_toml.hpp
:project: blasius-internals
```

## `src/config/blasius_toml.cpp`

```{doxygenfile} blasius_toml.cpp
:project: blasius-internals
```
