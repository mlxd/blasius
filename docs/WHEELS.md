<!-- SPDX-License-Identifier: Apache-2.0 -->
# Wheels and sdist

The `blasius` Python package ships as binary wheels and an sdist (ADR 0005). This page is for
people who build or check them, and for authors of a wheel that links `libblasius`. To use the
package from Python, read [API_PYTHON.md](API_PYTHON.md).

| You want to | Read |
|---|---|
| Know which wheels there are and what is in them | [The wheel set](#the-wheel-set) |
| Build from the sdist, also offline | [The sdist](#the-sdist) |
| Link your own wheel against `blasius` | [Consumer wheels](#consumer-wheels) |
| Build and check the wheels on your machine | [Building and checking locally](#building-and-checking-locally) |
| Change the compiler or sysroot of the Linux baseline | [The Linux baseline stage](#the-linux-baseline-stage) |
| Publish a release | [RELEASING.md](RELEASING.md), then the [release checks](#release-checks) |

`pyproject.toml` holds the build (scikit-build-core) and
the [cibuildwheel](https://cibuildwheel.pypa.io) configuration. The wheel's
layout and the tests of the Python package are in
[DEVELOPMENT.md](DEVELOPMENT.md#python-package).

## The wheel set

| Platform | Wheels | Built on |
|---|---|---|
| `manylinux_2_28_x86_64` | `cp312-abi3`, `cp314-cp314t` | Linux x86_64, in the manylinux_2_28 image |
| `manylinux_2_28_aarch64` | `cp312-abi3`, `cp314-cp314t` | Linux aarch64, natively (never emulated) |
| `macosx_15_0_arm64` | `cp312-abi3`, `cp314-cp314t` | macOS 15 arm64 |

Only the Linux x86_64 wheels have been built and checked on their own platform. The aarch64 Linux
builds have run only under emulation, and the macOS wheel steps only on an Intel Mac
([Release checks](#release-checks)).

- One `cp312-abi3` wheel serves every regular CPython from 3.12 on. Free-threaded
  CPython needs its own wheel per version: abi3 doesn't serve it. The set has one
  for each free-threaded CPython that cibuildwheel builds; cibuildwheel 4 and the
  current manylinux images have dropped 3.13t, so today that is `cp314t`.
- Every wheel carries `libblasius` as one shared file and **both** Shipped
  baselines as shared files (`BLASIUS_BASELINE_LINK=shared`,
  `BLASIUS_BASELINE_WIDTHS=both`). Static is never in a wheel. Under
  scikit-build-core, `CMakeLists.txt` rejects any other shape at configure time.
- The Linux wheels also carry the two drop-in libraries that
  [`import blasius.dropin`](DROP_IN.md) opens, and in `blasius/lib/blasius/dropin/` the twelve
  with a [distribution's names](DROP_IN_SYSTEM.md).
- The Linux wheels carry a Shipped baseline whose LAPACK is Fortran built with
  LLVM Flang (ADR 0011), with the Flang runtime linked in statically, so no
  wheel carries or needs `libgfortran`, `libquadmath` or an OpenMP runtime.
  gfortran is never used for a wheel. The manylinux_2_28 image has no Flang, so
  the baseline is built in a separate stage that feeds the wheel build; see
  [the Linux baseline stage](#the-linux-baseline-stage). `baseline-build.json`
  in each wheel records `fortran_compiler: flang` and the pinned LLVM version.
  macOS wheels build `C_LAPACK`: Flang has not been measured on a Mac. A build from
  the sdist takes the platform default (on Linux Fortran + Flang, and configure
  fails when Flang is missing: ADR 0011); `-C
  cmake.define.BLASIUS_LAPACK_FLAVOUR=C` or `BLASIUS_FORTRAN_COMPILER=gfortran`
  choose another baseline explicitly.
- The metadata declares `License-Expression: Apache-2.0 AND BSD-3-Clause AND
  BSD-3-Clause-Open-MPI AND BSD-2-Clause-Views AND Apache-2.0 WITH
  LLVM-exception` and lists `LICENSE`, `NOTICE`
  and `LICENSES/*.txt` as `License-File` (PEP 639).
- Each wheel stays under PyPI's default 100 MB per-file limit.

cibuildwheel builds from the sdist (`cibuildwheel dist/blasius-<version>.tar.gz`),
so every wheel also proves the sdist complete. On Linux, `before-all` reuses the
stage output from the `tools/ci/baseline.py` cache (`--manylinux-flang
--reuse-only`: a missing stage output is an error, never a build or a
fallback) and links it as `build/cibw-baseline`; on macOS it fills the cache.
The build gets the link as `BLASIUS_BASELINE_DIR`. After the build, cibuildwheel repairs the
wheel (`auditwheel repair`, `delocate-wheel`) and runs `tests/wheels/smoke.py`
with pytest in a fresh environment: the package imports, a free-threaded build keeps the GIL
off, and `cblas_ddot` at both widths loads the Shipped baseline.

### The optional package for PyTorch

`blasius-torch` ([DROP_IN.md](DROP_IN.md#pytorch)) is a wheel of its own, with its own version, built from
`python/addons/torch`. The extra `blasius[torch]` installs it. It holds one small library that links
`libblasius` as a [Consumer wheel](#consumer-wheels) does, so `auditwheel` gets the same `--exclude`. It has
no Python extension: one `py3-none` wheel for Linux x86_64 serves every Python and every PyTorch.

```sh
pip wheel python/addons/torch                      # for this machine
cibuildwheel --platform linux python/addons/torch  # for others, with docker
```

There is no wheel for aarch64 or macOS. PyTorch takes its BLAS from other libraries there, and none has been
tried.

## The sdist

- It bundles neither OpenBLAS nor Reference-LAPACK. A build from it downloads the
  releases pinned in `ext/baseline/openblas.pin` and `ext/ref-lapack.pin` and
  checks their SHA-256; a mismatch fails at configure.
- To build it offline, download the two archives first
  ([Building offline](BUILDING.md#building-offline)) and give their full paths:

  ```sh
  SKBUILD_CMAKE_DEFINE="BLASIUS_LAPACK_SRC=/path/to/lapack.tar.gz;BLASIUS_OPENBLAS_SRC=/path/to/openblas.tar.gz" \
      pip wheel blasius-0.2.0.tar.gz
  # Or, instead of OpenBLAS, a prebuilt baseline (a lib/blasius directory with both widths):
  SKBUILD_CMAKE_DEFINE="BLASIUS_LAPACK_SRC=/path/to/lapack.tar.gz;BLASIUS_BASELINE_DIR=/path/to/lib/blasius" \
      pip wheel blasius-0.2.0.tar.gz
  ```

  `-C cmake.define.<NAME>=<value>` works the same way. The FetchContent
  dependency is named `blasius_openblas`, so a parent
  project's own `openblas` never collides with it.
- A platform outside Linux x86_64 and aarch64 and macOS arm64 and x86_64 fails at
  configure with a message saying so, before any download. macOS x86_64 has no
  wheel; Intel Mac users build from the sdist.
- Source builds pass every `cmake.define` through, so a build from the sdist can
  choose the Shipped baseline's threading variant with
  `-C cmake.define.BLASIUS_BASELINE_THREADING=openmp`. The wheel set ships
  `pthreads`.

## Consumer wheels

A Consumer wheel is a wheel with an extension that links `libblasius`, built
with scikit-build-core (CMake) or meson-python. Either way it:

- Puts `blasius` in `build-system.requires` and `dependencies`, pinned
  `blasius>=0.N.P,<0.(N+1)`: the SONAME `libblasius.so.0.N` changes at every 0.x
  minor.
- Gives the extension an rpath to the blasius wheel's lib dir, relative to where
  the extension is installed: `$ORIGIN/../blasius/lib` for an extension in
  `site-packages/<package>/`.
- Leaves `libblasius` out when repairing: `auditwheel repair --exclude
  libblasius.so.0.N`, or on macOS `delocate-wheel --exclude libblasius` with the
  blasius lib dir (`blasius.get_lib_dir()`) on `DYLD_LIBRARY_PATH`.
- Imports `blasius` before loading its own extension.

Repaired without `--exclude`, a Consumer wheel vendors a renamed copy of
`libblasius`, and the process then holds two instances: BLASius logs one Warning
naming both paths. The vendored copy also has no Shipped baseline beside it, so a
BLAS call through it finds no provider.

### With CMake (scikit-build-core)

- `blasius` in `build-system.requires` puts `site-packages/blasius` on
  `CMAKE_PREFIX_PATH`, so `find_package(BLASius)` finds the CMake package.
- The extension links `BLASius::blasius` and gets its rpath from
  `blasius_wheel_rpath(<target> INSTALL_DIR <dir under site-packages>)`.

`tests/wheels/fake_consumer/` is a worked example: a C extension on the stable
ABI with exactly this configuration, for both auditwheel and delocate.

### With meson-python

meson finds `blasius` through pkg-config: the wheel ships `blasius.pc`,
`blasius-compat.pc`, `blasius-compat64.pc`, `blasius-override.pc`,
`blasius-fortran.pc` and `blasius-fortran64.pc` in `blasius.get_pkgconfig_dir()`
(`site-packages/blasius/lib/pkgconfig`). They name their prefix relative to their
own directory (`${pcfiledir}`), so they are correct wherever pip installs the wheel.

```toml
# pyproject.toml
[build-system]
requires = ["meson-python>=0.22.1", "meson>=1.12.1", "ninja>=1.13.2", "blasius>=0.N.P,<0.(N+1)"]
build-backend = "mesonpy"

[project]
dependencies = ["blasius>=0.N.P,<0.(N+1)"]
```

```meson
# meson.build
blasius = dependency('blasius', version: ['>=0.N.P', '<0.(N+1)'])
py.extension_module('_core', 'src/_core.c',
    dependencies: [blasius],
    install: true,
    subdir: 'mypackage',
    install_rpath: '$ORIGIN/../blasius/lib')   # macOS: meson-python makes it @loader_path/../blasius/lib
```

`PKG_CONFIG_PATH` has to name the installed `blasius` before meson runs, which
an isolated build can't do (its environment exists only inside the build). So
install the build requirements into the Python you build for and build without
isolation:

```sh
python -m pip install "meson-python>=0.22.1" "meson>=1.12.1" "ninja>=1.13.2" "blasius>=0.N.P,<0.(N+1)"
export PKG_CONFIG_PATH="$(python -c 'import blasius; print(blasius.get_pkgconfig_dir())')"
python -m pip wheel --no-build-isolation --no-deps -w unrepaired .
auditwheel repair --exclude libblasius.so.0.N -w dist unrepaired/*.whl                  # Linux
DYLD_LIBRARY_PATH="$(python -c 'import blasius; print(blasius.get_lib_dir())')" \
    delocate-wheel --exclude libblasius --require-archs "$(uname -m)" -w dist unrepaired/*.whl  # macOS
```

meson-python keeps the absolute rpath meson adds for an external library's
directory, so the extension's rpath is `$ORIGIN/../blasius/lib` followed by the
build environment's blasius lib dir. The installed extension finds libblasius
through the first entry and never reaches the second.

Under cibuildwheel, run these steps from your own script: cibuildwheel evaluates
`environment` before `before-build`, so a `PKG_CONFIG_PATH` there can't ask a
`blasius` that `before-build` installs.

`tests/wheels/meson_consumer/` is a worked example: the same C extension built
with meson-python, its `meson.build`, and `build-wheel.sh` with the steps above
for Linux and macOS.

## Building and checking locally

```sh
BLASIUS_VENV=$PWD/.venv cmake --workflow --preset wheels
```

The `wheels` preset builds no host BLASius beyond configuring; its tests (label
`wheels`, `tests/wheels/wheels_check.py`) do the work, on Linux x86_64 (or a
native Linux aarch64 host). Each is one pytest test, `wheels.<name>` running
`wheels_check.py::test_<name>` ([Python tests](DEVELOPMENT.md#python-tests)):

| Test | What it shows |
|---|---|
| `wheels.config` | Both cibuildwheel configurations (all three platforms), the licence metadata, no LAPACK-flavour pin, the LLVM pins in `ext/baseline/llvm.pin`, and both Consumers' pins and `--exclude` names in step with the project version. Static; it also runs with the ordinary tests (label `package`). |
| `wheels.glibc_floor` | The glibc-floor check fails a library built with the host's glibc (`pthread_create@GLIBC_2.34`) and passes one needing nothing above 2.28. Host only; it also runs with the ordinary tests (label `package`). |
| `wheels.stage` | The Linux baseline stage (`baseline.py --manylinux-flang`, output in the `blasius-wheel-cache` volume): `baseline-build.json` says Fortran + Flang with the pinned LLVM version, both libraries have every kernel table of `ext/baseline/openblas_cores.txt` (the AVX-512 ones too), the floor check passes on its output from inside the manylinux_2_28 image, and a deliberate host-header build with the release `clang` is rejected. |
| `wheels.sdist` | The sdist builds, holds no OpenBLAS or Reference-LAPACK, and has the pins, the baseline script and the licence metadata. |
| `wheels.openblas_source` | The pinned OpenBLAS tarball (SHA-256 checked), for the offline builds. |
| `wheels.cibuildwheel` | `cp312-abi3` and `cp314t` manylinux_2_28 wheels from the sdist, in docker, on the stage's baseline, repaired as configured. |
| `wheels.audit` | `auditwheel show` passes (manylinux_2_28); `baseline-build.json` says Fortran + Flang; repair left both `-lblasius` shims byte-identical and grafted nothing; one real `libblasius`, both baselines, only system libraries needed, the four pkg-config files with a `${pcfiledir}` prefix, no LGPL runtime; licence metadata; every file's size against the 100 MB limit. |
| `wheels.free_threaded` | The `cp314t` wheel and its free-threaded extension (the smoke test imported it with the GIL off). |
| `wheels.consumer_build` | The fake Consumer through cibuildwheel, repaired with `--exclude` and, for the next test, without. |
| `wheels.consumer` | No `libblasius` in the Consumer wheel; installed beside the blasius wheel it imports and calls through BLASius, and `/proc/self/maps` shows one `libblasius`. |
| `wheels.duplicate` | The wheel repaired without `--exclude` vendors a renamed copy: exactly one duplicate-instance Warning, naming both paths. |
| `wheels.meson_consumer_build` | The meson-python Consumer, built by its `build-wheel.sh` in the manylinux_2_28 image with the network cut (`docker run --network=none`): the pinned meson-python, meson and ninja and the blasius wheel come from one local wheelhouse, meson finds `blasius` through `PKG_CONFIG_PATH=blasius.get_pkgconfig_dir()`, and repair passes `--exclude`. |
| `wheels.meson_consumer` | No `libblasius` in the meson-python Consumer wheel, and an rpath of `$ORIGIN/../blasius/lib`; with the installed blasius wheel's `get_pkgconfig_dir()` as the only search directory, `pkg-config --cflags --libs` gives paths inside site-packages; installed beside the blasius wheel it imports and calls through BLASius, and `/proc/self/maps` shows one `libblasius`. |
| `wheels.sdist_offline` | With the network cut (`unshare -rn`), the sdist builds with `BLASIUS_LAPACK_SRC` and `BLASIUS_OPENBLAS_SRC` in `SKBUILD_CMAKE_DEFINE`. |
| `wheels.sdist_sha` | A wrong SHA-256 in the sdist's pin fails the build; the right one configures. |
| `wheels.sdist_platform` | An unsupported platform, a static `libblasius`, an embedded baseline and a single width each fail at configure. |

Requirements: the tooling venv (`/usr/bin/python3 tools/ci/bootstrap.py`; it pins
`build`, `cibuildwheel`, `auditwheel`, `meson-python`, `meson` and `ninja`), the
system `pkg-config` (pkgconf), docker usable by your user, the
network (the image, the build tooling, the OpenBLAS tarball) and unprivileged
user namespaces for `unshare -rn`. Without docker the container tests report
Skipped.

- The containers run with `--cpuset-cpus=0-7` (`BLASIUS_WHEEL_CPUS` names other processors) and `--network=host`, and without
  cibuildwheel's host mount. Rootless podman can't apply a cpuset (the cgroup
  controller isn't delegated), so the local run uses docker.
- The first run builds the Linux baseline in [the stage](#the-linux-baseline-stage). The docker
  volume `blasius-wheel-cache` keeps that `tools/ci/baseline.py` cache for later
  runs, the wheel containers reuse it from there, and the tests never wipe it;
  `docker volume rm blasius-wheel-cache` drops it.
- The offline sdist build compiles OpenBLAS at both widths on the host (ccache
  helps on later runs).

## The Linux baseline stage

The official LLVM release compiler (`flang`, `clang`, `lld`) needs glibc 2.34, so
it cannot run inside manylinux_2_28 (glibc 2.28). The Linux baseline is therefore
built in a stage outside the cibuildwheel container, and the wheel build, with the image's own gcc for libblasius, only reuses
its output.

- **Pins**, all in `ext/baseline/llvm.pin`: LLVM 23.1.6 (`LLVM-23.1.6-Linux-X64`
  and `-ARM64` release tarballs, SHA-256 checked), the Ubuntu 22.04 stage image
  and the `quay.io/pypa/manylinux_2_28_<arch>` sysroot image, both by digest,
  and the glibc floor (2.28). The stage image installs CMake and Ninja with pip
  (also pinned there) because Ubuntu's CMake is too old to recognise LLVM Flang.
- **Sysroot.** The glibc 2.28 headers and libraries, and the gcc-toolset's
  `crtbeginS.o` and `libgcc`, are copied out of the pinned manylinux_2_28 image.
  The toolset's `libgfortran`, `libquadmath` and `libgomp` are left out on
  purpose. Release `clang` and `flang` get `--sysroot` (and
  `--gcc-install-dir`) from a generated CMake toolchain file, so C and Fortran
  objects and the link see glibc 2.28, never the host's; the link uses the
  release `lld`.
- **Runtime.** The release `libflang_rt.runtime.a` is position-independent, has
  no `libquadmath`, and is linked statically into each baseline library as for
  any Flang build, so the closure is libc, libm and the loader.
- **Glibc floor.** Before the stage output is marked complete,
  `tools/ci/check_glibc_floor.py` reads every ELF file of it and fails on any
  symbol bound above `GLIBC_2.28` (`pthread_create@GLIBC_2.34` is what a build
  with the host's headers gives), so a wrong header path fails here, fast,
  rather than at auditwheel. `wheels.glibc_floor` tests the check on a library
  built with the host's glibc; `wheels.stage` also builds a probe with the
  release `clang` against the stage container's own headers and sees it
  rejected.
- **Cache key.** The key of `tools/ci/baseline.py` carries the LLVM version and
  SHA-256 and the sysroot image digest in place of a compiler path, so the wheel
  container (which has no Flang) derives the same key as the stage.
- **Tool dependency, not shipped.** On x86_64 the release `flang` binary itself loads
  `libquadmath.so.0` when it runs; the stage container installs it as a build
  tool. It reaches no object or wheel (`wheels.audit` and
  `BLASIUS_LGPL_DEPS=refuse` check the closure).

Run it on Linux x86_64 with docker (the containers run with `--rm` on CPUs 0-7):

```sh
python3 tools/ci/baseline.py --manylinux-flang            # prints the baseline dir
python3 tools/ci/baseline.py --manylinux-flang --print-key # the key and its inputs
```

The first run downloads the LLVM release (about 2 GB, kept under
`~/.cache/blasius/manylinux-flang/dl`), unpacks the compilers (about 1.2 GB),
extracts the sysroot (about 250 MB) and builds both widths (about 40 minutes on
8 cores); later runs reuse the cache. `cmake --workflow --preset wheels` runs it
with `--cache-volume blasius-wheel-cache` as its first test (`wheels.stage`), so
the cibuildwheel containers find the output in the volume.

The LAPACK gate runs against the stage output like any prebuilt baseline:

```sh
export BLASIUS_BASELINE_DIR=$(python3 tools/ci/baseline.py --manylinux-flang | tail -1)
cmake --preset lapack && cmake --build --preset lapack && ctest --preset lapack
```

A baseline built in manylinux_2_28 lists the same known failures as any Linux
Flang baseline (`ext/baseline/lapack/known_failures/linux-x86_64/fortran_flang.txt`).

## Release checks

Run these on real hardware before publishing. The macOS steps have passed on an Intel Mac
(macOS 15.8.5, x86_64, ld-1167). They have not been run on Apple Silicon, and the aarch64
Linux builds have run only under emulation.

- **Linux aarch64 wheels.** On a native arm64 Linux host (e.g.
  `ubuntu-24.04-arm`), `cmake --workflow --preset wheels`: the same tests, for
  `manylinux_2_28_aarch64`, including the stage (`LLVM-23.1.6-Linux-ARM64` and the
  aarch64 sysroot image digest, pinned in `ext/baseline/llvm.pin`, are scripted
  but unrun). Never under emulation: neither the LLVM release nor the baseline
  build runs under qemu. The aarch64 known-failure list
  (`known_failures/linux-aarch64/fortran_flang.txt`) must be confirmed on that
  host (ADR 0011).
- **macOS 15 arm64 wheels.** `cibuildwheel --platform macos dist/blasius-<v>.tar.gz`
  on macOS 15, then:
  - `delocate-wheel` (which signs ad hoc with `codesign`) keeps
    `libblasius.0.N.dylib` and the `libblasius.tbd` shim unchanged apart from the
    signature, copies nothing in, and `codesign --verify` passes on every
    dylib in the repaired wheel (on Intel only on those that delocate changed:
    the linker signs for arm64 alone, and Intel needs no signature);
  - the `.tbd` links with Apple's linker: `-L$(get_lib_dir) -lblasius` records
    `@rpath/libblasius.0.N.dylib` (ld-1167 reads both `tbd-v4` and `tbd-v5`;
    ld-1267 is untested);
  - the fake Consumer, repaired with `delocate-wheel --exclude libblasius` and the
    blasius lib dir on `DYLD_LIBRARY_PATH`, holds no `libblasius`; installed
    beside the blasius wheel it imports, calls through BLASius, and the process
    holds one `libblasius` image;
  - the meson-python Consumer, built and repaired by
    `tests/wheels/meson_consumer/build-wheel.sh`, gives the
    same results, and its extension's rpath is `@loader_path/../blasius/lib`;
  - the size of every wheel against the 100 MB limit.
