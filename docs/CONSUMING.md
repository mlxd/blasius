# Using BLASius in your build

This page is for a project (a **Consumer**) that calls BLASius: from CMake, from meson, from
pkg-config, and from code that keeps a stock `cblas.h`.

| Your build | Read |
|---|---|
| CMake, BLASius is installed | [Consume in CMake](#consume-in-cmake) |
| CMake, BLASius is built with your project | [Build in place](#build-in-place) |
| meson, autotools or a Makefile, BLASius is installed | [Consume in meson](#consume-in-meson) |
| meson, BLASius is built with your project | [Build from source in meson](#build-from-source-in-meson) |
| Code that includes a stock `cblas.h` or `lapacke.h` | [Linking the standard names](#linking-the-standard-names) |
| A Python wheel | [Consumer wheels](WHEELS.md#consumer-wheels) |

## Consume in CMake

With BLASius [installed](BUILDING.md), or with the `blasius` wheel in your Python environment:

```cmake
find_package(BLASius 0.2 REQUIRED)
target_link_libraries(my_app PRIVATE BLASius::blasius)
```

Pass `-DCMAKE_PREFIX_PATH=<prefix>` if BLASius is not in a standard place. The version check is
`SameMinorVersion`: `0.2` takes any `0.2.x` and refuses `0.3`. The package needs CMake 3.24; with
an older one `find_package(BLASius)` reports it not found, and says why.

**Moving to a new minor version.** While BLASius is at 0.x, each minor version may change the ABI, and
the library's file name changes with it. Build your program again when you move from 0.1 to 0.2. A
patch version needs no rebuild.

**Finding the library at run time.** BLASius does not set your program's rpath. It must reach the
installed `libblasius`, and through it the `blasius/` directory beside it. For a program in
`<prefix>/bin`, set `INSTALL_RPATH` to `$ORIGIN/../lib` (`@loader_path/../lib` on macOS).

## Build in place

With the BLASius source in your tree:

```cmake
add_subdirectory(blasius)
target_link_libraries(my_app PRIVATE BLASius::blasius)
```

With FetchContent, you can take an installed BLASius (a CMake install, or the wheel's
`lib/cmake/BLASius`) when there is one, and build only when none matches:

```cmake
include(FetchContent)
FetchContent_Declare(blasius
    URL      https://example.org/blasius-0.2.0.tar.gz   # your release or mirror
    URL_HASH SHA256=<hash of that archive>
    FIND_PACKAGE_ARGS NAMES BLASius 0.2)   # find_package(BLASius 0.2) first
FetchContent_MakeAvailable(blasius)
target_link_libraries(my_app PRIVATE BLASius::blasius)
```

`NAMES BLASius` is needed because the package file is `BLASiusConfig.cmake` and the declared name
is lower case. For a reproducible build that ignores whatever is installed, set
`-DFETCHCONTENT_TRY_FIND_PACKAGE_MODE=NEVER`.

What to know:

- The build needs what [a build of BLASius](BUILDING.md) needs, and takes the same options.
- The options for working on BLASius itself are ignored, with one Warning that names any you set.
  BLASius then never looks for Python, registers a CTest or fetches Catch2.
- The OpenBLAS that BLASius builds is the FetchContent dependency `blasius_openblas`, so it never
  collides with your own `openblas`.
- **Several Consumers in one process.** Keep `libblasius` shared. On Linux the loader reuses the
  first `libblasius.so.0.N` it loaded, so two Consumers that each built BLASius share one copy, with
  the options of whichever came first. Build them from the same minor version with the same
  options. If two copies do load, BLASius logs a duplicate-instance Warning. A static `libblasius`
  gives each Consumer an instance of its own, so use it only for a single Consumer.
- **Configuration in a build tree.** BLASius ships no `blasius.toml`, and the default place normally
  holds none in a build tree. Use `BLASIUS_CONFIG`, or
  [set it in code](API_C.md#replace-the-configuration-file).
- **Other providers.** BLASius builds one provider, the Shipped baseline. To link another one
  statically, bring its archive yourself; see [STATIC_LINKING.md](STATIC_LINKING.md).

### Install a project that builds BLASius

A shared `libblasius` has to be installed beside your program, with its `<libdir>/blasius/`
Shipped baseline files and licences. So `BLASIUS_INSTALL` is on in a subproject too, and the rules
are in two components:

| Component | Holds |
|-----------|-------|
| `BLASius_Runtime` | `libblasius`, `libblasius_override`, the `<libdir>/blasius/` baseline files, the `blasius` command, the licence files; on Linux, for a top-level build, the [drop-in libraries](DROP_IN_SYSTEM.md) in `<libdir>/blasius/dropin/` |
| `BLASius_Development` | headers, `<libdir>/cmake/BLASius/` (package config, version file, targets, helper modules), the `<libdir>/pkgconfig/` files, the `compat` and `fortran` archives, the [Fortran modules](API_FORTRAN.md#the-fortran-modules)' source, the registration `.o` files, the `-lblasius` symlinks; the archive of a static `libblasius` |

```sh
cmake --install build --component BLASius_Runtime     # what a shipped application needs
cmake --install build                                 # everything, as a top-level install
```

- A parent that installs its own targets installs them by their own component, for example
  `cmake --install build --component Unspecified`, and then `--component BLASius_Runtime`.
- `-DBLASIUS_INSTALL=OFF` registers no `install()` rule at all.
- FetchContent's `EXCLUDE_FROM_ALL` drops BLASius's install rules with its targets, so leave it off
  when your project installs BLASius.

`tests/subproject/` is a working parent.

## Linking the standard names

If your source includes `<blasius/blasius.h>`, you need nothing from this section: you write
`cblas_dgemm`, and the object refers to `blasius_cblas_dgemm`. Read on if an object refers to the
unprefixed names, because it was compiled with a stock `cblas.h` or `lapacke.h`.

Link one of three opt-in libraries next to `BLASius::blasius`:

```cmake
target_link_libraries(my_lib PRIVATE BLASius::compat BLASius::blasius)
```

| Target | Gives | Use it for |
|--------|-------|------------|
| `BLASius::compat` | the standard names, hidden, settled at static link time; routed through dispatch | the default for stock-header objects. A provider *archive or library earlier on the link line* wins at zero cost and compat loses silently (a deliberate Bypass) |
| `BLASius::compat64` | the same, with the unsuffixed names taking 64-bit integers | `-DMKL_ILP64`-style objects. Cannot share a link with `compat` or `override`: CMake rejects it |
| `BLASius::override` | shared weak forwarders (LP64 names plus `_64`) | `LD_PRELOAD=<provider> ./app` or a provider earlier on the link line overrides at zero cost; without one the call goes through dispatch |

The plain Fortran names (`dgemm_`) have archives of their own: [Calling from
Fortran](API_FORTRAN.md#calling-from-fortran).

**Without another library.** Compile the code with `-include blasius/redirect.h`, which moves it
onto the prefixed names, and link `BLASius::blasius` alone. On Linux you can do the same to a
compiled object: `objcopy --redefine-syms "${BLASIUS_REDIRECT_SYMS}" in.o out.o`.

### The switches of `blasius.h`

Define them before the include. The two groups are independent:

| Switch | Effect |
|--------|--------|
| *(names: default)* | `cblas_dgemm` in source, `blasius_cblas_dgemm` in the object |
| `BLASIUS_PREFIXED` | only the `blasius_*` spellings are declared, so the header can share a translation unit with a provider's own `cblas.h` or `lapacke.h`; call `blasius_cblas_dgemm` |
| `BLASIUS_COMPAT` | the object refers to the unprefixed standard name; link the compat library (or a provider that defines it) |
| *(width: default)* | unsuffixed names take 32-bit integers (LP64) |
| `BLASIUS_ILP64` | unsuffixed names take 64-bit integers: `cblas_dgemm` binds to `blasius_cblas_dgemm_64` |

Without `BLASIUS_PREFIXED`, do **not** include `blasius.h` together with a provider's own
`cblas.h` or `lapacke.h` in one translation unit: both declare the same names, and the compiler
rejects the second declaration. [ARCHITECTURE.md §3](ARCHITECTURE.md#3-exports-and-binding) explains why the names are
prefixed.

### The check for missing libraries

A shared library that refers to standard names, but links none of the libraries above, links
without error. At run time it breaks, or its calls go to some other BLAS. `blasius_check_names`
finds that after the link and fails the build. It is attached to every shared and module library
that links `BLASius::blasius`. Opt out with `-DBLASIUS_CHECK_NAMES=OFF`, or per target with
`set_property(TARGET t PROPERTY BLASIUS_CHECK_NAMES OFF)`.

## Consume in meson

An installed BLASius carries pkg-config files in `<libdir>/pkgconfig/`, one per target. meson
finds them with `dependency()`; autotools and plain Makefiles use the same files.

```meson
# PKG_CONFIG_PATH=<prefix>/lib/pkgconfig meson setup build
blasius_dep = dependency('blasius', version: ['>=0.2', '<0.3'])
executable('my_app', 'main.c',
           dependencies: blasius_dep,
           install: true,
           install_rpath: '$ORIGIN/../lib')   # macOS: '@loader_path/../lib'
```

`version: ['>=0.2', '<0.3']` is the same check as the CMake package's. The rpath follows [the same
rule](#consume-in-cmake) as for CMake; meson does not translate `$ORIGIN` for macOS. A program run
from the build directory, or installed somewhere else, can take the absolute directory from the
file: `build_rpath: blasius_dep.get_variable(pkgconfig: 'libdir')`.

| pkg-config name | CMake target | Gives |
|---|---|---|
| `blasius` | `BLASius::blasius` | `-I<includedir> -L<libdir> -lblasius` |
| `blasius-compat` | `BLASius::compat` | `-lblasius_compat`, then `blasius` through `Requires` |
| `blasius-compat64` | `BLASius::compat64` | `-lblasius_compat64`, then `blasius` |
| `blasius-override` | `BLASius::override` | `-lblasius_override`, then `blasius`; shared `libblasius` only |
| `blasius-fortran`, `blasius-fortran64` | `BLASius::fortran`, `BLASius::fortran64` | the archive, then `blasius` |

The files are relocatable: they find the prefix from their own place, so a moved or
`DESTDIR`-staged prefix works.

**Without meson.**

```sh
export PKG_CONFIG_PATH=<prefix>/lib/pkgconfig
cc main.c $(pkg-config --cflags --libs blasius) -Wl,-rpath,"$(pkg-config --variable=libdir blasius)" -o my_app
```

In autotools, `PKG_CHECK_MODULES([BLASIUS], [blasius >= 0.2 blasius < 0.3])`.

**Static libblasius.** For a `BLASIUS_SHARED=OFF` install, ask for the static link with
`dependency('blasius', static: true)`, `meson setup -Dprefer_static=true` or
`pkg-config --static`. That adds what the archive needs on the final link: the C++ runtime, the
libraries of the embedded Shipped baseline, and `--exclude-libs`, so that a shared object which
links the archive exports none of it.

### What only the CMake package has

pkg-config carries flags only. In meson, do these by hand:

| CMake package | Manual equivalent |
|---|---|
| [`blasius_check_names`](#the-check-for-missing-libraries) fails the build for a standard name that nothing serves | Link the shared library with `-Wl,-z,defs`, which rejects any unresolved name (not usable for CPython extension modules). Or check after the build that `nm -D --undefined-only libfoo.so` lists no `cblas_` or `LAPACKE_` name (a library that links `blasius-override` may) |
| CMake rejects a target that links `compat64` with `compat` or `override` | Depend on one standard-name library per link. The first definition on the link line wins without a message |
| `blasius_add_adapter_pin_library(<target> [STATIC])` builds a [pin library](API_C.md#more-slots-pin-libraries) | Build it with a small CMake project: `find_package(BLASius)`, then `blasius_add_adapter_pin_library(pins)`. Compiling `pin_library.cpp` by hand is not enough: the function compiles in the version and the hash that libblasius checks |
| `BLASius::static_<preset>_<width>` carries the registration object to every final link | Put it on the final link line yourself, with the provider archive whole: `link_args: [blasius_dep.get_variable(pkgconfig: 'libdir') / 'blasius_static_openblas_lp64.o', '-Wl,--whole-archive', '/opt/openblas/lib/libopenblas.a', '-Wl,--no-whole-archive']`. A meson `static_library` does not carry the object on to the program |
| `BLASIUS_REDIRECT_SYMS`, the `objcopy --redefine-syms` map | `blasius_dep.get_variable(pkgconfig: 'redirect_syms')` |
| `blasius_add_fortran_modules(<target> [ILP64])` compiles the Fortran modules | Compile `blasius_config.f90`, then `blasius.f90`, from the directory `get_variable(pkgconfig: 'fortrandir')` with the program ([The Fortran modules](API_FORTRAN.md#the-fortran-modules)) |
| `blasius_wheel_rpath` for Consumer wheels | Set the extension's `install_rpath` to the `blasius` wheel's lib directory relative to it ([WHEELS.md](WHEELS.md#with-meson-python)) |

## Build from source in meson

A meson project can build BLASius as a subproject. The root `meson.build` of BLASius only drives
its CMake build, so you need CMake too. Add a wrap file, and ask for the dependency with a
fallback:

```ini
# subprojects/blasius.wrap
[wrap-git]
url = https://github.com/mlxd/blasius.git
revision = v0.2.0
depth = 1

[provide]
dependency_names = blasius, blasius-compat, blasius-compat64, blasius-override, blasius-fortran, blasius-fortran64
```

```meson
blasius_dep = dependency('blasius', version: ['>=0.2', '<0.3'],
                         fallback: ['blasius', 'blasius_dep'])
executable('my_app', 'main.c',
           dependencies: blasius_dep,
           build_rpath: blasius_dep.get_variable(pkgconfig: 'libdir', internal: 'libdir'),
           install: true,
           install_rpath: '$ORIGIN/../' + get_option('libdir'))   # macOS: '@loader_path/../'
```

An installed BLASius that pkg-config finds wins, and then the subproject never runs. With
`[provide]`, `dependency('blasius')` falls back without the `fallback:` argument. The subproject
gives one dependency per pkg-config name, spelled `blasius_compat_dep`; one that this build does
not have is a not-found dependency. Each has the variable `libdir`.

| Step | What runs |
|---|---|
| `meson setup` | `cmake -S <blasius> -B <builddir>/subprojects/blasius/cmake`, with the generator Ninja when meson finds `ninja` |
| `meson compile` | `cmake --build … --target install` into a stage under the same directory, on every build; CMake decides what is out of date |
| `meson install` | `cmake --install … --component BLASius_Runtime --prefix <meson prefix>`; `DESTDIR` is honoured. No headers or `.pc` files |

Only these meson settings reach CMake:

| meson | CMake |
|---|---|
| `buildtype` (`debug`, `debugoptimized`, `release`, `minsize`) | `CMAKE_BUILD_TYPE` (`Debug`, `RelWithDebInfo`, `Release`, `MinSizeRel`); `plain` and `custom` give `None`, which adds no flags |
| `default_library` | `BLASIUS_SHARED`: `OFF` for `static`, otherwise `ON` |
| `libdir` | `CMAKE_INSTALL_LIBDIR`, so `meson install` puts the runtime where the Consumer's `install_rpath` points |
| `blasius:cmake_args` | appended to the CMake configure, one argument per array item |

Give every other [CMake option](BUILDING.md#cmake-options) through `blasius:cmake_args`. For an
[offline build](BUILDING.md#building-offline), or one with a prebuilt Shipped baseline, with full
paths:

```sh
meson setup build -Dblasius:cmake_args=-DBLASIUS_LAPACK_SRC=/src/lapack.tar.gz,-DBLASIUS_OPENBLAS_SRC=/src/openblas.tar.gz
meson setup build -Dblasius:cmake_args=-DBLASIUS_BASELINE_DIR=<prefix>/lib/blasius,-DBLASIUS_COMMAND=OFF
```

- A parent can set the same in `dependency(..., default_options: ['cmake_args=...'])`.
- A changed `cmake_args` reconfigures CMake on the next build. CMake keeps its cache, so an argument
  you remove keeps its last value until you delete the `cmake/` directory.
- CMake reads `CC`, `CXX`, `CFLAGS`, `CXXFLAGS` and `LDFLAGS` from the environment of the first
  `meson setup`, as meson does. `CMAKE_BUILD_PARALLEL_LEVEL` sets the parallel jobs.
