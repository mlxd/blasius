<!-- Generated from README.md by tools/pypi_readme.py. Do not edit. -->

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/mlxd/blasius/main/docs/logo/blasius-logo-dark.svg">
  <img src="https://raw.githubusercontent.com/mlxd/blasius/main/docs/logo/blasius-logo.svg" alt="blasius" width="420">
</picture>

<!-- docs/index.md starts here: the site has the logo in its sidebar. -->

# BLASius

Dynamic BLAS/LAPACK dispatch library. Link against it and choose your underlying BLAS at run time.

## Problem

Most numerics codes end up calling BLAS (and/or LAPACK), with compile-time choice defining which one is used. However, when shipping projects, it can be inconvenient to end-users to require a rebuild for better native performance. BLASius was built to solve the following issues:

* We require a fixed BLAS/LAPACK library that our code can always rely on, with access through a C interface.
* Choosing that library at compile time also fixes it, and its version, for all of our users.
* Those users may wish to override it for better performance on a given machine (e.g. using oneMKL, Apple Accelerate or AMD AOCL) without a recompile, or having multiple separate configs and environments (e.g. numpy with OpenBLAS vs MKL).
* Symbols from easily accessible BLAS/LAPACK libraries may not match the expected names (e.g. scipy-openblas32 prepends `scipy_` to all of them).
* NumPy and SciPy bring a BLAS each into the same process, and two libraries that share symbol names can end up taking each other's calls.

## Solution

* Provide a baseline BLAS/LAPACK that is always there. We build and ship an OpenBLAS behind the API, so a call works with nothing configured.
* Allow the implementation behind each call to be overridden dynamically: from the environment, a configuration file or code, and even while the program is running. Symbol prefixes and suffixes are part of a library's description, and an `LD_PRELOAD`ed library can be picked up too.
* Support implementation-agnostic control over threading. Whether the library uses pthreads or OpenMP, there is a single end-point for the thread count (where the library allows it).
* Stay out of everybody's way. `libblasius` exports only prefixed names (`blasius_cblas_dgemm`), and the header maps the names you already use onto them, so BLASius and another BLAS can share a process.

In practice, you write the BLAS call you always have:

```c
#include <blasius/blasius.h>
#include <stdio.h>

int main(void) {
    const double x[] = {1, 2, 3};
    const double y[] = {4, 5, 6};
    printf("%g\n", cblas_ddot(3, x, 1, y, 1));
    return 0;
}
```

and decide later who answers it:

```sh
./first                                     # 32, from the OpenBLAS we ship
BLASIUS_DENSE_PROVIDER=mkl ./first          # 32, from oneMKL, if it is installed
BLASIUS_DENSE_PROVIDER=accelerate ./first   # 32, from Apple Accelerate, on a Mac
```

No need to rebuild the binary. If the library you asked for can't be used, BLASius says so and falls back to the one it ships. NumPy and SciPy can come along as well: on Linux, `python -m blasius run app.py` serves the wheels from PyPI [without rebuilding them](https://github.com/mlxd/blasius/blob/main/docs/DROP_IN.md).

## Technical considerations

**How a call gets there.** Every exported routine is a small stub that jumps through a table of function pointers, filled in from whichever library is active. Changing library means preparing a complete new table off to the side, and publishing it with a single atomic store. A call already in flight finishes on the library it started on. If the new library lacks a routine, the baseline serves it instead.

