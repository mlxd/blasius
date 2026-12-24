# The `blasius` command

`blasius info` shows the providers found and where each setting came from; `blasius bench` ranks this
machine's providers and, only when asked, writes an `auto` configuration
([ADR 0007](../adr/0007-default-search-is-baseline-first-with-auto-opt-in.md)). The command links
`libblasius` like any Consumer, so it sees what a program would. `bench` times each provider in a
subprocess of its own.

Terms: [Best-available search](../glossary.md), [Slot](../glossary.md).

## `src/command/blasius.cpp`

```{doxygenfile} blasius.cpp
:project: blasius-internals
```

## `src/command/command.hpp`

```{doxygenfile} command.hpp
:project: blasius-internals
```

## `src/command/command.cpp`

```{doxygenfile} command.cpp
:project: blasius-internals
```

## `src/command/info.cpp`

```{doxygenfile} info.cpp
:project: blasius-internals
```

## `src/command/bench.cpp`

```{doxygenfile} bench.cpp
:project: blasius-internals
```
