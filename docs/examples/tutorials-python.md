# Tutorials: the Python programs

The programs behind the [tutorials](../tutorials/index.md). They all solve the same problem: a smooth
curve, with error bars, through 400 noisy points.

## `smooth_curve.py`

The whole problem with NumPy and SciPy. [NumPy and SciPy](../tutorials/numpy-scipy.md) goes through it
step by step.

```{literalinclude} ../../examples/tutorials/python/smooth_curve.py
:language: python
```

## `who_served.py`

Runs the first program and asks BLASius which libraries did the work.

```{literalinclude} ../../examples/tutorials/python/who_served.py
:language: python
```

## `smooth_curve_direct.py`

The same curve, with NumPy arrays handed to BLASius's own functions. It doesn't need `blasius.dropin`, so it
works on a Mac too.

```{literalinclude} ../../examples/tutorials/python/smooth_curve_direct.py
:language: python
```

## `draw_curve.py`

Draws the picture on [Start here](../tutorials/index.md), with nothing but NumPy and SciPy:

```sh
python draw_curve.py smooth-curve.svg
```

```{literalinclude} ../../examples/tutorials/python/draw_curve.py
:language: python
```

## `smooth_curve_jax.py`

The same problem with JAX: eager, compiled with `jax.jit`, the gradient with `jax.grad`, and four
problems at once with `jax.vmap`. BLASius serves the factorisation and the solves, but not the products,
which JAX compiles itself. It needs BLASius 0.2 or newer with the optional package for
[JAX](../DROP_IN.md#jax).

```{literalinclude} ../../examples/tutorials/python/smooth_curve_jax.py
:language: python
```

## `smooth_curve_torch.py`

The same problem with PyTorch: eager, the gradient, `torch.compile`, `torch.export` and an AOTInductor
package. It needs BLASius 0.2 or newer with the optional package for [PyTorch](../DROP_IN.md#pytorch),
and PyTorch 2.6 or newer. PyTorch keeps its own library until you name one:

```sh
BLASIUS_DENSE_LP64_PROVIDER=shipped-baseline python smooth_curve_torch.py
```

```{literalinclude} ../../examples/tutorials/python/smooth_curve_torch.py
:language: python
```
