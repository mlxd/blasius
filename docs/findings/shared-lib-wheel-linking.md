<!-- SPDX-License-Identifier: Apache-2.0 -->
# Shipping a shared C library in a wheel for other wheels to link

## Question

How should `libblasius` ship as a Python wheel so that other wheels (Consumers) can link against it at build time and find it at run time, with one shared instance per process? This covers the producer wheel's layout, how a Consumer's build finds the library, how its binaries find it at run time on Linux and macOS, what `auditwheel` and `delocate` do to a cross-wheel dependency, and what goes wrong when two Consumer wheels each vendor a copy.

## System

- Linux x86_64, glibc 2.44, for the local inspection and the one load experiment.
- Wheels inspected as installed: scipy-openblas32 0.3.31.126.1, the OpenBLAS copies bundled in NumPy and SciPy wheels, `nvidia-cublas-cu12` and `nvidia-cusolver-cu12` 12.1, torch 2.4.1, and a Python extension wheel that already depends on scipy-openblas32 through a cross-wheel rpath.
- Tool behaviour read from the projects' documentation and sources: scikit-build-core (Apache-2.0), auditwheel (MIT), delocate (BSD-2-Clause), CMake's documentation, RAPIDS `libcudf`/`pylibcudf` (Apache-2.0), pybind11 (BSD-3-Clause), and the `ld.so(8)` man page.

## Method

- Read each installed wheel's `WHEEL` and `RECORD` files and ran `readelf -d` on its shared objects, recording the library path, SONAME, `RPATH`/`RUNPATH`, headers, CMake or pkg-config metadata, and any import-time loading helper.
- Read the documentation and the repair code paths of scikit-build-core (install directory, wheel tag, search paths, dynamic linking guide), auditwheel (`repair`, `--exclude`, rpath handling) and delocate (`--exclude`, rpath sanitising, install-name rewriting), and CMake's `find_package` search patterns, `SOVERSION` and `install()`.
- Read how RAPIDS pins and excludes `libcudf` in `pylibcudf`, and how torch preloads the `nvidia-*` wheels.
- **Load experiment.** Built `libconsumer.so` with `DT_NEEDED libblasius.so.0` and no rpath. Loaded it from Python directly, then again after `ctypes.CDLL("<path>/libblasius.so.0", RTLD_LOCAL)`, and called through it.

## Results

### The pattern is established

A **library-only wheel** (tag `py3-none-<platform>`, platlib) installs the shared library, headers and a CMake package config under its own import package, and Consumer wheels depend on it. Precedents:

| Package | Library | Build metadata | Run-time helper |
|---|---|---|---|
| scipy-openblas32 0.3.31 | `scipy_openblas32/lib/libscipy_openblas.so`, unversioned SONAME, `RPATH $ORIGIN`, bundled hashed `libgfortran`/`libquadmath` | relocatable `OpenBLASConfig.cmake`, `scipy-openblas.pc`, `pkg_config` entry point | `get_include_dir()`, `get_lib_dir()`, `get_library()`, `get_pkg_config()`; loads the library `RTLD_GLOBAL` at import |
| `nvidia-cublas-cu12` 12.1 | `nvidia/cublas/lib/libcublas.so.12`, `RUNPATH $ORIGIN` | none | none |
| `nvidia-cusolver-cu12` | `RUNPATH $ORIGIN:$ORIGIN/../../cublas/lib:…`, a cross-wheel rpath between siblings | none | none |
| RAPIDS `libcudf` | `libcudf/lib64/libcudf.so`, unversioned SONAME | `cmake.prefix` entry point | `libcudf.load_library()`, loads `RTLD_LOCAL` |
| pybind11 | header-only | `share/cmake/pybind11/`, `pkg_config` entry point, `wheel.install-dir = "pybind11"` | `get_include()`, `get_cmake_dir()` |

RAPIDS pins `libcudf==<version>.*` in both `build-system.requires` and `project.dependencies` of `pylibcudf`. auditwheel's maintainer gives the same advice for excluded libraries: the hard version requirement belongs in the wheel metadata, generated at build time.

### Build time

