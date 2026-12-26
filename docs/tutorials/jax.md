# JAX

There's a Cholesky, a solve or an SVD somewhere in your JAX program, and you'd like a say in which library
does that part of the work. On the CPU, JAX brings a library along and leaves it at that. With the import we
used for [NumPy and SciPy](numpy-scipy.md) you get to pick one, and your compiled functions, gradients and
batches all come along.

## What we'll build

It's the curve from [Start here](index.md) again, and then the things you came to JAX for: we'll compile it,
differentiate it, and run four versions of it at once. At the end we'll change the library underneath a
compiled function, without compiling it again.

You'll need Python 3.12 or newer on any Linux distribution. From BLASius 0.2 on, there's an optional package
for JAX, and this one command gets you all of it, JAX included:

```sh
python3 -m venv tutorial
. tutorial/bin/activate
pip install "blasius[jax]"
```

**On a Mac**, `import blasius.dropin` doesn't work yet, so JAX stays with the library it came with. Take that
line out of the program below, and it'll still run and give you the same curve. If you'd like to choose the
library there too, you can [call BLASius directly](numpy-scipy.md#on-a-mac).

## Get it running

Save this as `smooth_curve_jax.py`:

```{literalinclude} ../../examples/tutorials/python/smooth_curve_jax.py
:language: python
:start-after: "Apache-2.0"
```

and run it:

```sh
python smooth_curve_jax.py
```

```text
     x   sin(x)    curve  error bar   eager
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
     x   sin(x)    curve  error bar   jit
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
grad: 34.0870
vmap: length 0.5, log likelihood 371.6253
vmap: length 1.0, log likelihood 404.6265
vmap: length 2.0, log likelihood 419.4842
vmap: length 4.0, log likelihood 101.6176
```

## What just happened

You get the same curve twice, once with JAX running each operation as it comes, and once with the whole
function compiled by `jax.jit`. BLASius served the factorisation and the solves in both.

The next line comes from `jax.grad`. We assumed that points count as neighbours when they're about 1 apart,
and `log_likelihood` tells us how well a length like that explains our measurements. Its slope at 1 is
positive, so a longer one would do better. The last four lines agree: `jax.vmap` tried four lengths in one go,
and 2 comes out on top.

As with NumPy, `import blasius.dropin` has to come first, and that import is all there is to it. The optional
package has nothing in it for you to import. JAX also starts out with 32-bit floats, which is why the program
asks for `jax_enable_x64`.

You may be wondering about `Ks @ alpha`. JAX compiles its matrix products and convolutions itself and never
calls a BLAS for them, so there's nothing for BLASius to serve. Whichever library you pick, it gets what's in
`jax.numpy.linalg` and `jax.scipy.linalg`, and the products stay with JAX.

## See which library did the work

Save this next to the first program, as `who_served_jax.py`:

```{literalinclude} ../../examples/tutorials/python/who_served_jax.py
:language: python
:start-after: "Apache-2.0"
```

```sh
python who_served_jax.py
```

Below the tables, you'll now see the OpenBLAS we ship:

```text
JAX used libblasius_openblas_ilp64.so
```

JAX shares this setting with NumPy, so you'd get the same answer if the optional package were missing and JAX
had kept its own library. `pip show blasius-jax` tells you whether it's there. And if your JAX is newer than
the versions we've tested, it also keeps its own library, and you'll get a Warning that says so.

## Try a different library

We'll use the OpenBLAS builds from PyPI again, one for each size of integer:

```sh
pip install scipy-openblas32 scipy-openblas64
BLASIUS_DENSE_ALL_PROVIDER=scipy-openblas python who_served_jax.py
```

```text
JAX used libscipy_openblas64_.so
```

The tables above it haven't changed, and neither has the program. We set both sizes because it depends on
your version of JAX which one it uses: 64-bit from 0.12.2 on, and 32-bit before that. (With an
older one, ask for `dense_lp64` on the last line of `who_served_jax.py`.) The NumPy page has
[more about the two](numpy-scipy.md#bring-numpy-along).

## Keep your compiled functions

Compiling can take a while, so you won't want to do it again only because you've changed the library. You
don't have to. Save this one as `swap_jax.py`:

```{literalinclude} ../../examples/tutorials/python/swap_jax.py
:language: python
:start-after: "Apache-2.0"
```

```sh
python swap_jax.py
```

```text
JAX is compiling
0.4748 from libblasius_openblas_ilp64.so
0.4748 from libscipy_openblas64_.so
```

JAX compiled the function once, and the second call ran on the other library. That works because the compiled
code calls BLASius, and BLASius looks up your current choice on every call.

## Where to go from here

- **Working in batches?** Under `vmap`, JAX makes one call for each matrix, and by default each of those wants
  all of your cores. If your matrices are small, try `BLASIUS_THREADS=1`, which gives every call a single
  thread.
- **Leave your program as it is.** Start it with `python -m blasius run your_program.py`, and you won't need
  the import.
- **Check your version of JAX.** Our [guide to JAX](../DROP_IN.md#jax) lists the ones we've tested, and what's
  served and what isn't. On a GPU, JAX calls the vendor's libraries, and we stay out of the way.
- **Using PyTorch as well?** It works a little differently, so it has [its own page](pytorch.md).
