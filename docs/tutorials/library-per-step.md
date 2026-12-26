# Demo: a library for each step

One BLAS is quickest at matrix products, another one at an SVD, and your program does both. Couldn't you run
each part on the library that's best at it? With BLASius you can, since you can change library while your
program is running. Whether you *should* is another matter. On our machine the answer was no, and we'll show
you how we found out, so that you can check on yours.

## What we'll run

You've measured hundreds of things about each of a few thousand samples, and you're looking for the few
patterns behind them all. Our program does that in seven steps, with products, a Cholesky factorisation, a QR
and an SVD, so there's something in it for every library. First it times each step on every library it
can find. Then it runs the whole job once more, and changes to the fastest library before each step.

You'll need a C compiler and Python 3.12 or newer, on any Linux distribution or on a Mac with macOS 15 or
newer. As on the [C page](c.md), Python is only there to fetch BLASius:

```sh
python3 -m venv tutorial
. tutorial/bin/activate
pip install blasius
```

You'll also want a second library that isn't just another OpenBLAS. **On a Mac** that's Apple's Accelerate,
which you already have. **On Linux x86_64**, Intel oneMKL is a good one, if you're happy with its licence:

```sh
pip install mkl
```

## Get it running

Save this as `fastest_per_step.c`. It's a long one, and there's no need to read it all first:

```{literalinclude} ../../examples/demos/fastest_per_step.c
:language: c
:start-at: "#include <errno.h>"
```

```sh
lib="$(python -c 'import blasius; print(blasius.get_lib_dir())')"
include="$(python -c 'import blasius; print(blasius.get_include_dir())')"
cc -O2 fastest_per_step.c -I"$include" -L"$lib" -Wl,-rpath,"$lib" -lblasius -lm -o fastest_per_step
export MKLROOT="$VIRTUAL_ENV"
./fastest_per_step 1500
```

Your times will be different. These are ours, from an AMD Ryzen 7 5800X3D with 8 threads, where `[1]` is the
OpenBLAS we ship, `[2]` is the one from our Linux distribution, and `[3]` is oneMKL 2026.1:

```text
1500 things measured on 3000 samples; milliseconds, the best of 5 runs
                  [1]        [2]        [3]    swapped  runs on
gram          20.3634    20.5564    29.0631    30.6038  [1]
factor         6.0003     5.9392     5.2364    14.5034  [3]
solve         23.5772    22.8857    29.3431    50.8346  [2]
sample        38.0439    38.4164    42.7947    50.3020  [1]
qr            30.4674    31.1657    18.5032    92.4083  [3]
project       19.6123    19.4557    21.8412    22.6968  [2]
svd          205.3594   207.6391   147.3412   164.4472  [3]
total        343.4239   346.0582   294.1229   425.7961

The swapped run took 1.45 times as long as [3], the fastest single provider.
```

`MKLROOT` tells BLASius where pip put oneMKL. If you don't have it, that line does no harm.

## What just happened

Look at the first three columns, and it seems like a sure thing. OpenBLAS is ahead on most of the products,
and oneMKL is well ahead on the QR and the SVD. But then we put the best of both together, and the `swapped` run
took 1.45 times as long as oneMKL by itself.

It's not the change of library that costs so much. It's the threads. Each library has its own, and when
they've finished a call they don't go to sleep right away, because the next call might be along any moment. So
when that next call goes to the other library, both sets of threads want the same cores.

## Send the idle threads to sleep

You can tell the libraries not to wait around like that:

```sh
OPENBLAS_THREAD_TIMEOUT=4 OMP_WAIT_POLICY=PASSIVE KMP_BLOCKTIME=0 ./fastest_per_step 1500
```

```text
1500 things measured on 3000 samples; milliseconds, the best of 5 runs
                  [1]        [2]        [3]    swapped  runs on
gram          20.4140    20.3232    29.1111    21.1890  [2]
factor         6.3912     6.5221     5.1945     5.4271  [3]
solve         23.5388    22.5877    29.6149    22.8410  [2]
sample        38.4707    38.2326    43.2491    38.1479  [2]
qr            38.0801    44.2366    19.1091    19.4865  [3]
project       19.6806    19.5850    22.2214    19.9670  [2]
svd          216.2868   227.2471   170.3229   170.7995  [3]
total        362.8622   378.7342   318.8230   297.8581

The swapped run took 0.93 times as long as [3], the fastest single provider.
```

Now the swapped run is the fastest one in the table, and this is where it'd be easy to stop and call it a win.
Compare it with the first table, though. These settings slow oneMKL down when it's on its own, from 294 to
319 ms. If we just leave it alone, it takes 294 ms for the whole job, and all of our swapping gets us to
298.

We tried a smaller job as well, with 500 instead of 1500, and there oneMKL on its own was clearly faster. With a
single thread for everything, it came out as a tie. So for this program, on this machine, we'd pick one
good library and leave it at that.

## When it's worth a try

It could go the other way for you, if one step takes up most of your time and one library is far ahead on it.
Try it with your own steps in the place of ours, and watch out for the two things that nearly caught us:

- **Time the whole run,** and not just each step. The steps on their own won't show you what the libraries do
  to each other.
- **Compare with the best you can get without any of this:** one library, with its normal settings.

There's another good use for this. Say you've written a kernel yourself, or generated one, and you want to
know how it does inside a real program. Build it into a shared library under its usual name, such as
`cblas_dgemm`, and name that library:

```bash
./fastest_per_step 1500 shipped-baseline mkl /path/to/libmykernels.so
```

You don't need to write a whole BLAS for that. BLASius asks for `cblas_ddot`, to see that it's got the right
kind of library, so put that in too. Everything else you leave out runs on the OpenBLAS we ship, and you'll
get a message that says so.

## Where to go from here

- **Change library in your own program.** It's one call, `blasius_set_provider`, and it holds for the whole
  process, so make it from one thread. The [C interface](../API_C.md#change-the-provider-while-the-program-runs)
  has the details, and the [C++ page](cpp.md) has a shorter example.
- **Find out what you've got.** `blasius info` lists the libraries on your machine, and
  [Providers](../PROVIDERS.md) tells you what to expect from each.