- scikit-build-core's `wheel.install-dir = "blasius"` makes everything CMake installs (`lib/`, `include/`, `lib/cmake/blasius/`) land under `site-packages/blasius/`. `wheel.py-api = "py3"` gives one `py3-none-<platform>` wheel per platform rather than per CPython. CMake builds are platlib by default.
- scikit-build-core puts the build environment's `site-packages` on `CMAKE_PREFIX_PATH`. CMake's config-mode search pattern `<prefix>/<name>*/(lib/<arch>|lib*|share)/cmake/<name>*/` then matches `site-packages/blasius/lib/cmake/blasius/`, so `find_package(blasius)` works with no entry point. A `cmake.root` entry point makes it explicit.
- An exported CMake targets file that computes its prefix from its own location works from both the isolated build environment and the run-time environment.
- Consumers not built with scikit-build-core use `get_cmake_dir()`, `get_include_dir()` and `get_lib_dir()` helpers (the pybind11 and scipy-openblas convention), a `--cmakedir` command line, or a relocatable `.pc` file.

### Run time, Linux

- Search order (`ld.so(8)`): `DT_RPATH` (only without `DT_RUNPATH`), `LD_LIBRARY_PATH`, `DT_RUNPATH`, the cache, the default directories. `DT_RUNPATH` applies only to an object's own `DT_NEEDED` entries, not to its dependencies' dependencies, so every Consumer binary that needs `libblasius` needs its own entry.
- A relative rpath (`$ORIGIN/../blasius/lib`, depth adjusted per binary) is scikit-build-core's recommendation and what torch (`$ORIGIN/../../nvidia/cublas/lib`) and the inspected extension wheel (`$ORIGIN/../scipy_openblas32/lib`) already carry.
- Preloading by import is the other common route: torch globs `nvidia/<pkg>/lib/lib*.so.*` on `sys.path` and loads each with `ctypes`, because the `nvidia-*` wheels are purelib and torch is platlib; `pylibcudf` imports `libcudf` and loads the library `RTLD_LOCAL`.
- **Load experiment:** `libconsumer.so` without an rpath fails to load ("cannot open shared object file"). After `ctypes.CDLL(<path>, RTLD_LOCAL)` of `libblasius.so.0`, it loads and calls through: glibc satisfies `DT_NEEDED` by matching the already loaded object's SONAME, even under `RTLD_LOCAL`.

### Run time, macOS (from documentation)

