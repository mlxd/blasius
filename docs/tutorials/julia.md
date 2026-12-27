# Julia

Julia already lets you swap its BLAS while it's running, so this is a short one. We'll solve our problem with
nothing but the standard library, and then point Julia at BLASius. From there you choose the library from
outside, with the same settings as for everything else that uses BLASius.

You'll need Julia, and to follow along with BLASius also Linux and Python 3.12 or newer, since we'll get
BLASius from PyPI. **On a Mac**, the program runs just as well, but [the switch to BLASius](#on-a-mac) doesn't
work yet.

## Get it running

Here's the curve from [Start here](index.md). Save it as `smooth_curve.jl`:

```{literalinclude} ../../examples/tutorials/julia/smooth_curve.jl
:language: julia
:start-after: "Apache-2.0"
```

```sh
julia smooth_curve.jl
```

```text
     x   sin(x)    curve  error bar
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
```

So far that's all Julia, running on the OpenBLAS it comes with.

## Point Julia at BLASius

First, get BLASius:

```sh
python3 -m venv tutorial
. tutorial/bin/activate
pip install blasius
```

Julia sends its BLAS and LAPACK calls through a small library called libblastrampoline, and
`BLAS.lbt_forward` tells that where they should go. Save this as `use_blasius.jl`:

```{literalinclude} ../../examples/tutorials/julia/use_blasius.jl
:language: julia
:start-after: "Apache-2.0"
```

Now have Julia load it before your program, and ask BLASius to say which library it picks:

```sh
BLASIUS_LOG=info julia -L use_blasius.jl smooth_curve.jl
```

You'll get the same table, and above it a few lines from BLASius. The last of them names the OpenBLAS we ship:

```text
blasius[info]: swapped ilp64 from no provider to '/.../libblasius_openblas_ilp64.so'
```

## Try a different library

Let's use the OpenBLAS build that NumPy carries inside. Julia calls with 64-bit integers, so we need the build
for those, and the variable that goes with it. In Python we'd get by with its name, but here we have to say
where it is, and that its routines have `scipy_` in front and `64_` at the end:

```sh
pip install scipy-openblas64
LIBRARY=$(find "$VIRTUAL_ENV/lib/" -name libscipy_openblas64_.so)
BLASIUS_DENSE_ILP64_PROVIDER="$LIBRARY,prefix=scipy_,suffix=64_" \
    BLASIUS_LOG=info julia -L use_blasius.jl smooth_curve.jl
```

```text
blasius[info]: swapped ilp64 from no provider to '/.../libscipy_openblas64_.so'
```

If you'd like BLASius in every session, put `using LinearAlgebra` and the `lbt_forward` line in
`~/.julia/config/startup.jl`, with the full path of the library. To set the number of threads, use
`BLASIUS_THREADS`, as `BLAS.set_num_threads` only reaches Julia's own OpenBLAS.

## On a Mac

libblastrampoline looks for the names that Fortran programs use, and we don't have a library with those for
macOS yet. If you try it, Julia says that it's `Unable to load` the library, and carries on with its own.

You can still switch to Apple's Accelerate, though, with a package that uses the same `lbt_forward`:

```sh
julia -e 'using Pkg; Pkg.add("AppleAccelerate")'
julia -e 'using AppleAccelerate; include("smooth_curve.jl")'
```

## Where to go from here

[Octave, Julia and others](../DROP_IN_SYSTEM.md#julia) has the details, including the few routines that stay
with Julia's own OpenBLAS. [Providers](../PROVIDERS.md) lists the other libraries you can choose from.
