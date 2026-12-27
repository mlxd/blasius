# Compat libraries

libblasius exports only prefixed names. A Consumer that calls the standard names
(`cblas_dgemm`, `LAPACKE_dgesv`) without rebuilding gets them from a compat library: a
forwarder per standard name that tail-calls the prefixed one ([ADR 0002](../adr/0002-prefixed-exports-with-compat-libraries.md)). `override.c` builds
the shared `libblasius_override.so`; `member.h` builds one archive member per routine of
the static `libblasius_compat.a`, weak and hidden, so a strong definition linked first
wins (a link-time Bypass). The plain Fortran names (`dgemm_`) come the same way from
`libblasius_fortran.a`, whose members are written from `fortran_member.c.in`
([ADR 0014](../adr/0014-fortran-names-are-entry-points-on-the-dense-surface.md)).

[`dropin.c`](../../src/compat/dropin.c) and [`dropin_names.S`](../../src/compat/dropin_names.S) build the Drop-in libraries, for programs that are not relinked at all: those for the
NumPy and SciPy wheels ([ADR 0017](../adr/0017-numpy-and-scipy-wheels-are-served-in-process.md)) and
those with a distribution's file names ([ADR 0018](../adr/0018-plain-name-drop-in-libraries-have-their-own-directory.md)).
They exist on Linux only.

Terms: [Consumer](../glossary.md), [Bypass](../glossary.md), [Drop-in library](../glossary.md).

## `src/compat/forwarder.h`

```{doxygenfile} forwarder.h
:project: blasius-internals
```

## `src/compat/forwarder_set.h`

```{doxygenfile} forwarder_set.h
:project: blasius-internals
```

## `src/compat/member.h`

```{doxygenfile} member.h
:project: blasius-internals
```

## `src/compat/override.c`

```{doxygenfile} override.c
:project: blasius-internals
```
