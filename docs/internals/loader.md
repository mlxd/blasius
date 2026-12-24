# Loading and isolating providers

A Swap's prepare step opens the provider library, looks its routines up and, on ELF,
isolates it. `DLMgr` (`dynamic_loader.hpp`) wraps the platform loader, `dlopen` or `LoadLibrary`, through
the inline functions of `blasius::detail::dl` (`dl.hpp`). Isolation keeps one provider's internal
calls from landing in another's: targeted rebinding rewrites only the provider's own
relocations that would otherwise bind to a foreign symbol ([ADR 0001](../adr/0001-targeted-rebinding-for-provider-isolation.md)), and the steps run inside
Swap prepare (`provider_isolation.hpp`). macOS needs no rebinding, because its two-level
namespaces already bind each library's own calls to itself. There, `macho_images.hpp` keeps the list
of loaded images and `macho_runtime.cpp` finds the OpenMP runtimes.

Two sources of providers sit outside the configured list. The `preload` source turns an
`LD_PRELOAD` override into a configuration choice that still goes through dispatch
(`preload_source.hpp`, [ADR 0002](../adr/0002-prefixed-exports-with-compat-libraries.md)). The read-only Consumer scan reports which Consumers Bypass
BLASius by binding a provider directly (`consumer_scan.hpp`).

Terms: [Provider](../glossary.md), [Bypass](../glossary.md), [Binding mode](../glossary.md), [Capture](../glossary.md),
[Symbol mangling](../glossary.md).

## `src/mgr/dynamic_loader.hpp`

```{doxygenfile} dynamic_loader.hpp
:project: blasius-internals
```

## `src/mgr/dynamic_loader.cpp`

```{doxygenfile} dynamic_loader.cpp
:project: blasius-internals
```

## `src/mgr/dl.hpp`

```{doxygenfile} dl.hpp
:project: blasius-internals
```

## `src/mgr/provider_isolation.hpp`

```{doxygenfile} provider_isolation.hpp
:project: blasius-internals
```

## `src/mgr/provider_isolation.cpp`

```{doxygenfile} provider_isolation.cpp
:project: blasius-internals
```

## `src/isolation/elf_rebind.hpp`

```{doxygenfile} elf_rebind.hpp
:project: blasius-internals
```

## `src/isolation/elf_rebind.cpp`

```{doxygenfile} elf_rebind.cpp
:project: blasius-internals
```

## `src/isolation/macho_images.hpp`

```{doxygenfile} macho_images.hpp
:project: blasius-internals
```

## `src/isolation/macho_images.cpp`

```{doxygenfile} macho_images.cpp
:project: blasius-internals
```

## `src/isolation/macho_runtime.cpp`

```{doxygenfile} macho_runtime.cpp
:project: blasius-internals
```

## `src/mgr/preload_source.hpp`

```{doxygenfile} preload_source.hpp
:project: blasius-internals
```

## `src/mgr/preload_source.cpp`

```{doxygenfile} preload_source.cpp
:project: blasius-internals
```

## `src/mgr/consumer_scan.hpp`

```{doxygenfile} consumer_scan.hpp
:project: blasius-internals
```

## `src/mgr/consumer_scan.cpp`

```{doxygenfile} consumer_scan.cpp
:project: blasius-internals
```
