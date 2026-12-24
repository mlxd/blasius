# Python API

`import blasius`: the wheel's Python package. It mirrors the C++ wrapper name for name
for configuration and introspection, and has no BLAS or LAPACK call wrappers; a routine's
address from `lookup` is callable through `ctypes`. The calls come from the nanobind
extension module `blasius._blasius`. Their signatures are those of its typing stub,
`blasius/_blasius.pyi`, which the wheel ships with a `py.typed` marker.

The examples on this page run under doctest against the installed wheel (the
`python.doctest` CTest test; see [DEVELOPMENT.md](../DEVELOPMENT.md#documentation)).

<!-- sphinx-autoapi parses the package and the stub statically and writes
reStructuredText, so its directives run inside eval-rst; the docstrings are
reStructuredText too. The module-level Slot aliases come from the stub; `__version__`
is listed by name, because autoapi skips dunder data. -->

```{eval-rst}
.. autoapimodule:: blasius
   :members:
   :undoc-members:
   :imported-members:

.. autoapidata:: blasius.__version__
   :annotation: : str, the wheel's version (the same as blasius_version())

```
