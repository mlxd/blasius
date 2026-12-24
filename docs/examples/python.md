# Python: finding every BLAS on the machine

Discovers each BLAS a Python environment can reach (wheel-bundled, pip-installed oneMKL,
system) and reports its symbol mangling.

## `blas_paths.py`

```{literalinclude} ../../examples/python/blas_paths.py
:language: python
```

## `run_examples.sh`

Builds every example set and runs each example under every provider path.

```{literalinclude} ../../examples/run_examples.sh
:language: bash
```
