# Rust

If you use `ndarray-linalg`, you've met its list of features: `openblas-static`, `netlib-system`,
`intel-mkl-static` and so on. You pick one in `Cargo.toml`, and that's the library you've got until you
build again. We'll leave all of them out and link BLASius, so that you can pick the library when you start
the program.

## What we'll build

We'll take 400 noisy measurements, recover the curve behind them, and print it with error bars at five
new places. If you'd like to see that as a picture first, it's on [Start here](index.md).

You'll need Rust 1.78 or newer and a C compiler, which Rust uses for linking, on any Linux distribution or
on a Mac with macOS 15 or newer. The quickest way to get BLASius is its package on PyPI, which has the
libraries in it, so you'll also want Python 3.12 or newer:

```sh
python3 -m venv tutorial
. tutorial/bin/activate
pip install blasius
```

No Python on your machine, or you'd rather keep it out of your build? Then skip that, and get BLASius as
described under [Without Python](#without-python). The rest of the page is the same for you, except that
you leave out `--features wheel`.

## Get it running

There are three files. Make a folder for them:

```sh
mkdir -p gaussian-process/src
cd gaussian-process
```

This is `Cargo.toml`. Notice that `ndarray-linalg` has no features turned on:

```{literalinclude} ../../examples/tutorials/rust/Cargo.toml
:language: toml
:start-at: "[package]"
```

This is `build.rs`, which finds BLASius and tells Cargo to link it:

```{literalinclude} ../../examples/tutorials/rust/build.rs
:language: rust
:start-at: "use std::path"
```

And this is the program, `src/main.rs`:

```{literalinclude} ../../examples/tutorials/rust/src/main.rs
:language: rust
:start-at: "use std::error"
```

Now run it:

```sh
cargo run --features wheel
```

```text
     x   sin(x)    curve  error bar
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
BLASius used libblasius_openblas_lp64.so
```

On a Mac, that last name ends in `.dylib`.

## What just happened

We made up the measurements ourselves, as a sine wave with a small, fast wobble on top, so you can check
the curve against the right answer in the `sin(x)` column. It's within its error bar on every line.

The part that does the work is `run`, and there's nothing of ours in it:

- `cholesky` factorises our matrix `k` into the triangle `l`.
- `solve_triangular` uses that triangle to get the weights, and then again for the error bars.
- `cross.t().dot(&alpha)` multiplies by the weights, and that's our curve.

`ndarray` and `ndarray-linalg` pass that work on to BLAS and LAPACK by their usual names, and leave it to
you to link something that has them. That's the job of the three `-l` lines in `build.rs`. The first two
are small libraries with the usual names in them, which hand every call to the third, BLASius itself.

You can't tell from the numbers which library did the work, so `provider_of` asks. We don't have a crate for
BLASius, so the program declares the two C functions it needs for that. It's the only part you'd leave out
if you don't care to ask.

## Try a different library

We haven't picked a library yet, so that was the OpenBLAS we ship. You'll need a second one to switch to.
**On a Mac** you already have one, Apple's Accelerate:

```sh
BLASIUS_DENSE_PROVIDER=accelerate cargo run --features wheel
```

The table stays the same, and the last line is now `BLASius used Accelerate`. Cargo had nothing to build,
and because the variable only applies to that one command, your next run is back to where we started.

**On Linux**, or if you'd like another one on your Mac, pip can get you the OpenBLAS build that NumPy and
SciPy use:

```sh
pip install scipy-openblas32
openblas="$(python -c 'import scipy_openblas32 as b; print(b.get_lib_dir(), b.get_library(fullname=True), sep="/")')"
BLASIUS_DENSE_PROVIDER="$openblas,prefix=scipy_" cargo run --features wheel
```

```text
     x   sin(x)    curve  error bar
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
BLASius used libscipy_openblas.so
```

That's how you name any library that BLASius doesn't know: by its path. This one also puts `scipy_` in
front of all its function names, so we have to say that too. For the ones it does know, a word will do:
`openblas` is the one from your Linux distribution, and `mkl` is Intel oneMKL. The `openblas` from Debian
and Ubuntu comes with a message that it `serves no LAPACKE`, which you can ignore here, as `ndarray-linalg`
doesn't use that part.

And if you name a library we can't find? You'll get a message that it `could not be used`, and your
program carries on with the OpenBLAS we ship.

## Without Python

A Python package is a zip file with another name, and nothing we need from this one is written in Python.
So you can download it from [its page on PyPI](https://pypi.org/project/blasius/#files) and unpack it
yourself. Take the file whose name fits your machine: it has `manylinux` or `macosx` in it, and then your
processor. The Python version in the name doesn't matter here.

Put it next to `Cargo.toml`, unpack it, and tell `build.rs` where the libraries are:

```sh
unzip -q blasius-*.whl -d blasius-wheel
export BLASIUS_LIB_DIR="$PWD/blasius-wheel/blasius/lib"
cargo run
```

You get the same output as [before](#get-it-running). Your program remembers that folder, so leave it where
it is.

If you came here from the page for another language, the same folder works for you: use it for `lib`, and
`blasius-wheel/blasius/include` for the headers. For CMake, `BLASius_DIR` is the folder `cmake/BLASius`
inside it.

## Where to go from here

- **Try it in your own crate.** Copy `build.rs`, and turn off the features of `ndarray-linalg` that pick a
  library. If you call `cblas` or `lapack` crates yourself, the same three `-l` lines serve them.
- **Push the curve past the data.** Ask for it at 11 or 12, where we have no measurements, and watch the
  error bars grow.
- **Make your choice stick.** Put it in a
  [configuration file](../CONFIGURATION.md#where-the-configuration-file-is), and you can stop typing the
  variable.
- **See what else you can ask.** Everything in the [C interface](../API_C.md) is there for Rust too, from
  the number of threads to changing library while your program runs.