The library takes install name `@rpath/libblasius.N.dylib` (CMake's default with `MACOSX_RPATH`; `SOVERSION` forms the install name), and Consumers add `LC_RPATH @loader_path/../blasius/lib`.

### Repair tools

- **The default is to vendor.** auditwheel copies each external library into the wheel, renames it `<base>-<shorthash>.<ext>`, resets its SONAME and rewrites the Consumer's `DT_NEEDED`. A naively repaired Consumer wheel gets its own private `libblasius-<hash>.so`. The inspected extension wheel already vendors `libgomp-<hash>.so.1.0.0` this way.
- **Excluding.** `auditwheel repair --exclude <SONAME>` (repeatable, wildcards allowed) leaves the library out and asks that wheel metadata carry the dependency. RAPIDS excludes `libcudf.so` and its siblings for every wheel. auditwheel's manylinux policy check ignores excluded libraries, so the excluded library must be built on the same or an older manylinux image than its Consumers.
- **Rpath survival.** auditwheel keeps an existing rpath entry only if it resolves inside the wheel root, by a pure path comparison with no existence check, and drops others at debug log level only. The unpacked wheel root corresponds to `site-packages`, so `$ORIGIN/../blasius/lib` survives; one `..` too many, or an absolute path, is silently dropped.
- **delocate**: `--exclude` matches any library path containing the string; rpath sanitising (on by default) keeps only `@loader_path/` and `@executable_path/` entries, so `@loader_path/../blasius/lib` survives; excluded libraries' install names are not rewritten.
- The producer wheel is repaired normally. Libraries opened with `dlopen` are invisible to auditwheel, so run-time-loaded providers are never vendored.

### Two Consumer wheels that each vendor a copy

- **Two instances, silently.** The hashed names differ, so both load. Each copy has its own dispatch table, provider choice, configuration, Swap state and thread count, and a guard keyed on SONAME or path cannot see the other. Detecting it needs a process-wide rendezvous the renaming cannot change, such as an environment variable or a well-known symbol found with `dlsym(RTLD_DEFAULT, …)`.
- **Symbols are not renamed.** Both copies export the same names. Under `RTLD_LOCAL` each Consumer binds its own copy, but once any copy enters global scope (`RTLD_GLOBAL`, `LD_PRELOAD`, linked into the executable), later libraries' references resolve to it first and calls cross instances. macOS two-level namespaces mostly prevent this.
- **Duplicated runtimes are already common**: NumPy and SciPy each vendor an OpenBLAS (`libscipy_openblas64_-<hash>.so` and `libscipy_openblas-<hash>.so`) plus a `libgfortran` each. The pypackaging-native project lists multiple OpenBLAS copies, pthreads/OpenMP oversubscription and the lack of run-time BLAS switching as open problems.
- **Version skew.** Vendored copies can be different versions. A shared wheel lets pip resolve one version for every Consumer, so a conflict fails at install time.

### Packaging pitfalls

- **Wheels hold no symlinks**; they become copies (PEP 778, which would fix this, is deferred). `VERSION` plus `SOVERSION` installs three files. `SOVERSION` alone with `NAMELINK_SKIP` installs one real file equal to the SONAME; an unversioned SONAME is the alternative, with the ABI carried by the version pin.
- **`lib` against `lib64`**: `GNUInstallDirs` on RHEL-derived manylinux images yields `lib64`. Pin `CMAKE_INSTALL_LIBDIR=lib` in the wheel build, or every rpath and helper must follow it.
- **purelib against platlib**: `$ORIGIN/../blasius/lib` assumes both packages share a directory. The `nvidia-*` wheels are purelib, which is why torch needs its glob preload.
- **Build isolation is not the run-time environment**: never bake absolute paths. Only the install rpath matters, and repair tools strip absolute rpaths anyway.
- **`RUNPATH` is not transitive**: if `libA.so` needs `libB.so`, which needs `libblasius`, `libB.so` needs its own entry.
- **Silent rpath drops**: test the repaired wheel in a fresh environment with no `LD_LIBRARY_PATH`, with `readelf -d` or `otool -l` and an import smoke test.

## Conclusion

Ship `libblasius` as a library-only, platlib, `py3-none-<platform>` wheel that installs the library, headers and CMake config under `site-packages/blasius/`. Consumer wheels list it in both `build-system.requires` and `project.dependencies` with a tight version pin, and find it at build time through scikit-build-core's prefix path or a `get_cmake_dir()`-style helper. At run time, Consumer binaries carry a relative rpath (`$ORIGIN/../blasius/lib` on Linux, `@loader_path/../blasius/lib` on macOS), and the Consumer's Python package also imports `blasius`, which loads the library by path: on glibc that satisfies a later `DT_NEEDED` by SONAME and covers layouts where the rpath doesn't resolve. Consumer wheels must exclude the library when repaired (`auditwheel repair --exclude libblasius.so.N`, `delocate-wheel --exclude libblasius`); otherwise each vendors a private, renamed copy and the process silently gets two independent instances. On the CMake side: `SOVERSION` with `NAMELINK_SKIP` (or an unversioned SONAME), `CMAKE_INSTALL_LIBDIR=lib`, and an `@rpath` install name on macOS.

## Limits

- **Read, not run:** all auditwheel, delocate and scikit-build-core behaviour above, except what the inspected wheels show. The linker-name and repair-tool runs are in [Linker name for a versioned library in a wheel](linker-name.md).
- **macOS was not run.** Whether dyld satisfies a later load by install name from an earlier `ctypes` preload was not tested here; [macOS arm64 smoke test of provider assumptions](macos-arm64-smoke.md) measured it with a standalone probe and a stand-in library on a GitHub-hosted `macos-15` runner (a virtual machine with SIP disabled), not with BLASius.
- Windows was out of scope. The documented route is `os.add_dll_directory(<package>/bin)` at import.

## Used by

- [ADR 0005: C-only ABI with a header-only C++ wrapper](../adr/0005-c-only-abi-with-header-only-cpp-wrapper.md)
- [Wheels and sdist](../WHEELS.md)
