# Changelog

What changed in BLASius for the people who build on it, and what you have to do when you move to a new version. The version in development is on top.

While we are at 0.x, a new minor version (0.1 to 0.2) may break what you built against the old one. A patch release (0.2.0 to 0.2.1) never does.

## 0.2.0-dev

### New features

- **A GPU library, `libblasius_gpu`, to try out.** It calls `gemm`, `trsm` and `gemv` of NVIDIA's cuBLAS on data that is already on the GPU, and you choose the cuBLAS at run time. It is experimental, for Linux only, and off by default: build with `-DBLASIUS_GPU=ON`. `libblasius` and the Python package don't change. ([PR 24](https://github.com/mlxd/blasius/pull/24))
- **JAX with jaxlib 0.12.2 can use BLASius.** That version has a LAPACK of its own built in, which `import blasius.dropin` alone doesn't reach. Install `blasius[jax]` and keep the same import. It is for the CPU, on Linux. A batch of small matrices (`vmap`) can be slower than with JAX's own LAPACK, unless you set `BLASIUS_THREADS=1`. ([PR 27](https://github.com/mlxd/blasius/pull/27))
- **PyTorch from PyPI can use BLASius** for most of its BLAS and LAPACK calls on the CPU. It needs Linux x86_64 and PyTorch 2.4 or newer. Install `blasius[torch]`, import `blasius.dropin` first, and name a provider for dense LP64 before `import torch`. Until you name one, PyTorch keeps its own oneMKL. ([PR 28](https://github.com/mlxd/blasius/pull/28))

- **BLASius without Python.** From 0.2.0 on, each release on GitHub has an archive for Linux x86_64, Linux aarch64 and macOS arm64, to unpack and use from C, C++, Rust or Fortran. ([how](https://github.com/mlxd/blasius/blob/main/docs/BUILDING.md#without-python), [PR 36](https://github.com/mlxd/blasius/pull/36))

### Improvements

- **`blasius.dropin.report()` says what it can't see.** It told us that no module calls another BLAS or LAPACK library, even while JAX 0.12.2 ran on the LAPACK built into jaxlib. Every report now ends with a line on what it can miss. ([PR 23](https://github.com/mlxd/blasius/pull/23))
- **A build from `main` no longer looks like a release.** It calls itself the next version with a mark: `0.2.0-dev`, or `0.2.0.dev0` for pip. You see it in `blasius_version()`, `blasius.__version__`, the pkg-config files and `BLASIUS_VERSION_FULL` in CMake. ([PR 22](https://github.com/mlxd/blasius/pull/22))
- **The value 0 of three sparse enums has a name:** `BLASIUS_SPARSE_LAYOUT_UNSET`, `BLASIUS_SPARSE_DTYPE_UNSET` and `BLASIUS_SPARSE_TASK_UNSET`. BLASius refused that value before, and still does. ([PR 32](https://github.com/mlxd/blasius/pull/32))

### Breaking changes

- **Build your program or package again if you built it against 0.1.** The library's name has the minor version in it, and is now `libblasius.so.0.2` (`libblasius.0.2.dylib` on a Mac). What you linked to 0.1 still asks for the 0.1 library, and doesn't start with only 0.2 installed. Raise your pins too: `find_package(BLASius 0.2)` in CMake, `blasius>=0.2.0,<0.3` for a Python package. If you only use `import blasius.dropin` or `python -m blasius run`, there is nothing to rebuild. ([PR 22](https://github.com/mlxd/blasius/pull/22))
- **C++ code that includes any of our headers needs C++20.** The C headers used to accept C++11, and now stop with an `#error` that says so. Compile with `-std=c++20`, or call BLASius from a C file. Nothing changes for C. ([PR 32](https://github.com/mlxd/blasius/pull/32))

### Documentation

- Tutorials that solve one problem from start to finish, with NumPy and SciPy, JAX, PyTorch, C, C++, Fortran and Rust, a short demo for Julia, and one that measures whether a library for each step pays off. ([PR 30](https://github.com/mlxd/blasius/pull/30))
- `docs/DROP_IN_SYSTEM.md` warns where the drop-in libraries must not be preloaded: NumPy from PyPI aborts, and complex dot products in PyTorch from PyPI give 0 with no error. ([PR 26](https://github.com/mlxd/blasius/pull/26))
- The docs say what a release is tested on. Apple Silicon and Arm Linux are no longer listed as untested: the release of 0.1.0 ran our tests on both. ([PR 25](https://github.com/mlxd/blasius/pull/25))
- `docs/DROP_IN.md` says which versions of jaxlib we serve. ([PR 23](https://github.com/mlxd/blasius/pull/23))
- Three C and C++ samples used `LAPACK_COL_MAJOR`, which none of our installed headers define, so they didn't compile. They now pass the value, 102. ([PR 23](https://github.com/mlxd/blasius/pull/23))
- This changelog. The section of a version is also the text of its release on GitHub. ([PR 33](https://github.com/mlxd/blasius/pull/33))

### Internal

- `tools/set_version.py` sets the version in `CMakeLists.txt` and in every sample, test project and pin that repeats it, and a test fails when one disagrees. ([PR 22](https://github.com/mlxd/blasius/pull/22))
- `AGENTS.md` and `agents/` tell coding agents what they may do here, and pull requests have a template. ([PR 20](https://github.com/mlxd/blasius/pull/20))
- The rules for coding agents name no particular agent, and Claude Code and Codex block the same commands. ([PR 31](https://github.com/mlxd/blasius/pull/31))
- The code follows clang-tidy where it used to suppress it. ([PR 32](https://github.com/mlxd/blasius/pull/32))

## 0.1.0

The first release: link against BLASius once, and choose the BLAS and LAPACK library behind it at run time.

### New features

- **One library to link**, with the CBLAS, LAPACKE and Fortran names under a `blasius_` prefix, for 32-bit and 64-bit integers in the same process. ([PR 4](https://github.com/mlxd/blasius/pull/4), [PR 5](https://github.com/mlxd/blasius/pull/5))
- **An OpenBLAS that is always there**, built and shipped by us, and others you can pick instead: oneMKL, AOCL, Arm Performance Libraries, Apple Accelerate, or a library you name by its path. Change it from the environment, a configuration file or code, even while the program runs. ([PR 3](https://github.com/mlxd/blasius/pull/3), [PR 6](https://github.com/mlxd/blasius/pull/6))
- **A Python package** on PyPI. On Linux, `import blasius.dropin` serves the NumPy and SciPy wheels without rebuilding them. ([PR 10](https://github.com/mlxd/blasius/pull/10))
- **The `blasius` command** shows which library a program gets and why, and compares the ones you have. ([PR 9](https://github.com/mlxd/blasius/pull/9))