**The C interface comes first.** `cblas.h` and `lapacke.h` give the best compatibility across platforms and languages, so those are the signatures we build on. It is worth noting the variation from the Fortran interface: Fortran BLAS and LAPACK take column-major data only, where the C interface takes a layout argument and accepts both. If you do live in Fortran, the [Fortran names and modules](https://github.com/mlxd/blasius/blob/main/docs/API_FORTRAN.md) reach the same libraries.

**LAPACKE has two levels of memory management.** With the high-level interface, `LAPACKE_<name>`, all allocations happen within the API. With the middle-level interface, `LAPACKE_<name>_work`, the caller provides the workspace. We serve both; the [LAPACKE documentation](https://www.netlib.org/lapack/lapacke.html) has the details.

**32-bit and 64-bit integers live side by side.** Both index widths (LP64 and ILP64) are available in one process, and each can use a different library. `BLASIUS_DENSE_PROVIDER` sets the 32-bit one, and `BLASIUS_DENSE_ALL_PROVIDER` sets both.

**Where it runs.** We develop and test on Linux x86_64, and on macOS 15 on an Intel Mac ([what differs there](https://github.com/mlxd/blasius/blob/main/docs/ADOPTING.md#10-macos)). On Linux aarch64 has only run under emulation, and Apple Silicon not yet. The BLAS/LAPACK libraries we have validated against are OpenBLAS, oneMKL, AOCL, Arm Performance Libraries, Accelerate and the reference BLAS, [depending on the platform](https://github.com/mlxd/blasius/blob/main/docs/PROVIDERS.md), where anything else can be loaded by its path.

## Try it

You need CMake 3.24 or newer, Python 3.9 or newer and a C++20 compiler. On Linux you also need [a Fortran compiler](https://github.com/mlxd/blasius/blob/main/docs/BUILDING.md#the-fortran-compiler) for the OpenBLAS we build, by default LLVM Flang 20 or newer.

```sh
git clone https://github.com/mlxd/blasius.git
cd blasius
cmake -B build
cmake --build build -j8
cmake --install build --prefix "$HOME/blasius"
```

The build downloads two source archives ([no network?](https://github.com/mlxd/blasius/blob/main/docs/BUILDING.md#building-offline)). Then save the program above as `first.c`, and:

```sh
cc first.c -I"$HOME/blasius/include" -L"$HOME/blasius/lib" -lblasius -Wl,-rpath,"$HOME/blasius/lib" -o first
./first
"$HOME/blasius/bin/blasius" info    # which BLAS a program gets on this machine, and why
```

Some Linux distributions, such as Fedora, install into `lib64` instead of `lib`.

## Documentation

Read the documentation online at [blasius.readthedocs.io](https://blasius.readthedocs.io/en/latest/).

The [usage guide](https://github.com/mlxd/blasius/blob/main/docs/USAGE.md) picks up from here, and takes you from this first call to CMake, 64-bit integers and choosing a provider (our word for the library behind BLASius). From there:

* **Learning by doing:** our [tutorials and demos](https://github.com/mlxd/blasius/blob/main/docs/tutorials/index.md) solve a whole problem, from the first import to choosing your library.
* **Putting it to work:** [using BLASius in your build](https://github.com/mlxd/blasius/blob/main/docs/CONSUMING.md), [configuring it](https://github.com/mlxd/blasius/blob/main/docs/CONFIGURATION.md), and [adopting it in a package](https://github.com/mlxd/blasius/blob/main/docs/ADOPTING.md) that already calls a BLAS.
* **Leaving programs as they are:** [NumPy and SciPy](https://github.com/mlxd/blasius/blob/main/docs/DROP_IN.md), or [Octave, Julia and others](https://github.com/mlxd/blasius/blob/main/docs/DROP_IN_SYSTEM.md) that use the system's BLAS.
* **From your language:** [C](https://github.com/mlxd/blasius/blob/main/docs/API_C.md), [C++](https://github.com/mlxd/blasius/blob/main/docs/API_CXX.md), [Python](https://github.com/mlxd/blasius/blob/main/docs/API_PYTHON.md) and [Fortran](https://github.com/mlxd/blasius/blob/main/docs/API_FORTRAN.md), plus a small [sparse API](https://github.com/mlxd/blasius/blob/main/docs/SPARSE.md).
* **Under the hood:** the [architecture](https://github.com/mlxd/blasius/blob/main/docs/ARCHITECTURE.md), the [providers](https://github.com/mlxd/blasius/blob/main/docs/PROVIDERS.md) and their quirks, and [what happens when something is missing](https://github.com/mlxd/blasius/blob/main/docs/FAILURES.md).
* **Running code:** the [examples](https://github.com/mlxd/blasius/blob/main/examples/README.md) go through every way of selecting a library, with benchmarks to compare them.

The [documentation index](https://github.com/mlxd/blasius/blob/main/docs/README.md) lists every page.

## Licence

BLASius is licensed under the [Apache License, Version 2.0](https://github.com/mlxd/blasius/blob/main/LICENSE). It builds and ships BSD-licensed code from the projects below; [NOTICE](https://github.com/mlxd/blasius/blob/main/NOTICE) carries their notices, and [docs/LICENSING.md](https://github.com/mlxd/blasius/blob/main/docs/LICENSING.md) says which binaries contain what and what redistributing them requires.

## Acknowledgements

BLASius builds on the work of these projects:

- [OpenBLAS](https://github.com/OpenMathLib/OpenBLAS): the Shipped baseline is built from a pinned OpenBLAS release.
- [GotoBLAS2](https://github.com/OpenMathLib/OpenBLAS/blob/develop/GotoBLAS_00License.txt), by Kazushige Goto and The University of Texas at Austin: OpenBLAS is based on GotoBLAS2 1.13.
- [Reference LAPACK](https://github.com/Reference-LAPACK/lapack) and its C interface [LAPACKE](https://www.netlib.org/lapack/lapacke.html): the LAPACK inside OpenBLAS, the LAPACKE sources behind the LAPACKE Adapter, and the reference headers the generated function tables are read from.
- [scipy-openblas](https://github.com/MacPython/openblas-libs): the OpenBLAS builds for NumPy and SciPy, which BLASius can use as a provider and studied when designing the Shipped baseline ([findings](https://github.com/mlxd/blasius/blob/main/docs/findings/scipy-openblas-wheels.md)).

### AI tools and policy

By AI we mean tools built on large language models that write or review code and text.

**How we used it.** Much of the code, tests and documentation in BLASius was written with [Claude Code](https://claude.com/product/claude-code), using Anthropic's Claude Opus and Sonnet models. We planned the larger pieces with [wayfinder](https://github.com/mattpocock/skills/blob/main/docs/engineering/wayfinder.md), one of [Matt Pocock's skills](https://github.com/mattpocock/skills) for coding agents. It breaks a big question into a map of smaller decisions, which are settled one at a time before anything is built. The maintainer made those decisions, and the lasting ones are written up in our [decision records](https://github.com/mlxd/blasius/blob/main/docs/adr.md). The maintainer is responsible for the result, whichever tool wrote it.

**If you contribute,** you are welcome to use AI tools, on these terms:

* **You are responsible for what you submit.** Read it, test it, and be able to explain it in your own words.
* **Say so.** Name the tools in the pull request, how you used them, and which parts they wrote. Spelling, grammar and translation help needs no mention.
* **Keep a person in the loop.** An agent may not open a pull request or an issue, or post a comment, unless a person has checked it first.
* **Speak for yourself.** Write to us in your own words, and mark any AI-written text you include.
* **Respect licences.** Submit only what you have the right to give under the [Apache License 2.0](https://github.com/mlxd/blasius/blob/main/LICENSE), and never code that a tool has copied from an incompatible project.
* **Make it worth the review.** We may close a pull request that takes more effort to review than it saves.

We based these terms on the policies of [NumPy](https://numpy.org/devdocs/dev/ai_policy.html), [SciPy](https://scipy.github.io/devdocs/dev/conduct/ai_policy.html) and [LLVM](https://llvm.org/docs/AIToolPolicy.html), and we thank their authors.
