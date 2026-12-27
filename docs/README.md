# BLASius documentation

New here? The [README](../README.md) says what BLASius is and which platforms it runs on, and
[USAGE.md](USAGE.md) takes you from a clone to a first call. The terms with a capital letter, such
as Provider, Slot and Swap, are in the [glossary](../GLOSSARY.md).

## Use BLASius

| Page | Contents |
|----------|----------|
| [USAGE.md](USAGE.md) | Start here: build, link, make a first call, choose a provider |
| [Tutorials and Demos](tutorials/index.md) | One problem solved from start to finish, with a page for each language or package |
| [BUILDING.md](BUILDING.md) | The Fortran compiler, offline builds, CMake options and targets, how the Shipped baseline is delivered |
| [CONSUMING.md](CONSUMING.md) | Using BLASius from CMake, meson and pkg-config, and linking the standard names |
| [CONFIGURATION.md](CONFIGURATION.md) | Choosing a provider: resolution order, environment variables, configuration file, `LD_PRELOAD`, thread control |
| [FAILURES.md](FAILURES.md) | What happens when a provider or routine is missing, `info` values, known limitations |

## Look up an interface

| Page | Contents |
|----------|----------|
| [API_C.md](API_C.md) | C: configuration, lookups, coverage, Bypass reports, log sink |
| [API_CXX.md](API_CXX.md) | The header-only C++20 wrapper |
| [API_PYTHON.md](API_PYTHON.md) | The `blasius` Python package |
| [API_FORTRAN.md](API_FORTRAN.md) | The Fortran names and modules |
| [SPARSE.md](SPARSE.md) | The sparse operations, in C and C++ |

## Follow a guide

| Page | Contents |
|----------|----------|
| [DROP_IN.md](DROP_IN.md) | Serving the NumPy and SciPy wheels from PyPI through BLASius, with one import and no rebuild |
| [DROP_IN_SYSTEM.md](DROP_IN_SYSTEM.md) | Serving programs that use the system's `libblas.so.3`, such as Octave, and Julia, with no rebuild |
| [ADOPTING.md](ADOPTING.md) | Moving a package that calls BLAS/LAPACK onto BLASius, and what differs on macOS |
| [PROVIDERS.md](PROVIDERS.md) | The providers of each platform, how BLASius finds them, the Default and Best-available searches, adding a provider |
| [STATIC_LINKING.md](STATIC_LINKING.md) | Registering a provider linked into the Consumer |
| [LICENSING.md](LICENSING.md) | Licences of what BLASius ships, the notices that go with each binary, the gfortran opt-in, and the SPDX/REUSE tagging rules |

## Understand the design

| Page | Contents |
|----------|----------|
| [ARCHITECTURE.md](ARCHITECTURE.md) | What BLASius exports, how a call reaches a provider, the generated API surface, the run-time components |
| [GPU_SPARSE.md](GPU_SPARSE.md) | Why sparse (implemented) and GPU (a design only) need surfaces apart from the dense dispatch |
| [adr/](adr.md) | Architecture decision records: each hard-to-reverse decision, its reasons and the options rejected |
| [findings/](findings.md) | The experiments and studies behind the design: method, results, conclusion and limits |
| [ROADMAP.md](ROADMAP.md) | Planned work outside the current release |

## Contribute

| Page | Contents |
|----------|----------|
| [DEVELOPMENT.md](DEVELOPMENT.md) | Presets, the Shipped baseline build, lint, tests, documentation comments, and how the generated files are made |
| [internals/](internals/index.md) | The sources under `src/`, one page per component |
| [WHEELS.md](WHEELS.md) | The `blasius` wheels and sdist: how they are built and checked, and how a Consumer wheel links them |
| [RELEASING.md](RELEASING.md) | Switching on the GitHub workflows, and publishing a release to PyPI |
| [CONSUMER_STANDINS.md](CONSUMER_STANDINS.md) | The two test Consumers, `linked` and `loaded`, and what they check |
| [ALLOCATOR_TESTING.md](ALLOCATOR_TESTING.md) | Running the tests under tcmalloc, mimalloc, jemalloc and the test allocator |

These pages, with the C, C++ and Python API reference and the example sources, build as a static
site: `cmake --build build --target blasius_docs`, or on Read the Docs
([DEVELOPMENT.md](DEVELOPMENT.md#documentation)).
