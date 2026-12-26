<!-- SPDX-License-Identifier: Apache-2.0 -->
# NumPy and SciPy without a rebuild

This page is for a Python program that uses NumPy or SciPy from PyPI and should use another BLAS,
such as oneMKL, or one that you can change while it runs. Each of the two wheels bundles an OpenBLAS
and calls nothing else. One import puts BLASius in its place, with both packages as they are:

```pycon
>>> import blasius.dropin  # before anything that imports NumPy or SciPy
```

Import NumPy and SciPy after it, as usual. From then on their BLAS and LAPACK calls go to BLASius,
for the life of the process. Both use the Shipped baseline until you choose another provider.

A script that you don't want to change runs the same way from the command line:

```sh
python -m blasius run app.py --its-own arguments
```

It needs the `blasius` Python package, Linux on x86_64 or aarch64, and NumPy and SciPy installed from
PyPI (`pip`, `uv`). There is no macOS version yet: there the import raises `ImportError`.
Packages from conda or a Linux distribution look for other names, so the import does nothing for
them: see [DROP_IN_SYSTEM.md](DROP_IN_SYSTEM.md).

## Choose the provider

Before the program starts, as for any program that uses BLASius:

```sh
BLASIUS_DENSE_ALL_PROVIDER=mkl python app.py
```

Or while it runs. The next call uses the new provider:

```pycon
>>> import blasius
>>> # skip: needs oneMKL installed.
>>> blasius.set_provider(blasius.dense_all, blasius.provider_spec.parse("mkl"))  # doctest: +SKIP
```

NumPy calls with 64-bit integers and SciPy with 32-bit ones, so they are on different Slots:
`blasius.dense_ilp64` is NumPy's and `blasius.dense_lp64` is SciPy's. `dense_all` sets both.
[PROVIDERS.md](PROVIDERS.md) lists the providers.

`blasius.get_slot_info(blasius.dense_ilp64)` says which library serves NumPy, once it has made a
call. `np.show_config()` can't: it reports what the wheel was built with.

To keep the OpenBLAS that a wheel bundles and still be able to change it later, name its file.
NumPy's is `numpy.libs/libscipy_openblas64_-*.so`, beside the `numpy` directory:

```pycon
>>> # skip: needs the NumPy wheel, whose file name differs from release to release.
>>> blasius.set_provider(blasius.dense_ilp64, blasius.provider_spec(path="/path/to/numpy.libs/libscipy_openblas64_-4b78795a.so", prefix="scipy_", suffix="64_"))  # doctest: +SKIP
```

SciPy's is `scipy.libs/libscipy_openblas-*.so`, with `prefix="scipy_"` and no suffix, for
`blasius.dense_lp64`.

## Run a script unchanged

`python -m blasius run` imports `blasius.dropin` and then runs the program as `python` would, with
the same arguments, `__main__`, traceback and exit status. `-m` runs a module, and Python's own
options go first:

```sh
python -m blasius run -m pytest tests
python -X dev -m blasius run app.py
```

