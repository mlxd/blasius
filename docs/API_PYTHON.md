# Python interface

`import blasius` gives Python the configuration and the reports of BLASius. It has no BLAS or LAPACK
calls of its own: those come from the C and Fortran code of your packages. The
[Python API reference](api/python.md) lists every name.

The package needs CPython 3.12 or newer. [WHEELS.md](WHEELS.md) says which platforms have a wheel and
how to build one.

| You want to | Read |
|---|---|
| Serve NumPy and SciPy as installed from PyPI | [DROP_IN.md](DROP_IN.md): `import blasius.dropin`, or `python -m blasius run app.py` |
| Serve programs that use the system's BLAS | [DROP_IN_SYSTEM.md](DROP_IN_SYSTEM.md) |
| Limit threads with threadpoolctl | [CONFIGURATION.md](CONFIGURATION.md#threadpoolctl) |
| Build a wheel that links BLASius | [Consumer wheels](WHEELS.md#consumer-wheels) |

## Choose a provider

```pycon
>>> import blasius
>>> # A Consumer library, at import, before any BLAS call:
>>> r = blasius.default_provider(blasius.dense_lp64, name="accelerate")
>>> r is blasius.status.already_resolved  # too late: it never Swaps
False
>>> # The application:
>>> blasius.set_provider(blasius.dense_all, name="mkl", threading=blasius.threading.serial)
status.ok
>>> spec = blasius.provider_spec.parse("mkl,threading=serial")  # ConfigError for bad text
>>> spec.name, spec.threading
('mkl', threading.serial)
>>> p = blasius.explain()["dense.lp64.provider"]  # value, source, caller, shadowed
>>> p.value, p.source, p.shadowed[0].value
('mkl,threading=serial', source.application, 'accelerate')
```

[API_C.md](API_C.md#configuration-from-c-blasiusblasius_configh) explains the two kinds of setting, and
when a new provider is a Swap. If oneMKL isn't installed here, the first BLAS call logs a warning and
uses the Shipped baseline.

- **`import blasius` reads no configuration and opens no provider.** That happens at the first BLAS
  call, or at `blasius.load_all()`. Until then `set_config_file` and `set_config_text` take effect.
- After the import, the word `scipy-openblas` finds the `scipy-openblas32` and `scipy-openblas64`
  wheels in your environment: `BLASIUS_DENSE_PROVIDER=scipy-openblas python app.py`. The word `mkl`
  finds [oneMKL](#onemkl-from-pip) in the same way.
- `explain` names your Python module and its file as the caller of a setting.

## oneMKL from pip

On Linux x86_64, pip can bring oneMKL along with BLASius:

```sh
pip install "blasius[mkl]"
BLASIUS_DENSE_ALL_PROVIDER=mkl python app.py
```

- **You still have to name it.** Installing it changes nothing by itself: without the second line the
  Shipped baseline goes on serving your calls. `set_provider` and a configuration file can name it as
  well, and [`auto`](PROVIDERS.md#22-best-available-search-auto) looks for it where `mkl` is in its
  order.
- It works the same for a oneMKL you already have from `pip install mkl`, also with `--user` or in an
  environment that this one builds on. There is nothing to set, and no `MKLROOT`.
- If you do set `MKLROOT`, that oneMKL is used instead. One in `/opt/intel/oneapi` comes after
  the one from pip.
- The extra asks for oneMKL 2022.2.0 or newer, the first that serves both index widths. On other
  platforms it installs nothing.

`blasius info` shows which oneMKL was found.

## Names and results

The names are those of [C++](API_CXX.md): `blasius.set_provider`, `blasius.get_slot_info`,
`blasius.status.ok`. Python keywords get an underscore at the end: `preload.global_`.

| C++ | Python |
|-----|--------|
| `expected<status, status>` | the `blasius.status`, success or failure, except that invalid input (`incomplete_identity`, `unknown_key`, `bad_value`) raises `blasius.ConfigError` (a `ValueError` with `.status`) |
| `expected<T, status>` | the `T`, or the `blasius.status` in its place (`ConfigError` for invalid input) |
| `blasius::symbol` | the address as an `int`, callable through `ctypes.CFUNCTYPE` |
| `blasius::provider_spec` | `blasius.provider_spec(name=..., ...)`, keyword-only and read-only; `None` is not stated. The provider setters also take its fields as keywords |
| `explain(field, slot)` | the same, plus `explain()`: every field, keyed by its config file key |
| `build_info::adapter_pin_slots_used` | a tuple `(lp64, ilp64)` |

So a library that states a default needs no `try`.

## Call a routine

`lookup` gives the address of a routine, which `ctypes` can call. The [rules for the
pointer](API_C.md#lookups-from-c) are those of C:

```pycon
>>> import blasius, ctypes
>>> ddot = blasius.lookup("cblas_ddot", blasius.width.lp64)  # an int, or a status
>>> isinstance(ddot, blasius.status)
False
>>> vec = ctypes.POINTER(ctypes.c_double)
>>> f = ctypes.CFUNCTYPE(ctypes.c_double, ctypes.c_int, vec, ctypes.c_int, vec, ctypes.c_int)(ddot)
>>> x = (ctypes.c_double * 3)(1.0, 2.0, 3.0)
>>> f(3, x, 1, x, 1)
14.0
```

## Logging from Python

BLASius logs to `logging.getLogger("blasius")`, with the matching level. With no `logging`
configuration, a Warning prints on `sys.stderr`. The `log` setting filters first
(`blasius.set_log("error")`), then `logging` does. BLASius never uses `warnings`.

Each record carries these attributes, for a handler or a formatter:

| `extra` attribute | Value |
|-------------------|-------|
| `blasius_event` | the event name: `"provider_substituted"`, `"gap_routed"`, `"unserved"`, ... (`blasius.log_event` lists them; `"other"` for one this build does not know) |
| `blasius_slot` | the Slot's name (`"dense_lp64"`), or `None` |
| `blasius_routine` | the routine (`"dgetrf"`), or `None` |
| `blasius_provider` | the provider it concerns (spec text or library path), or `None` |
| `blasius_baseline` | the Baseline provider involved, or `None` |

To send the records somewhere else, give `set_log_sink` a callable. It receives a
`blasius.log_record`, which you can keep:

```pycon
>>> import blasius
>>> records = []
>>> blasius.set_log_sink(records.append)  # Application override: any callable taking a record
status.ok
>>> blasius.set_log_sink(None)  # back to the forwarding sink
status.ok
```

- The sink may run on any thread, and on several at once. If it raises, that one record is lost and
  nothing else happens.
- The forwarding to `logging` is a Consumer default. `blasius.default_log_sink(f)` replaces it, and
  `blasius.default_log_sink(None)` sends records to the C stderr.
- Records that C or C++ code logs before `import blasius` go to the C stderr.

**OpenTelemetry.** Its logging bridge is a `logging` handler, so attach it to the `"blasius"` logger or
to the root logger:

```pycon
>>> # skip: opentelemetry-sdk is not a dependency of BLASius or of this documentation build.
>>> import logging; from opentelemetry.sdk._logs import LoggingHandler; logging.getLogger("blasius").addHandler(LoggingHandler())  # doctest: +SKIP
```

## Decode a LAPACK `info`

If you call LAPACKE through `ctypes`, these helpers recognise the value that an [Unserved
routine](FAILURES.md#unserved-routines-and-the-reserved-info-band) returns:

```pycon
>>> import blasius
>>> blasius.LAPACK_INFO_UNSERVED
-1112735745
>>> blasius.lapack_info_is_blasius(blasius.LAPACK_INFO_UNSERVED), blasius.lapack_info_is_blasius(3)
(True, False)
>>> blasius.lapack_info_status(blasius.LAPACK_INFO_UNSERVED)
status.unserved
>>> blasius.lapack_info_status(3)  # the routine's own info: not BLASius's to explain
status.ok
```
