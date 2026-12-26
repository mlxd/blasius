# Internals

A code reference for contributors: the first-party sources under `src/`, private and
file-local symbols included, grouped by component. Each page opens with what the component
does and which decisions shaped it; the sections under it are the component's files, with
the documentation comments they carry (written to the style in
[DEVELOPMENT.md](../DEVELOPMENT.md#documentation-comments)).

None of this is API. Names, signatures and files here change without notice; the
supported interface is the [API reference](../api/index.md).

[ARCHITECTURE.md](../ARCHITECTURE.md) gives the big picture first. Left out: the generated
routine tables (`*/generated/`), the tests, benchmarks and fixtures, the netlib sources, and
everything under `ext/` (the Shipped baseline's build and the pins).

```{toctree}
:maxdepth: 1

dispatch
loader
providers
config
adapters
capi
compat
sparse
gpu
command
utils
```
