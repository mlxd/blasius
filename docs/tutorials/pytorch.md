# PyTorch

PyTorch from PyPI has Intel oneMKL built right into it on Linux, and that's often a fine choice. If you're
happy with it, you can leave it alone, and so do we: nothing changes for PyTorch until you name a library
yourself.

This page is for when you do have a reason. Maybe NumPy, SciPy and PyTorch should all run on the same library,
or you'd like a different oneMKL than the one you were given, or you're chasing an odd result and want to rule
the library out.

## What we'll build

It's the curve from [Start here](index.md) once more, written with `torch.linalg`. We'll run it as ordinary
PyTorch and take a gradient, and then put it through `torch.compile`, `torch.export` and AOTInductor, to see
that your choice of library holds for all of them.

You'll need Linux on x86_64, Python 3.12 or newer, PyTorch 2.6 or newer, and a C++ compiler such as `g++`,
which PyTorch uses for the compiled parts. From BLASius 0.2 on, there's an optional package for PyTorch. It
doesn't install PyTorch itself, so that you can choose the build you want. We'll take the one for the CPU:

```sh
python3 -m venv tutorial
. tutorial/bin/activate
pip install torch --index-url https://download.pytorch.org/whl/cpu
pip install "blasius[torch]"
```

**On a Mac**, `import blasius.dropin` doesn't work yet, and PyTorch uses Apple's Accelerate there. Take that
line out of the program below and it's an ordinary PyTorch program. To choose the library on a Mac, you can
[call BLASius directly](numpy-scipy.md#on-a-mac) from NumPy.

## Get it running

Save this as `smooth_curve_torch.py`:

```{literalinclude} ../../examples/tutorials/python/smooth_curve_torch.py
:language: python
:start-after: "Apache-2.0"
```

This time we name the library from the start. `shipped-baseline` is the OpenBLAS that comes with BLASius:

```sh
BLASIUS_DENSE_PROVIDER=shipped-baseline python smooth_curve_torch.py
```

```text
     x   sin(x)    curve  error bar   eager
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
grad: 34.0870
```

Three more tables follow with the same numbers, one each for `torch.compile`, `torch.export` and AOTInductor.
PyTorch may log a few warnings about a "missing c-shim implementation" along the way. They come from its own
compiler, with or without BLASius, and you can ignore them here.

## What just happened

BLASius served the factorisation, the solves and the matrix products, in all four versions of the curve and
in the gradient. That last one says our points would be explained better if we counted them as neighbours over
a longer distance than 1.

The compiled versions come along because PyTorch doesn't generate its own code for this kind of linear algebra.
What it compiles still calls the same library as before, and that's the call we take. It holds for a
package that AOTInductor wrote on a machine without BLASius, too.

There are two things to get right, and both have to happen before `import torch`:

- **Import `blasius.dropin` first,** as with NumPy.
- **Name a library.** PyTorch settles on its library while it's being imported, so if you haven't named one by
  then, it keeps its own oneMKL.

## See which library did the work

Save this next to the first program, as `who_served_torch.py`:

```{literalinclude} ../../examples/tutorials/python/who_served_torch.py
:language: python
:start-after: "Apache-2.0"
```

Run it without naming a library, and below the tables you'll see that PyTorch was left alone:

```sh
python who_served_torch.py
```

```text
PyTorch used its own library
```

Now let's give it another one. The OpenBLAS build that SciPy uses is on PyPI:

```sh
pip install scipy-openblas32
BLASIUS_DENSE_PROVIDER=scipy-openblas python who_served_torch.py
```

```text
PyTorch used libscipy_openblas.so
```

SciPy listens to the same variable, so if your program uses both, they'll be on the same library. NumPy has
[one of its own](numpy-scipy.md#bring-numpy-along), and `BLASIUS_DENSE_ALL_PROVIDER` sets all three at once.

## Keep your compiled model

Once BLASius serves PyTorch, you can also change the library while your program runs, and a compiled model
doesn't need compiling again. Save this as `swap_torch.py`:

```{literalinclude} ../../examples/tutorials/python/swap_torch.py
:language: python
:start-after: "Apache-2.0"
```

```sh
python swap_torch.py
```

```text
0.4748 from libblasius_openblas_lp64.so
0.4748 from libscipy_openblas.so
```

We've told PyTorch to stop with an error if it ever has to compile again, and it didn't have to.

## When to leave it alone

Not everything in PyTorch goes through a library that we can replace. If your program is mostly one of these,
naming another library won't do much for you:

- **Convolutions in 32-bit floats, and LSTMs.** They run on oneDNN, which is also built into PyTorch.
- **Products of whole batches,** such as `bmm`. Those stay on PyTorch's oneMKL, and so do sparse matrices.
- **Dot products of complex numbers.** `dot` and `vdot` stay on oneMKL as well, because PyTorch expects
  a complex result in a different form from the one we return.

They all keep working as they did before, next to the calls we do serve.

Be careful with attention, too. PyTorch makes those calls from several threads of its own, and an OpenBLAS that
brings its own threads, like the one we ship, doesn't get along well with that. You're better off staying on
oneMKL there. We've [measured it](../DROP_IN.md#pytorch), along with a few other cases to look out for.

## Where to go from here

- **Set the number of threads with `BLASIUS_THREADS`.** The OpenBLAS we ship doesn't listen to
  `torch.set_num_threads`.
- **Try another oneMKL.** Our [guide to PyTorch](../DROP_IN.md#pytorch) has the order your imports need to be in
  when NumPy or SciPy is around.
- **Leave your program as it is.** Start it with `python -m blasius run your_program.py`, and you won't need
  the import.
- **Using JAX as well?** That has [its own page](jax.md).
