# Start here

You've taken measurements of your workload, and they're a little off. You want to map out the curve
behind them, and know if you can trust it. That's the goal for these tutorials, where BLAS is just an
implementation detail you won't need to know in any depth to follow along.

![Grey dots scatter around a wave from 0 to 10. A blue curve runs through the middle of them. After 10, where the dots stop, a light blue band opens up around the curve.](smooth-curve.svg)

Here's where we'll end up. The grey dots are 400 noisy measurements, and the blue line is the curve we
recover from them. The light blue band is its error bar. You won't spot it between 0 and 10, because
with that many points nearby it's thinner than the line itself. Past 10 we've run out of measurements, so
the band opens up to tell you that you're now looking at a guess.

## How we get there

We'll use **Gaussian process regression**, which builds on something you'd probably assume anyway:
measurements taken close together should have similar values. We put that to work in three steps:

1. **Compare every point with every other one.** With 400 points that's a 400 by 400 matrix, holding
   numbers near 1 for close neighbours and near 0 for points far apart.
2. **Work out how much each point should count.** We're after 400 weights that pull the curve close to all
   of the points at once, which means solving 400 equations together. A **Cholesky factorisation** splits
   our matrix into two triangular ones, and those we can solve one unknown at a time.
3. **Ask for the curve wherever you need it.** We compare the new place with our 400 points, multiply by
   the weights and add it all up. The same triangle then gives us the error bar.

We draw the error bar at two standard deviations either side, so if our assumptions hold, you'd expect
the true curve to be inside it about 95% of the time.

## Where BLAS comes in

Those steps are matrix products, a factorisation and triangular solves, and nobody writes those by hand
any more. Your code hands them to **BLAS** and **LAPACK**, two standard sets of routines that libraries
like OpenBLAS, Intel oneMKL and Apple Accelerate all implement. Any of them will get you the same curve,
give or take some rounding, but which one runs best depends on your machine and your problem.

Usually that choice was made for you when somebody built your software. With BLASius in between, it's
yours: you keep the code you have, and pick the library when you run it. We call that library a
**provider**, and if you never pick one, you'll be using the OpenBLAS we ship.

## Where to next

**If you're working in Python**, head over to [NumPy and SciPy](numpy-scipy.md). We'll solve the whole
problem in about 40 lines, see which library did the work, and swap it for another without touching the
code. There's a version for Macs on the same page.

**If you're using JAX or PyTorch**, the same import can serve [JAX](jax.md) and [PyTorch](pytorch.md) on
Linux, from BLASius 0.2 on. We take our curve through compiled functions and gradients there, and change the
library without compiling again.

**If you're writing C, C++, Fortran or Rust**, we have a page for each: [C](c.md), [C++](cpp.md),
[Fortran](fortran.md) and [Rust](rust.md). You'll build the whole program with a command or two, and pick the
library when you start it. The C++ one even changes library while it's running.

**If you're working in Julia**, there's [a short demo](julia.md) that uses the switch Julia already has.

**If you're wondering whether to mix libraries**, one for each kind of work, we've got
[a demo that measures it](library-per-step.md). It didn't pay off for us, and it shows you how to find out
whether it does for you.

**If it's somebody else's program**, and it uses your system's BLAS, you can still choose what runs
underneath. We show how with [Octave, Julia and others](../DROP_IN_SYSTEM.md).

```{toctree}
:hidden:

numpy-scipy
jax
pytorch
c
cpp
fortran
rust
julia
library-per-step
```