The `blasius` command of the same environment does the same: `blasius run app.py`. The
[child processes](#import-it-first) of the program follow the rules below.

## Check what is served

A module that still calls another library gives right results and no sign of it. The launcher logs a
Warning when the program ends if there was one. In your own code, ask after the imports:

```pycon
>>> import blasius.dropin
>>> print(blasius.dropin.report())
No loaded module calls another BLAS or LAPACK library than BLASius.
Not seen here: a BLAS or LAPACK built into a module, as jaxlib has from 0.12.2 on.
```

Otherwise it names each module, how many routines it takes from another library, and which library:

```text
These loaded modules call another BLAS or LAPACK library, not BLASius:
  scipy.linalg._fblas: 150 routines of /venv/lib/python3.14/site-packages/scipy.libs/libscipy_openblas-5f890258.so
Not seen here: a BLAS or LAPACK built into a module, as jaxlib has from 0.12.2 on.
```

NumPy or SciPy from conda or a Linux distribution is listed too, and the report says that the import
changed nothing for it. So is any other module with a BLAS of its own choice, which may be what you
want.

`blasius.scan_bypasses(slot)` gives the same as data; in C it is `blasius_scan_bypasses`. Neither can
see a BLAS that is linked into a module, or routines that a program looks up by name while it runs.

## JAX

This needs JAX on the CPU, on Linux, and BLASius with the optional package for JAX:

```sh
pip install blasius[jax]
```

Import `blasius.dropin` before JAX. Nothing else changes, and there is no other module to import:

```pycon
>>> import blasius.dropin  # first
>>> # skip: needs JAX installed.
>>> import jax  # doctest: +SKIP
```

After JAX, the import raises `RuntimeError`, because JAX brings NumPy in.

The LAPACK calls of JAX then go to BLASius, also from compiled functions (`jax.jit`), and with `vmap`,
`grad` and several devices. A change of the provider reaches a compiled function without a new
compilation. Programs from JAX's compilation cache and exported programs are served too, whether or not
BLASius was there when they were compiled.

| JAX operation | Served |
|---|---|
| `jax.numpy.linalg`, `jax.scipy.linalg`: factorizations, eigenvalues, solves | yes |
| Products (`matmul`, `dot`, `einsum`) and convolutions | **no**: JAX compiles them itself and calls no BLAS |
| NumPy and SciPy calls of your program, also in `jax.pure_callback` | yes |

**Versions.** How the calls arrive depends on `jaxlib`:

| `jaxlib` | LAPACK calls |
|---|---|
| 0.7.1 to 0.12.1 | JAX takes its LAPACK from SciPy, which `blasius.dropin` serves. The optional package does nothing |
| 0.12.2 | JAX has a LAPACK of its own inside. The optional package puts BLASius in its place |
| newer | not tested, so JAX keeps its own LAPACK, and a Warning says so. NumPy and SciPy are still served |

Tested with `jaxlib` 0.7.1, 0.10.2, 0.12.1 and 0.12.2 on x86_64. Without the optional package, 0.12.2 and
newer keep their own LAPACK with no Warning.

- **Batches of matrices** (`vmap`), and small LAPACK calls from several threads, are faster with
  `BLASIUS_THREADS=1`: otherwise each call uses all cores, and the calls compete for them. With the
  default, a batch can be slower than with the LAPACK inside `jaxlib` 0.12.2. Large single matrices are
  faster with the default.
- **The slot.** `jaxlib` 0.12.2 calls with 64-bit integers, so it is on `blasius.dense_ilp64`. Older ones
  are on SciPy's, `blasius.dense_lp64`. `dense_all` sets both.
- **The [report](#check-what-is-served)** can't see the LAPACK inside `jaxlib`, so it doesn't say
  whether JAX uses it.
- **Child processes:** JAX can't be used in a child that was forked after JAX ran, with or without BLASius.

JAX on a GPU calls the vendor's libraries, which BLASius doesn't change.

## PyTorch

PyTorch from PyPI has oneMKL built in. BLASius can serve it in the same process as NumPy and SciPy,
with an optional package. It needs Linux on x86_64 and PyTorch 2.4 or newer from PyPI:

```sh
pip install "blasius[torch]"
```

This doesn't install PyTorch itself: choose its build (CPU or CUDA) as usual.

**By default nothing changes for PyTorch.** It stays on its own oneMKL, also with the package
installed and `blasius.dropin` imported.

**Opt-in: name a provider for dense LP64**, by any of the [usual ways](CONFIGURATION.md#choosing-the-implementation),
before the program imports `torch`:

```sh
BLASIUS_DENSE_LP64_PROVIDER=mkl python app.py
```

```pycon
>>> import blasius
>>> import blasius.dropin
>>> # skip: needs oneMKL installed.
>>> blasius.set_provider(blasius.dense_lp64, blasius.provider_spec.parse("mkl"))  # doctest: +SKIP
```

SciPy is on the same Slot, so it gets the same provider. A provider named only after `import torch`
serves SciPy but not PyTorch, whose calls are bound by then. Once PyTorch is served, every later Swap
reaches it. A configuration file or text that the program sets itself has to come before `import torch`
too. Name `shipped-baseline` to begin with BLASius's own OpenBLAS.

| PyTorch on the CPU | Served |
|---|---|
| `mm`, `matmul` of two matrices, `einsum`, `linear`, attention, `conv2d` in float64 | yes |
| `torch.linalg`: factorizations, eigenvalues, SVD, solves, least squares | yes |
| `mv` and `dot`, real | yes; not under `torch.compile`, which makes loops of its own |
| Gradients and `vmap` of these | yes, except `vmap` of a product |
| `dot`, `vdot` and `mv`, complex | no |
| `bmm` and other batched products | no |
| `conv2d` in float32, LSTM | no: oneDNN |
| Sparse matrices, models frozen by `torch.compile` | no: oneMKL's own interface |

What isn't served runs as without BLASius. The complex dot products stay with oneMKL because
PyTorch expects their result in another way than BLASius returns it.

**With oneMKL as the provider, import `torch` before NumPy and SciPy,** and after `blasius.dropin`.
Once oneMKL has run a call for them, it takes PyTorch's calls itself: they no longer follow a Swap, and
with `MKL_INTERFACE_LAYER=GNU` PyTorch's complex dot products are wrong. BLASius logs a Warning.

- **Compiled code is served too:** `torch.compile`, `torch.export`, and an AOTInductor package,
  also one built without BLASius. A Swap reaches it with no new compilation.
- **`DataLoader` workers** that are forked are served like their parent. Spawned ones run your
  script's imports again: put `import blasius.dropin` at its top, and name the provider there or in the
  environment.
- **The [report](#check-what-is-served) can't see PyTorch's own oneMKL.** With `logging` at `INFO`, the
  `blasius` logger says when PyTorch keeps it.

**What gets slower.** PyTorch calls BLAS from its own OpenMP threads in attention and in float64
`conv2d`:

| Provider | Slower than PyTorch alone |
|---|---|
| Shipped baseline, or another OpenBLAS with threads of its own | attention 4 to 9 times, float64 `conv2d` 8 times, LAPACK up to 4 times. `torch.set_num_threads` has no effect: use `BLASIUS_THREADS` |
| OpenBLAS built with OpenMP | many small LAPACK calls from several Python threads: about 65 times |
| oneMKL | nothing found |

Set the thread count of an OpenMP OpenBLAS with `BLASIUS_THREADS`. After a direct call of its own
`openblas_set_num_threads` with more than one thread, attention never returns (OpenBLAS 0.3.34).

Measured with PyTorch 2.16.0 on a Ryzen 7 5800X3D with 4 threads. Large products in float32 were
faster with OpenBLAS.

Tested with PyTorch 2.4.1, 2.9.1 and 2.16.0 for the CPU. PyTorch on a GPU calls the vendor's
libraries, which BLASius doesn't change. For PyTorch from conda-forge, which takes BLAS from a shared
library, see [DROP_IN_SYSTEM.md](DROP_IN_SYSTEM.md).

## Import it first

- **After NumPy or SciPy, the import raises `RuntimeError`.** Their calls are bound by then and
  stay where they are. Look for an earlier import that brings NumPy in, such as pandas or
  scikit-learn.
- **In an application or a script, not in a library.** It changes every NumPy call of the process,
  which is the user's decision. `import blasius` alone never does it.
- **pytest:** `python -m pytest -p blasius.dropin` imports it before any test module.
- **Child processes:** a forked child is served like its parent. A spawned one, and one from a
  `forkserver`, starts afresh and must import it again, also before NumPy. `multiprocessing` does
  that by itself when the import is at the top of the main script. Worker processes that don't run
  your script, such as those of joblib's loky or Dask, need it in their own start-up code.
- **Child processes of `python -m blasius run`:** forked ones are served, and so are those of
  `multiprocessing`'s `forkserver`, the default on Linux from Python 3.14. **Spawned ones are not,**
  nor are loky's, Dask's or another `python` the program starts: they call the bundled OpenBLAS, and
  the Warning at the end doesn't mention them. For those, put the import into the script or the
  workers' start-up code.

## Threads

BLASius's thread count applies ([CONFIGURATION.md](CONFIGURATION.md#thread-control)), and so do the limits
that scikit-learn and others set through threadpoolctl. `threadpool_info()` also lists the two
bundled OpenBLAS libraries. They are still loaded, but nothing calls them.

`OPENBLAS_NUM_THREADS` reaches only a provider that reads it. Use `BLASIUS_THREADS`.

## Limits

- **Illegal arguments.** The provider reports them, in its own words, usually on standard output or
  standard error. A program's own `XERBLA` is not called. NumPy and SciPy check their arguments
  before the call, so this concerns code that calls the BLAS or LAPACK functions of
  `scipy.linalg.cython_blas` and `cython_lapack` directly.
- **New releases of NumPy or SciPy** can look for a name BLASius doesn't have. That call then goes
  to the bundled OpenBLAS, and the [report](#check-what-is-served) names the module.
- **Reporting a problem to NumPy or SciPy:** repeat it without `blasius.dropin` first.

[ADR 0017](adr/0017-numpy-and-scipy-wheels-are-served-in-process.md) has the reasons and what was
rejected.
