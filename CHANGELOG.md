# Changelog

What changed in BLASius for the people who build on it, and what you have to do when you move to a new version. The version in development is on top.

While we are at 0.x, a new minor version (0.1 to 0.2) may break what you built against the old one. A patch release (0.2.0 to 0.2.1) never does.

## 0.2.0-dev

### Improvements

- **`blasius.dropin.report()` says what it can't see.** It told us that no module calls another BLAS or LAPACK library, even while JAX 0.12.2 ran on the LAPACK built into jaxlib. Every report now ends with a line on what it can miss. ([PR 23](https://github.com/mlxd/blasius/pull/23))
- **A build from `main` no longer looks like a release.** It calls itself the next version with a mark: `0.2.0-dev`, or `0.2.0.dev0` for pip. You see it in `blasius_version()`, `blasius.__version__`, the pkg-config files and `BLASIUS_VERSION_FULL` in CMake. ([PR 22](https://github.com/mlxd/blasius/pull/22))

### Breaking changes

- **Build your program or package again if you built it against 0.1.** The library's name has the minor version in it, and is now `libblasius.so.0.2` (`libblasius.0.2.dylib` on a Mac). What you linked to 0.1 still asks for the 0.1 library, and doesn't start with only 0.2 installed. Raise your pins too: `find_package(BLASius 0.2)` in CMake, `blasius>=0.2.0,<0.3` for a Python package. If you only use `import blasius.dropin` or `python -m blasius run`, there is nothing to rebuild. ([PR 22](https://github.com/mlxd/blasius/pull/22))

### Documentation

- `docs/DROP_IN.md` says which versions of jaxlib we serve. ([PR 23](https://github.com/mlxd/blasius/pull/23))
- Three C and C++ samples used `LAPACK_COL_MAJOR`, which none of our installed headers define, so they didn't compile. They now pass the value, 102. ([PR 23](https://github.com/mlxd/blasius/pull/23))
- This changelog. The section of a version is also the text of its release on GitHub. ([PR 33](https://github.com/mlxd/blasius/pull/33))

### Internal

- `tools/set_version.py` sets the version in `CMakeLists.txt` and in every sample, test project and pin that repeats it, and a test fails when one disagrees. ([PR 22](https://github.com/mlxd/blasius/pull/22))
- `AGENTS.md` and `agents/` tell coding agents what they may do here, and pull requests have a template. ([PR 20](https://github.com/mlxd/blasius/pull/20))

## 0.1.0

The first release: link against BLASius once, and choose the BLAS and LAPACK library behind it at run time.

### New features

- **One library to link**, with the CBLAS, LAPACKE and Fortran names under a `blasius_` prefix, for 32-bit and 64-bit integers in the same process. ([PR 4](https://github.com/mlxd/blasius/pull/4), [PR 5](https://github.com/mlxd/blasius/pull/5))
- **An OpenBLAS that is always there**, built and shipped by us, and others you can pick instead: oneMKL, AOCL, Arm Performance Libraries, Apple Accelerate, or a library you name by its path. Change it from the environment, a configuration file or code, even while the program runs. ([PR 3](https://github.com/mlxd/blasius/pull/3), [PR 6](https://github.com/mlxd/blasius/pull/6))
- **A Python package** on PyPI. On Linux, `import blasius.dropin` serves the NumPy and SciPy wheels without rebuilding them. ([PR 10](https://github.com/mlxd/blasius/pull/10))
- **The `blasius` command** shows which library a program gets and why, and compares the ones you have. ([PR 9](https://github.com/mlxd/blasius/pull/9))
