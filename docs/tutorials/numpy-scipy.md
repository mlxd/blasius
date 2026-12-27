# NumPy and SciPy

If you installed NumPy and SciPy from PyPI, they each came with an OpenBLAS tucked away inside. That's a
good default, right up to the day you want to try something else and find there's no setting for it.
We'll fix that with one import, and from then on you can pick the library each time you run your code.

## What we'll build

We'll take 400 noisy measurements, recover the curve behind them, and print it with error bars at five
new places. If you'd like to see that as a picture first, it's on [Start here](index.md).

You'll need Python 3.12 or newer, on any Linux distribution or on a Mac with macOS 15 or newer. **On a
Mac**, set up the environment below and then jump to [On a Mac](#on-a-mac): the import we use in the next
few sections only works on Linux so far, so there we take a more direct route to the same curve.

Everything else comes from PyPI:

```sh
python3 -m venv tutorial
. tutorial/bin/activate
pip install blasius numpy scipy
```

## Get it running

Here's the whole program. Save it as `smooth_curve.py`:

```{literalinclude} ../../examples/tutorials/python/smooth_curve.py
:language: python
:start-after: "Apache-2.0"
```

and run it:

```sh
python smooth_curve.py
```

```text
     x   sin(x)    curve  error bar
0.5000   0.4794   0.4748     0.0423
2.5000   0.5985   0.5990     0.0371
5.0000  -0.9589  -0.9588     0.0369
7.5000   0.9380   0.9383     0.0371
9.5000  -0.0752  -0.0779     0.0423
```

## What just happened

We cheated a little and made up the measurements ourselves, as a sine wave with a small, fast wobble on
top. That way we know the right answer, and you can check the curve against it in the `sin(x)` column. It's
within its error bar on every line. The bars are slightly wider at 0.5 and 9.5, since points near the ends
have fewer neighbours to learn from.

Most of the work happens in three places:

- `cholesky` factorises our matrix `K` into the triangle `L`.
- `solve_triangular` uses that triangle to get the weights, and then again for the error bars.
- `Ks @ alpha` multiplies by the weights, and that's our curve.

NumPy and SciPy don't do any of that arithmetic themselves. They pass it on to their OpenBLAS, or they
would have, if it weren't for this line:

```text
import blasius.dropin  # first, before NumPy and SciPy
```

With it, those calls go to BLASius instead, and BLASius hands them to whichever library you've picked. We
haven't picked one yet, so you've just used the OpenBLAS we ship. Everything after that line is the NumPy
and SciPy you already know.

Do keep the import at the top. NumPy looks for its library once, while it's being imported, so by the time
it's loaded we're too late to step in. If you get the order wrong, we'll let you know:

```sh
python -c "import numpy, blasius.dropin"
```

which ends with:

```text
RuntimeError: blasius.dropin was imported after numpy, whose BLAS and LAPACK calls are already bound to the bundled OpenBLAS. Import it first, before anything that imports NumPy or SciPy.
```

## See which library did the work

You can't tell from the numbers which library produced them, so let's ask. Save this next to the first
program, as `who_served.py`:

```{literalinclude} ../../examples/tutorials/python/who_served.py
:language: python
:start-after: "Apache-2.0"
```

```sh
python who_served.py
```

Below the table, you'll now see:

```text
No loaded module calls another BLAS or LAPACK library than BLASius.
NumPy used libblasius_openblas_ilp64.so
SciPy used libblasius_openblas_lp64.so
```

The first line comes from `report()`, which goes through everything your program has loaded and looks for
anything still calling a different library. We're all clear here. In a bigger project with plenty of
packages, this is where you'd find out which one is still going its own way.

It does have a blind spot: if a package has a BLAS compiled right into it, we can't see that from the
outside. From BLASius 0.2 on, the report ends with a line to remind you.

The other two lines are the files that served NumPy and SciPy. They're both the OpenBLAS we ship, and
we'll get to why there are two of them shortly.

## Try a different library

This is what we built BLASius for. You'll need a second library to switch to, and pip can get you one: it's
the OpenBLAS build that the NumPy and SciPy packages carry inside, published on its own.

```sh
pip install scipy-openblas32
```

Now run the same program again, and name the library you want in front of it:

```sh
BLASIUS_DENSE_PROVIDER=scipy-openblas python who_served.py
```

```text
No loaded module calls another BLAS or LAPACK library than BLASius.
NumPy used libblasius_openblas_ilp64.so
SciPy used libscipy_openblas.so
```

SciPy is now running on the library you just installed, and you still get the same table above it. We
didn't edit or rebuild anything, and because the variable only applies to that one command, your next run
is back to where we started. (The "dense" in the name is for ordinary matrices, as opposed to sparse ones.)

If your Linux distribution has an OpenBLAS package installed, you can use that one too. Its name is
`openblas`, and the rest works the same way. The one from Debian and Ubuntu comes with a message that it
`serves no LAPACKE`, which you can ignore here, as SciPy doesn't use that part.

And if you name a library we can't find? You'll get a message that it `could not be used`, and your
program carries on with the OpenBLAS we ship.

## Bring NumPy along

You may have noticed that only SciPy moved. That's also why we saw two files earlier.

Every BLAS call passes along the sizes of its matrices, and libraries can be built to read those as either
32-bit or 64-bit integers. Mix the two up and the sizes turn to nonsense, so we keep them well apart.
You'll see them called **LP64** (32-bit) and **ILP64** (64-bit), and as it happens, SciPy from PyPI uses
the first and NumPy the second.

BLASius serves both in the same program, and lets you pick a library for each. We call these **Slots**:

- `BLASIUS_DENSE_LP64_PROVIDER` is the one SciPy uses. The `BLASIUS_DENSE_PROVIDER` from earlier is short
  for it.
- `BLASIUS_DENSE_ILP64_PROVIDER` is the one NumPy uses.
- `BLASIUS_DENSE_ALL_PROVIDER` sets both at once.

So to bring NumPy along, we need the 64-bit build of the same OpenBLAS, and the variable that sets both:

```sh
pip install scipy-openblas64
BLASIUS_DENSE_ALL_PROVIDER=scipy-openblas python who_served.py
```

```text
No loaded module calls another BLAS or LAPACK library than BLASius.
NumPy used libscipy_openblas64_.so
SciPy used libscipy_openblas.so
```

Some libraries handle both sizes by themselves, and Intel oneMKL is one of them. If you're on Linux x86_64
and happy with its licence, you can try that too:

```sh
pip install mkl
MKLROOT="$VIRTUAL_ENV" BLASIUS_DENSE_ALL_PROVIDER=mkl python who_served.py
```

```text
No loaded module calls another BLAS or LAPACK library than BLASius.
NumPy used libmkl_rt.so.3
SciPy used libmkl_rt.so.3
```

`MKLROOT` tells us where to find oneMKL, which is the environment you set up at the start. And that's NumPy
and SciPy both running on oneMKL, straight from their PyPI packages.

## On a Mac

On macOS we can't step in between NumPy and its library yet, so `import blasius.dropin` stops with an
`ImportError`. You can still call BLASius yourself, and hand it your NumPy arrays. That takes a few more
lines, because we have to spell out the three calls that NumPy and SciPy made for us. Save this as
`smooth_curve_direct.py`:

```{literalinclude} ../../examples/tutorials/python/smooth_curve_direct.py
:language: python
:start-after: "Apache-2.0"
```

```sh
python smooth_curve_direct.py
```

You get the same table as [before](#get-it-running), and then the name of the library that did the work,
which is the OpenBLAS we ship. From here you can switch just like everybody else, and your Mac already has
a second library to switch to, Apple's Accelerate:

```sh
BLASIUS_DENSE_PROVIDER=accelerate python smooth_curve_direct.py
```

The OpenBLAS from PyPI works here as well:

```sh
pip install scipy-openblas32
BLASIUS_DENSE_PROVIDER=scipy-openblas python smooth_curve_direct.py
```

The program isn't only for Macs, by the way. It runs on Linux too, and it's a good starting point if you'd
like to call a routine that NumPy and SciPy don't offer.

## Where to go from here

- **Try it on your own code.** On Linux you don't even need to add the import: start your program with
  `python -m blasius run your_program.py`, and we'll take care of it.
- **Push the curve past the data.** Ask for it at 11 or 12, where we have no measurements, and watch the
  error bars grow.
- **Switch while your program is running.** Our [guide to NumPy and SciPy](../DROP_IN.md) shows you how, and
  what to look out for with threads and child processes.
- **Make your choice stick.** Put it in a
  [configuration file](../CONFIGURATION.md#where-the-configuration-file-is), and you can stop typing the
  variable.
- **See what else you have.** `blasius info` lists the libraries on your machine, and
  [Providers](../PROVIDERS.md) tells you what to expect from each.
