<!-- SPDX-License-Identifier: Apache-2.0 -->
# Development guide

This page is for people who change BLASius itself: how to build it, run its tests, and keep the
generated files, the lint checks and the documentation in step. To use BLASius in a program, start
with [USAGE.md](USAGE.md) instead.

Every check is a CMake **workflow preset** that runs on your own machine. New here? Read
[Build and run the tests](#build-and-run-the-tests), then come back for the part you change.

| You want to | Read |
|---|---|
| Build and test for the first time | [Build and run the tests](#build-and-run-the-tests) |
| Test with another compiler, a sanitizer or everything | [Presets](#presets) |
| Pass the format, clang-tidy and generated-file checks | [Lint](#lint) |
| Add or run a Python test | [Python tests](#python-tests) |
| Build the site, write an example or a documentation comment | [Documentation](#documentation) |
| Change a generated file, the C API or the C++ standard | [Generated files](#generated-files), [The public C headers](#the-public-c-headers), [Language standard](#language-standard), [Build configuration in C++](#build-configuration-in-c) |
| Work on the Adapters, the Fortran names or the Fortran modules | [Fortran Adapters](#fortran-adapters) |
| Work on the Python package or the `-lblasius` shims | [Python package](#python-package), [Linker-name shims](#linker-name-shims), [WHEELS.md](WHEELS.md) |
| Work on the Shipped baseline (OpenBLAS and LAPACK) | [Build flags](#shipped-baseline-build-flags), [LAPACK flavour and Fortran compiler](#lapack-flavour-and-fortran-compiler), [LAPACK test suite gate](#lapack-test-suite-gate), [Embedded](#embedded-shipped-baseline), [Building a Flang toolchain](#building-a-flang-toolchain) |
| Test with vendor libraries, or with no test skipped | [Running every test](#running-every-test), [Coexistence tests](#coexistence-tests) |
| Test in a container, for aarch64, on macOS or with the oldest CMake | [Tests in containers](#tests-in-containers), [aarch64](#aarch64), [macOS](#macos), [The oldest supported CMake](#the-oldest-supported-cmake) |

## Build and run the tests

On Linux you need:

- CMake 3.25 or newer for the presets (3.24 is enough to build without them), and Ninja;
- gcc and g++; the `clang`, sanitizer and `lint` presets need clang;
- LLVM Flang 20 or newer, because the Shipped baseline's LAPACK is Fortran there
  ([BUILDING.md](BUILDING.md) has the packages);
- a network connection for the first configure, which downloads OpenBLAS, Reference-LAPACK and Catch2.

On a Mac, see [macOS](#macos).

Set up the Python tools once, then configure, build and run the default tests with one command:

```sh
/usr/bin/python3 tools/ci/bootstrap.py            # the tooling venv, ./.venv (Python 3.13 or newer)
taskset -c 0-7 cmake --workflow --preset default
```

The first build compiles OpenBLAS once per integer width, which is most of the time it takes. If
several build directories are to share one Shipped baseline, build it into the cache
(`~/.cache/blasius/baseline`) and give each preset its path once:

```sh
cmake --preset default -DBLASIUS_BASELINE_DIR="$(python3 tools/ci/baseline.py | tail -1)"
taskset -c 0-7 cmake --workflow --preset default
```

After that, build and test only what you work on:

```sh
taskset -c 0-7 cmake --build --preset default
ctest --preset default -N                                   # list the default tests
ctest --preset default -R '<part of a test name>'
ctest --test-dir build/default --print-labels
ctest --test-dir build/default -L capi --output-on-failure  # one label
taskset -c 0-7 ctest --test-dir build/default -j8 -LE 'lint|slow|python|package'
```

The last line leaves out the `package` tests, many of which build a second BLASius.

- **Physical cores only.** Never use the SMT thread count. The examples here pin to
  `taskset -c 0-7`, the eight physical cores of the machine they were written on.
- **A skipped test** names the library or tool it lacks. That is fine for daily work;
  [Running every test](#running-every-test) says how to supply them.
- **Without Flang,** configure fails and names the two ways out. Nothing falls back by itself.
  `-DBLASIUS_FORTRAN_COMPILER=gfortran` works for a build from source, but not for the manylinux
  wheels, whose `libgfortran` pulls in `libquadmath`. `-DBLASIUS_LAPACK_FLAVOUR=C` needs no Fortran
  compiler.
- **In a git worktree** the Python tests find the main checkout's `.venv` by themselves. The `lint`
  preset and the `python` label do not: set `BLASIUS_VENV=<checkout>/.venv` in the environment before
  the first configure.

## Presets

| Preset | Compiler | What it does |
|---|---|---|
| `default` | gcc | configure, build, run the tests |
| `clang` | clang | the same, with `-Wdocumentation` |
| `tsan` | clang | the same with `-fsanitize=thread` |
| `asan` | clang | the same with `-fsanitize=address,undefined`, without `vptr`: older Clang (18) counts it as part of `undefined`, newer Clang does not, and C programs do not link with it |
| `lint` | clang | build as C++20, then run the `lint` tests ([Lint](#lint)) |
| `python` | gcc | build the `blasius` wheel and run the `python` tests ([Python package](#python-package)) |
| `full` | gcc | `default`, then the `slow` and the `python` tests |
| `lapack` | gcc | the [LAPACK test suite gate](#lapack-test-suite-gate) for the Shipped baseline |
| `wheels` | gcc | build and check the wheels and the sdist in docker ([WHEELS.md](WHEELS.md)) |
| `openmp`, `serial` | gcc | the default tests on another [threading variant](#shipped-baseline-build-flags) of the Shipped baseline |
| `openmp-clang`, `serial-tsan` | clang | the same, with clang |

Run any of them with `cmake --workflow --preset <name>`.

- Each configure preset builds in `build/<preset>/`. Builds and tests use 8 jobs.
- `python` and `full` are workflow presets only: they use the `default` configure preset and its
  build directory. `ctest --preset slow` runs the `slow` tests alone there.
- The gcc presets build `Release`, the default for users too. `clang`, `lint` and `openmp-clang`
  build `Debug`, which keeps the wrapper's assertions, and the sanitizer presets build
  `RelWithDebInfo`.
- The default tests leave out the labels `lint`, `slow` and `python`.
- Put machine-specific settings in `CMakeUserPresets.json`, which git ignores.

## Lint

`cmake --workflow --preset lint` checks format, clang-tidy, generated files and licences. The tools
come from the tooling venv, which one script creates or updates. The script needs only the standard
library, but the documentation toolchain it installs needs Python 3.13 or newer:

```sh
/usr/bin/python3 tools/ci/bootstrap.py            # creates/updates ./.venv
/usr/bin/python3 tools/ci/bootstrap.py --venv X   # elsewhere; then -DBLASIUS_VENV=X
                                                  # or export BLASIUS_VENV=X
```

Pins live in `tools/ci/requirements-dev.txt`: `clang-format`, `clang-tidy` and
`reuse` for lint, `libclang` for the C header generator, `pytest` for the Python
tests, the wheel and sdist tooling, and the documentation toolchain.

`cmake --workflow --preset lint` runs nine CTest tests (label `lint`):

- `lint.format`: a hard gate. `tools/ci/run_clang_format.py` checks that the
  venv clang-format is the pinned version, then runs it with
  `--dry-run --Werror` over the tracked C/C++ files (`.c .cc .cpp .cxx .h .hh
  .hpp`) under `src/`, `include/`, `tests/`, `python/`, `examples/` and
  `presets/`. `.clang-format-ignore` leaves out `ext/` and
  committed generator output (the `generated/` directories), which keeps the
  generator's bytes and is checked by `lint.codegen`.
- `lint.clang-tidy`: a hard gate. The pinned clang-tidy over `src/`,
  `include/` and the build's `generated/` from the compile database; every
  finding is an error, and so is a `NOLINT` there without a check and a reason.
  clang-tidy reaches a header only through a translation unit that includes it, so
  `src/lint/public_headers.c` and `src/lint/public_headers.cpp` (built only
  with `BLASIUS_ENABLE_LINT`, linked into nothing) include every public header
  as a Consumer would, and the gate fails when a header under
  `include/blasius/` is missing from both: add a new public header there.
  Third-party code (`_deps`,
  `ext`) and the prototype walker copied verbatim as the isolation tests'
  oracle (`src/isolation/tests/prototype/`) are excluded; clang-tidy is never
  set through `CMAKE_CXX_CLANG_TIDY`. The `lint` preset builds as C++20, the
  lowest standard BLASius supports, so no fix proposes a C++23-only feature
  (`std::println`, `#elifdef`). See [clang-tidy](#clang-tidy) below.
  A file whose clang-tidy was killed, as when memory runs out, fails. It runs
  `CMAKE_BUILD_PARALLEL_LEVEL` jobs, else 8, and a job can take 1.5 GB.
- `lint.clang-tidy-runner`: which outcomes of clang-tidy `run_clang_tidy.py`
  counts as clean.
- `lint.clang-tidy-config`: `clang-tidy --verify-config` on `.clang-tidy`.
  Any output line with a warning (a check glob that matches nothing, an
  unknown check or option) fails it.
- `lint.codegen`: regenerates every committed generator output that
  `tools/ci/check_codegen.py` lists twice with `/usr/bin/python3` and
  fails on any diff or non-determinism.
- `lint.codegen-untouched`: checks that `lint.codegen` compares in a scratch
  copy, so a failing run leaves the working tree as it was.
- `lint.reuse`: a hard gate. `reuse lint`: every file states its licence and
  copyright. The other presets run the same check as `licensing.reuse`.
- `lint.private-refs`: a hard gate. `tools/ci/check_private_refs.py`: no
  tracked file cites a bare issue number; it states the fact or the reason itself.
- `lint.private-refs-matcher`: unit tests of that script's match rules.

A build with `-DBLASIUS_REGENERATE=ON` adds two for the provider presets, `presets.regen.determinism` and
`presets.regen.fixtures`. The other presets leave out every `lint` test.

### clang-tidy

`.clang-tidy` targets the pinned clang-tidy 23.1. The check families:

- `clang-diagnostic-*` and `clang-analyzer-*`.
- `bugprone-*`, less `bugprone-easily-swappable-parameters` (BLAS and LAPACK
  signatures are runs of same-typed parameters by design) and
  `bugprone-throwing-static-initialization` (Catch2's `TEST_CASE` registrars
  are static objects, so nearly every finding was one).
- `concurrency-mt-unsafe`. BLASius reads configuration only through
  `config::secure_env`, which is `secure_getenv` on Linux; the process
  environment is not written by BLASius once the resolver has read it, so the
  read is safe. The few deliberate exceptions (the instance marker in
  `instance_guard.cpp`, tests that set the environment before the library
  reads it) carry a `NOLINT` with that reason.
- `cppcoreguidelines-avoid-goto`, `-pro-type-member-init`, `-pro-type-vararg`,
  `-slicing` and `-special-member-functions`.
- `llvm-namespace-comment` and `misc-use-internal-linkage`.
  `misc-const-correctness` and `misc-include-cleaner` stay off.
- `modernize-*`, less `use-trailing-return-type` and `avoid-c-arrays`.
- `openmp-*`, `performance-*` and `portability-*`.
- `readability-*`, less `magic-numbers` and `identifier-length`.

`CheckOptions` holds only options for enabled checks that differ from the
clang-tidy 23 defaults: a higher cognitive-complexity threshold,
`bugprone-signed-bitwise` ignoring positive literals (`h << 4`), and
`readability-trailing-comma` leaving single-line lists alone (23.1.4's fix
deletes the comma after an empty `T{}` argument).

A deliberate exception names its check and gives the reason on the same line:
`// NOLINT(<check>): <reason>` or `// NOLINTNEXTLINE(<check>): <reason>`
(`/* ... */` in C headers). Never a bare `NOLINT`, and never a
`NOLINTBEGIN`/`NOLINTEND` block without a reason; `lint.clang-tidy` checks
this. `.clang-format` lists `NOLINT` in `CommentPragmas`, so a long reason is
never reflowed onto a second line; when the code before it wraps, move it to a
`NOLINTNEXTLINE` above the statement. The public C headers
(`include/blasius/*.h`) stay C99, so C++-only fixes there (`using` for
`typedef`, `()` for `(void)`) are exceptions of this kind.

### Formatting

`.clang-format` targets the pinned clang-format 23.1. Use the venv binary
(`.venv/bin/clang-format`), not a system one: another version formats
differently and `lint.format` rejects it. Format what you change before
committing:

```sh
.venv/bin/clang-format -i src/mgr/foo.cpp      # whole files
git clang-format --binary .venv/bin/clang-format  # only the lines you changed (staged)
# the whole tree, as lint.format sees it:
/usr/bin/python3 tools/ci/run_clang_format.py --clang-format .venv/bin/clang-format --fix
```

Both `clang-format` and `git clang-format` honour `.clang-format-ignore`.

Includes are regrouped and sorted: system and third-party `<...>`, then
`<blasius/...>`, then local `"..."`, with the main header first. Any run of
`#include` lines separated only by blank lines is sorted as one block, so an
X-macro or generated `.inc` include, which depends on what precedes it, needs
a comment line directly above it to keep it out of that block (see
`src/compat/override.c`).

## Python tests

Every Python test is a pytest module, pinned in `tools/ci/requirements-dev.txt`
and installed into `.venv` by `tools/ci/bootstrap.py`. CTest stays the entry
point: each CTest test runs pytest on one file or node id, so `ctest -L
<label>` selects Python tests like any other.
`cmake/Pytest.cmake` builds the command line, `<python> -I -B -m pytest`, and
`pyproject.toml` adds `-p no:cacheprovider` and `-rfEs`: no `.pytest_cache` and
no `__pycache__` land in the tree, and every skip reason is printed, which is
how a test whose reason starts `BLASIUS_SKIP` reports Skipped in CTest. A
command-line option of a test (`--src`, `--work`, `--cc`, ...) is a pytest
option, declared in the `conftest.py` beside it; `--ref-lapack`, which tests in
several directories take, is in the one at the root.

The interpreter is the tooling venv's, found without a flag: `<BLASIUS_VENV>/bin/python`
(`<source>/.venv` unless given), else, in a git worktree, the main checkout's
`.venv`; `-DBLASIUS_PYTEST_PYTHON=<python>` overrides both. So every preset
finds it with no extra configure option. The `python`
label's wheel tests still need `BLASIUS_VENV` itself, so the sanitizer presets,
which leave it unset on purpose (an unsanitized interpreter can't load a
sanitized libblasius), keep leaving them out. Without pytest the tests report
Skipped.

```sh
# The unit tests that need no build (tools/ci, src/cblas_adapter):
.venv/bin/python -B -m pytest
# One file or test, with the options its CTest passes (ctest -V -R <name> shows them):
.venv/bin/python -B -m pytest tests/header/check_public_enums.py --src .
.venv/bin/python -B -m pytest "tests/python/wheel_check.py::test_bindings[swap]" --work build/default/tests/python/work ...
```

`python.sparse_scipy` compares the sparse products, sums and BSR with SciPy's, on
the default provider. It uses the NumPy and SciPy that `python.dropin_install`
fetches, and reports Skipped without them (offline). To check a vendor's library,
run it from any environment that has pytest, NumPy and SciPy, or pass
`--packages <build>/tests/python/work/dropin/packages`:

```sh
<venv>/bin/python -B -m pytest tests/sparse/check_scipy.py --library build/default/libblasius.so
BLASIUS_SPARSE_LP64_PROVIDER=<path>/libmkl_rt.so.3 BLASIUS_SPARSE_ILP64_PROVIDER=<path>/libmkl_rt.so.3 \
    <venv>/bin/python -B -m pytest tests/sparse/check_scipy.py --library build/default/libblasius.so --provider mkl
```

The tests of the `python` label that run inside an installed wheel
(`bindings_check.py`, `threadpoolctl_check.py`, `doctest_check.py`) run in that
wheel's venv, where `python.wheel_build` and `python.free_threaded` install the
pinned pytest, one test per process; cibuildwheel's smoke test
(`tests/wheels/smoke.py`) gets the same pin through `CIBW_TEST_REQUIRES`. Those
venvs install it offline (`pip install --no-index --find-links`) from a
wheelhouse that `tools/ci/bootstrap.py` fetches once per build directory
(`<build>/tests/python/work/pytest-wheels`, `<build>/tests/wheels/work/pytest-wheels`).

## Documentation

The documentation site is built with Sphinx from the Markdown in `docs/` (via
MyST), plus the README, the glossary and the example sources. It has three
generated references:

- **API reference** (`docs/api/`): the public headers. Doxygen parses them into
  XML with `docs/Doxyfile`, and Breathe renders it (Breathe project `blasius`).
- **Internals** (`docs/internals/`): the first-party sources under `src/`,
  private and file-local symbols included, one page per component with a short
  overview. Doxygen reads them with `docs/Doxyfile-internals` (Breathe project
  `blasius-internals`). Generated tables, tests and `ext/` are left out. A new
  source file goes in a `doxygenfile` section on its component's page. Two files
  that Breathe can't read are linked there instead: `dropin.c` and `pin_library.cpp`.
- **Python API** (`docs/api/python.md`): `sphinx-autoapi` over
  `python/blasius/`. It parses the package statically, reading the compiled
  extension `blasius._blasius` from its committed typing stub
  `python/blasius/_blasius.pyi`, so a docs build needs no compiler and imports
  nothing. `docs.build` fails when a name in `blasius.__all__` isn't on the page.

Configuration lives in `docs/conf.py` and the pinned toolchain in
`docs/requirements.txt`. `tools/ci/bootstrap.py` installs it into `.venv`;
Doxygen comes from the system package manager and must be 1.14 or newer. Where it is older
(Ubuntu 24.04), `python3 tools/ci/get_doxygen.py <folder on PATH>` fetches a pinned release.

The docs toolchain is a build-environment tool, never linked, bundled or
shipped, so the permissive-only rule for what BLASius ships
([LICENSING.md](LICENSING.md)) doesn't cover it: `sphinx-autoapi`'s parser
`astroid` is LGPL-2.1-or-later. Keep docs-only packages in
`docs/requirements.txt`, out of the wheel's and sdist's dependencies.

```sh
cmake --build build/default --target blasius_docs
# -> build/default/docs/html/index.html, and build/default/docs/blasius-docs-<version>.tar.gz
```

The tarball holds one directory, `blasius-docs-<version>/`: the site, ready to
serve as static files from any path. Every link in it is relative, and the build
fails on a root-relative one (`href="/..."`). To look at it as a host would:

```sh
mkdir -p /tmp/site && tar -xzf build/default/docs/blasius-docs-*.tar.gz -C /tmp/site
python3 -m http.server -d /tmp/site 8000   # http://localhost:8000/blasius-docs-<version>/
```

The `docs.build` CTest test (label `docs`) builds the site with warnings as
errors. It reports Skipped when `sphinx-build` or Doxygen 1.14 or newer is missing.

The same configuration builds on Read the Docs through `.readthedocs.yaml`,
with no CMake configure and no compiler. Links from the Markdown to repository
files outside `docs/` (sources, `LICENSE`, `presets/`) point to the file on
GitHub. Links to `README.md`, `GLOSSARY.md` and `examples/README.md` point to
their pages on the site. To give a new file its own page, add it to `_PAGE_FOR`
in `docs/conf.py`.

Breathe can't parse everything Doxygen gives it. `docs/conf.py` corrects
function-pointer declarations in the XML, and names each anonymous namespace
`@<file>` (shown as "[anonymous]"). Names ending in `_` and
`blasius::wrapper_detail` are internal, and `EXCLUDE_SYMBOLS` leaves them out of
the API reference. In `blasius.hpp`, a `BLASIUS_DOXYGEN` guard hides the inline
`expected` namespace, so the reference shows `blasius::name`. The Internals
pages hide initializers (`MAX_INITIALIZER_LINES = 0`): many are X-macro
expansions the Sphinx C++ parser can't read.

### The Python stub

`python/blasius/_blasius.pyi` is nanobind's `stubgen` output for the built
extension, under a fixed header, with `python/stubgen-patterns.txt` applied.
The wheel ships it beside the extension with the `py.typed` marker. Change a
docstring or signature in `python/src/module.cpp`, then regenerate the stub
from the wheel the `python.wheel_build` test installs:

```sh
ctest --test-dir build/default -R '^python\.wheel_build$'
.venv/bin/python tools/gen_python_stub.py --python build/default/tests/python/work/venv/bin/python
```

`python.stub` (label `python`) fails, with a diff, when the committed stub and
the extension differ; `python.stub.planted` checks that it rejects a hand edit.

### Examples that run

Every Python example runs, under doctest, against the installed wheel and the
Shipped baseline it bundles: the docstrings of `blasius`, `blasius._errors` and
the extension, and the Python blocks of the site's Markdown pages (`docs/`,
`README.md`, `GLOSSARY.md` and `examples/README.md`). `python.doctest` (labels `docs` and
`python`; `tests/python/doctest_check.py`) runs each module and page in a
process of its own, since configuration is process-wide.

- Write a Markdown Python example as a `pycon` block, with `>>>` prompts and
  the output. A `python` block fails the check, so nothing escapes it. The
  blocks of one page run in order and share their names.
- An example that can't run here, such as one that needs Accelerate on Linux,
  keeps its place: mark it `# doctest: +SKIP`, with a `>>> # skip: <reason>`
  line right before it. A `+SKIP` without one fails the check.

```pycon
>>> # skip: Accelerate exists only on macOS.
>>> blasius.get_slot_info(blasius.dense_lp64).provider_name  # doctest: +SKIP
'accelerate'
```

`python.doctest.planted` checks that a wrong output and a reasonless `+SKIP`
fail. The C and C++ examples under `examples/` are built and run by CTest and
`examples/run_examples.sh`; `docs.examples_covered` (label `docs`) fails when a
file under `examples/` isn't shown on a docs page by a `literalinclude` (or, for
Markdown, an `include`), and `docs.examples_covered.planted` checks that.

### Documentation comments

Every first-party C and C++ file uses one style: Doxygen with Javadoc-style
blocks. Third-party files (the ones `REUSE.toml` annotates with someone else's
copyright) keep their bytes.

- **File header**, right after the SPDX line: `@file`, a one-sentence
  `@brief`, then what the file is for, where it sits in the dispatch path, and
  which ADRs or glossary terms a reader needs first.
- **Every class, struct, enum, function, method, macro and alias** gets a
  `/** ... */` block before its declaration: `@brief`, a body, then `@param`
  (with `[in]`, `[out]` or `[in,out]` on pointers), `@tparam`, `@return` or
  `@retval`, `@throws`, `@pre`/`@post`, `@note`, `@warning` and `@see` as they
  apply.
- **Members and enumerators** documented on their own line use `/**< ... */`.
- **No `///`, `//!`, `/*!` or `\brief`.** Commands are spelled with `@`.
  Plain `//` comments inside function bodies stay `//`: they are
  implementation notes, not API documentation.
- **No `@author`, `@version`, `@date` or `@copyright`.** Copyright lives in
  `REUSE.toml`, authorship in git history.
- **Document a declaration once**, on the declaration in the header. A `.cpp`
  definition gets a block only when it is file-local (`static` or in an
  anonymous namespace), or with `@details` to add implementation detail.
- **Tests and fixtures:** a file header saying what is under test and why,
  and blocks on shared helpers and fixtures. A `TEST_CASE` needs none; its
  name says what it checks.
- **Generated files** get their comments from their generator
  (`tools/gen_*.py`); edit the generator and regenerate with `/usr/bin/python3`.

Write each block for a reader who is new to BLASius and to the BLAS/LAPACK
dispatch problem. Answer, in this order and as briefly as the subject allows:

1. **What** it is or does, in one `@brief` sentence.
2. **Why** it exists: the problem it solves, or the decision behind it. Link
   the ADR (`docs/adr/`) rather than restating it.
3. **How** it works, where the signature doesn't make it obvious: why a table
   pointer is read once, why a Swap prepares before it publishes.
4. **Contract:** ownership and lifetime of pointers and buffers; thread safety
   and what may race; status or exception behaviour; ABI notes on public
   headers (width, symbol prefix, C linkage).
5. **Usage:** an `@code` example on public API and on the main internal entry
   points.

Use the terms exactly as [GLOSSARY.md](../GLOSSARY.md) defines them
(Provider, Slot, Swap, Gap, Adapter, Consumer, ...; "Backend" is hardware
only). Don't narrate the code line by line, and don't pad a block the name
already says in full: a trivial getter gets just `@brief`.

A worked example:

```cpp
/**
 * @brief Publish a prepared table as the Slot's Active provider (a Swap).
 *
 * A Swap replaces the provider while other threads may be mid-call, so it
 * never edits the table they read: it prepares a complete new table first and
 * only then publishes it with one atomic store (ADR 0009). A call already in
 * flight finishes on the old provider.
 *
 * @param slot  The Slot to change; one width of one Surface.
 * @param[in] next The prepared table; ownership passes to the Slot, which
 *              keeps every table it ever published alive until exit.
 * @return ::BLASIUS_STATUS_OK, or why the Swap was refused, with the old
 *         provider still serving.
 * @note Thread-safe: concurrent Swaps on one Slot are serialised.
 */
blasius_status publish(Slot slot, std::unique_ptr<const Table> next);
```

Three checks keep the style, all local:

- `docs.style` (CTest, label `docs`; `tools/ci/check_doc_style.py`) fails on a
  `///`, `//!` or `/*!` comment, a backslash command, an old `@author`-style
  tag, or a file with no `@file` block after its SPDX line. It checks every
  first-party C/C++ file (its `ALLOW_LIST` is empty). `docs.style.planted`
  checks that it rejects a planted `///` line.
- `docs.doxygen` (and `cmake --build <dir> --target blasius_doxygen`) runs
  `doxygen docs/Doxyfile`, which fails on any warning: every declaration in
  the public headers documented, and every parameter and return value too.
  Skipped without Doxygen 1.14 or newer.
- The `clang` preset (and `asan`, `tsan` and `lint`, which inherit it) builds
  with `-Wdocumentation` (`BLASIUS_WARN_DOCUMENTATION`), which checks each
  `@param` against the signature. ccache replays a compile whose preprocessed
  output is unchanged, warnings included, so build with `CCACHE_DISABLE=1` to
  check a comment-only edit.

## Generated files

Edit the source or the generator, never the output. Large generated files are not in the repository:
**the build makes them**. Every configure runs `tools/generate_sources.py`, which writes
`<build>/generated/`, laid out like the source tree, and touches only files whose bytes change. After
an edit to a generator or its input, build again and CMake does the rest. These generators need
Python 3.9 or newer and its standard library alone. The `generate_sources` test checks them.

| Generator in `tools/` | Reads | Writes to `<build>/generated/` |
|---|---|---|
| `gen_cblas_inc.py`, `gen_lapacke_inc.py` | `include/ref_headers/` | the routine tables `cblas_functions.inc` and `lapacke_functions.inc` ([ARCHITECTURE.md](ARCHITECTURE.md#4-the-generated-api-surface)) |
| `gen_dense_cpp.py`, `gen_unserved_stubs.py`, `gen_name_macros.py`, `gen_redirect.py`, `gen_int64_overloads.py` | those two tables | the C++ routine table, the Unserved stubs, `blasius_name_macros.h`, `redirect.h` and the objcopy map, the C++ wrapper's pointer overloads |
| `gen_lapacke_adapter.py`, `gen_cblas_adapter.py` | [Reference-LAPACK](#reference-lapack), the CBLAS table | [the Adapters](#fortran-adapters) |
| `gen_fortran_modules.py` | the C headers, the tables and Reference-LAPACK | [the Fortran modules](#fortran-modules) |

To look at the output without a build, run `python3 tools/generate_sources.py --out <folder>`; with
`--ref-lapack <folder>` it has the Adapters' code and all four Fortran modules. A new generator goes
in `GENERATORS` and `STAGES` there.

**Four generators have committed output**, because each needs something a build can't ask for. After
an edit, run the generator and commit its output too:

| Generator in `tools/` | Writes | Why it is committed | Checked by |
|---|---|---|---|
| `gen_c_headers.py`, with `.venv/bin/python` | [the public C headers](#the-public-c-headers) | needs libclang and clang-format | `lint.codegen` |
| `gen_fortran_names.py` | [the Fortran names](#fortran-entry-points) | needs Reference-LAPACK, which a build without the Adapters doesn't download | `lint.codegen` |
| `gen_presets.py`, Python 3.11 or newer | `presets/generated/`, from `presets/providers.toml` ([PROVIDERS.md](PROVIDERS.md)) | needs `tomllib` | `presets.regen.*` |
| `gen_python_stub.py` | [the Python stub](#the-python-stub) | needs the built extension | `python.stub` |

## The public C headers

BLASius's own C API (`blasius_config.h`, `blasius_runtime.h`, `blasius_status.h`,
`blasius_width.h`, `blasius_types.h`, `blasius_sparse.h`, `blasius_provider_spec.h`,
`blasius_lapack_info.h`) is generated from C++ (ADR 0005). The C++ is
the definition; the C headers are the interop surface and say "generated, do not edit".
`blasius.h`, `blasius_int.h` (the `BLASIUS_INT64` switch), `blasius_export.h` and the raw
CBLAS/LAPACKE tables stay hand-written or keep their own generators.

To change the C API:

1. Edit the C++ in `include/blasius/abi/<x>.hpp` (namespace `blasius::abi`, C++11): an
   `enum class … : int`, a struct, an alias, a `constexpr int`, or an `extern "C"` function.
   Its `/** … */` or `/**< … */` doc comment is copied into the C header, so write it there.
   Ordinary `/* … */` comments are not copied. A new `abi/<x>.hpp` also goes in
   `src/lint/public_headers.cpp`, or the `lint.clang-tidy` coverage guard fails.
2. Check the C name. The rule: `blasius::abi::<name>` is `blasius_<name>`, enumerator `<e>`
   of enum `<x>` is `BLASIUS_<X>_<E>` (a trailing `_` dropped), a `constexpr int <name>` is
   `BLASIUS_<NAME>`. Where the rule doesn't give the name you need, declare an override next
   to the definition: `constexpr const char* c_enumerator_prefix(<enum>) { return "…"; }`
   for an enum's constant prefix, `constexpr const char* c_type(T <struct>::*) { return "…"; }`
   for the C spelling of a struct's fields of type T. Types are read canonical (`long` prints
   as `int64_t`, `unsigned long` as `size_t`); a struct or function-pointer alias prints as
   its name in the header that declares it. Keep overrides few.
3. Regenerate and check both paths:

```sh
taskset -c 0-7 cmake --build build/default --target regen_c_headers   # reflection if built, else libclang
taskset -c 0-7 ctest --test-dir build/default -R 'codegen|header|lint.codegen'
# or by hand, with the repo venv:
.venv/bin/python tools/gen_c_headers.py                                     # libclang
.venv/bin/python tools/gen_c_headers.py --reflection-bin build/default/blasius_gen_c_headers
.venv/bin/python tools/gen_c_headers.py --check-agree --reflection-bin build/default/blasius_gen_c_headers
```

4. Commit the C++ and the regenerated headers together. `lint.codegen` fails when they
   disagree, and when a generated header is edited by hand. The next build takes the constants,
   settings and functions to the [Fortran modules](#fortran-modules).

The two paths print byte-identical text, then the pinned clang-format lays it out:

| Path | Program | Needs | Where it runs |
|---|---|---|---|
| reflection (preferred) | `tools/gen_c_headers.cpp`, target `blasius_gen_c_headers` | C++26 static reflection: GCC 16 with `-freflection` (configure checks `__cpp_impl_reflection`) | builds with `BLASIUS_TESTS=ON` and GCC 16; other builds never look for C++26 |
| libclang (fallback) | `tools/gen_c_headers.py` | the repo `.venv` (`libclang`, `clang-format`, pinned in `tools/ci/requirements-dev.txt`) and a C++ compiler for its system include directories | any preset; clang 23 (`clang`, `asan`, `tsan`) has no reflection yet |

Configure prints which path `regen_c_headers` takes. `codegen.c_headers_paths_agree` runs where
both exist (a reflection build with the venv; pass `-DBLASIUS_VENV=<path>` in a worktree). A
normal build uses the committed headers, so a compiler without
reflection and without the venv still builds.

Under C++ a generated header includes its abi header and spells the C names as the C++ types
(`using blasius_status = ::blasius::abi::status;`). Each C enumerator name is a
`blasius::abi::c_enumerator` constant, which converts to its enum and to `int` as a C
enumerator does. A lambda that returns both a C name and a C++ value must name its return
type (`[&]() -> blasius_status { … }`), because the two deduce different types.

## Language standard

BLASius builds as C++23 when the compiler supports it, else C++20. Configure
prints the choice and whether `blasius::expected` is `std::expected`
(`include/blasius/blasius_expected.hpp`, included internally as
`src/utils/expected.hpp`; [ARCHITECTURE.md §6.4](ARCHITECTURE.md)). To test BLASius's own
`expected` on a C++23 compiler, force C++20 in a separate build tree:

```sh
taskset -c 0-7 cmake --preset default -B build/cxx20 -DBLASIUS_CXX_STANDARD=20
taskset -c 0-7 cmake --build build/cxx20 -j8
taskset -c 0-7 ctest --test-dir build/cxx20 -j8 -LE 'lint|slow'
```

In a C++23 build the `expected` unit tests also run at C++20
(`expected_cxx20:` tests), so both types are exercised there.

The header-only C++ wrapper (`include/blasius/blasius.hpp`) is compiled by each
Consumer at the Consumer's standard, so its tests (`ctest -L cxx`) don't depend on
the library's: `cxx_consumer_{gcc,clang}_cxx{20,23}` build one Consumer translation
unit that uses every wrapper function with each compiler at C++20 (BLASius's own
`expected`) and C++23 (`std::expected`), with `-fno-exceptions`, link it against
libblasius alone and check with `nm` that it references only exported C functions.
`public_headers_*_cpp` compile `blasius.hpp` and `blasius_expected.hpp` alone at
C++20 and C++23, with and without `-fno-exceptions`.

## Build configuration in C++

What a configure decides (the version, the pinned-table hash, `BLASIUS_ADAPTER_PIN_SLOTS`,
`BLASIUS_AUTO_ORDER`, the Shipped baseline per width and whether it is embedded, a static
libblasius's `BLASIUS_BASELINE_DIR`, `BLASIUS_PRELOAD_SOURCES`, static or shared) reaches the
C++ code as `constexpr` constants in the generated `build_config.hpp`
(`src/config/build_config.hpp.in`, namespace `blasius::build`), not as `-D`
macros. Code picks a branch with `if constexpr`, not `#ifdef`. A name used only in a discarded
`if constexpr` branch needs no definition, so the embedded baseline's anchors are always
declared and a build without them links at `-O0` too. To add a setting, compute its value in
`src/config/CMakeLists.txt` and add a constant to the template.

Three macros stay: `BLASIUS_STATIC` and `BLASIUS_BUILDING`, which the public
`blasius_export.h` reads (`kStaticBuild` mirrors the first), and `BLASIUS_PIN_STATIC`, which
picks between two namespace-scope definitions in `pin_library.cpp`. A pin library gets its
version and table hash from its own `pin_library_build.hpp`, configured from the template
installed beside its sources (`blasius_add_adapter_pin_library`).

## Fortran Adapters

`BLASIUS_FORTRAN_ADAPTERS` (default ON) builds the Adapters that serve a Surface over a provider's Fortran-style
BLAS/LAPACK into `libblasius`: the LAPACKE Adapter (netlib LAPACKE over Fortran
LAPACK) and the CBLAS Adapter (generated C++ over Fortran BLAS, ADR 0012). Dispatch reaches
both through one seam (`src/mgr/lapacke_route.hpp`): a provider's `lapacke` and `cblas`
fields decide, per Surface, whether its routines may use the Adapter, and a CBLAS composite
or pinned entry is expanded from `cblas_functions.inc` beside the LAPACKE one. With it OFF,
no Adapter and no pinned Adapter entries are built (`BLASIUS_ADAPTER_PIN_SLOTS` is ignored),
every LAPACKE and CBLAS routine a provider lacks is a Gap, and `blasius_get_build_info` reports
`lapacke_adapter = 0`. The nested test builds of the shims, embedded, static-link and
most package checks turn it OFF to save time.

```sh
taskset -c 0-7 cmake --preset default -B build/no-adapters -DBLASIUS_FORTRAN_ADAPTERS=OFF
```

The Adapter's thunks are [generated by the build](#generated-files):
`tools/gen_lapacke_adapter.py` reads the pinned netlib LAPACKE. A Fortran *function* with a REAL or COMPLEX result
(`?lange`, `?lamch`, ...) gets a call variant per Fortran return convention
(`fortran_returns = gnu | intel | f2c`), and its thunk calls the one its bound Fortran
table's convention names; subroutine thunks don't depend on it.

The CBLAS Adapter's wrappers are generated too: `tools/gen_cblas_adapter.py` reads the pinned
netlib CBLAS, which is never compiled into `libblasius` (the `cblas_adapter_generator` test). It
cross-checks its `cblas.h` against BLASius's own `cblas_functions.inc` and matches each
wrapper's row-major branch against a small set of known operand-swap and conjugation
patterns; an upstream refresh that changes a wrapper into an unknown shape fails
generation, naming the routine. Both Adapters read one Fortran table per (provider,
width): its BLAS slots follow the LAPACK ones.

netlib's CBLAS test suite (levels 1-3, all precisions, both layouts, both widths) runs
against the CBLAS Adapter as the `cblas_adapter_netlib_*` tests (label `netlib`) when
CMake finds a Fortran compiler, which builds the drivers only. They load the Fortran BLAS
named by `BLASIUS_NETLIB_FORTRAN_BLAS_LP64`/`_ILP64` (the system OpenBLAS by default)
and skip when it won't load.

### Fortran entry points

`/usr/bin/python3 tools/gen_fortran_names.py` writes the tables of the Fortran names
([ARCHITECTURE.md §4.4](ARCHITECTURE.md#44-fortran-entry-points)); `lint.codegen` checks them. The
tests carry the label `fortran_names`:

```sh
taskset -c 0-7 ctest --test-dir build/default -L fortran_names -LE slow    # seconds
taskset -c 0-7 ctest --test-dir build/default -L fortran_names -j8         # with the LAPACK programs and ARPACK
```

- **Unit tests** (`src/mgr/test_fortran_names.cpp`) check arguments, results, Gaps, Unserved routines and Swaps over
  a fixture provider.
- **`fortran_names.blas_testing.<compiler>.<provider>.<width>`** run Reference-LAPACK's
  `BLAS/TESTING` programs through `BLASius::fortran` and compare their output with a direct link to
  the provider. They need gfortran or Flang, and are skipped without. The Shipped baseline always
  runs, and a system OpenBLAS is found by itself. For MKL, configure with
  `-DBLASIUS_TEST_MKL_RT=<venv>/lib/libmkl_rt.so.3` after `pip install mkl` in a venv.
- **`fortran_names.lapack_testing.<compiler>.<provider>.<width>.<real|complex>`** do the same with
  its LAPACK programs, `TESTING/LIN` and `TESTING/EIG`. They take minutes, so they carry the label
  `slow` and are not in the default presets. Each compiler and width compiles the programs once, in
  a fixture that ctest runs by itself; the tests then run side by side.
- **`fortran_names.arpack.<compiler>.<width>`** (`slow`) build arpack-ng on the plain names and run its
  tests. Configure with `-DBLASIUS_TEST_ARPACK=<archive>`; `tests/fortran/check_arpack.py` has the
  address and the hash.
- **`fortran_names.provider.<provider>.<width>`** list the routines a provider lacks, and hold the
  Shipped baseline to the 28 that [API_FORTRAN.md](API_FORTRAN.md#calling-from-fortran) names.
- **On macOS** the providers are the Shipped baseline and Accelerate, and the compiler is gfortran, if
  configure finds one. The unit tests on Accelerate are in `src/mgr/test_accelerate_fortran_names.cpp`
  (`ctest -L accelerate`).
- **aarch64** under qemu: the script in [aarch64](#aarch64).

### Fortran modules

`tools/gen_fortran_modules.py` writes the modules that a Consumer compiles
([ARCHITECTURE.md §4.5](ARCHITECTURE.md#45-fortran-modules)), and the build runs it. If configure stops
there at a new C function, give the function's shape a rule in `config_procedure`, or name it in `LEFT_OUT`.

```sh
taskset -c 0-7 ctest --test-dir build/default -R gen_fortran_modules      # the generator, seconds
taskset -c 0-7 ctest --test-dir build/default -L fortran_modules          # the modules, minutes
```

`fortran_modules.<compiler>.<route>` build the project in `tests/fortran_modules/` with gfortran or
Flang against an installed BLASius (`installed`, pkg-config too) and with `add_subdirectory`
(`subdirectory`), and run it in both integer widths. They also build and run the example at the head
of [The Fortran modules](API_FORTRAN.md#the-fortran-modules). `no_names` does the same with a `libblasius` without Fortran names, as on a target that has none.
A test whose compiler is missing is skipped.

### Reference-LAPACK

Both Adapters and the Fortran entry points come from one Reference-LAPACK release, pinned by URL and
SHA-256 in `ext/ref-lapack.pin`. CMake downloads it at configure time
(`cmake/BlasiusRefLapack.cmake`), or takes the copy `BLASIUS_LAPACK_SRC` names
([Building offline](BUILDING.md#building-offline)). What each part is for:

- **`LAPACKE/`** is compiled as shipped into the LAPACKE Adapter, less the files BLASius
  replaces: it supplies its own `lapacke_mangling.h`, `LAPACKE_lsame`, `LAPACKE_xerbla` and
  NaN-check flag (`src/lapacke_adapter`).
- **`CBLAS/`** is never compiled into `libblasius`. `gen_cblas_adapter.py` reads
  `include/cblas.h`, `include/cblas_f77.h`, `src/*sub.f` and `src/cblas_*.c`; the
  `testing/` drivers are built for the tests only, with BLASius's own `cblas_mangling.h`.
- **`BLAS/`, `SRC/` and `INSTALL/`**, the Fortran BLAS and LAPACK, are never compiled into `libblasius`
  either. `gen_fortran_names.py` reads the routine names, result types and the position of INFO, and
  `gen_fortran_modules.py` the argument types. The programs in
  `BLAS/TESTING/` and `TESTING/` are the Fortran callers of the `fortran_names.blas_testing.*` and
  `fortran_names.lapack_testing.*` tests.

The generators and checks run by hand find the same release through
`tools/ref_lapack.py`: `--ref-lapack <folder>` when given, else a copy downloaded once into
`~/.cache/blasius/ref-lapack/`. CTest passes them the sources CMake uses.

To move to another release:

1. Change `version`, `url` and `sha256` in `ext/ref-lapack.pin`, and the download command in
   [Building offline](BUILDING.md#building-offline) (the `source_options` test compares them).
2. Run `/usr/bin/python3 tools/gen_fortran_names.py` and commit its output.
3. Configure, which runs the other generators. `gen_cblas_adapter.py` fails on a wrapper whose
   row-major handling matches no pattern it knows, and names the routine.
4. Update the version in `NOTICE` and `docs/LICENSING.md`; `licensing.notice` compares the
   licence texts.

## Python package

`pyproject.toml` builds the `blasius` wheel with scikit-build-core (ADR 0005).
CMake installs into `site-packages/blasius/` (`wheel.install-dir`), with
`CMAKE_INSTALL_LIBDIR=lib`, `BLASIUS_WHEEL_LAYOUT=ON` and `BLASIUS_PYTHON=ON`:

| Path under `site-packages/blasius/` | What                                           |
|-------------------------------------|------------------------------------------------|
| `__init__.py`, `_layout.py`         | `__version__` and the locating helpers         |
| `_blasius.abi3.so`                  | nanobind module; `NEEDED libblasius.so.0.N`, `RUNPATH $ORIGIN/lib` |
| `lib/libblasius.so.0.N`, `lib/libblasius.so` | the one real library and its `-lblasius` shim (and the same for `libblasius_override`) |
| `__main__.py`, `_command.py`, `_run.py`, `bin/blasius` | the `blasius` command; `_run.py` is its `run` |
| `_addons.py`                        | the import hook of `blasius.dropin` for [optional packages](#the-jax-add-on) |
| `dropin.py`, `lib/libblasius_scipy_{lp64,ilp64}.so.0.N` | `blasius.dropin` and the libraries it opens (Linux) |
| `lib/blasius/`                      | the Shipped baseline files, found through `dladdr` |
| `lib/blasius/dropin/`               | the drop-in libraries with a distribution's names (Linux) |
| `include/`, `lib/cmake/BLASius/`    | headers and the CMake package (with `blasius_wheel_rpath`) |
| `etc/blasius/blasius.toml`          | where BLASius looks for its configuration file by default; the wheel ships none |

The extension module comes from one source in both wheel kinds: a `cp312-abi3`
module (nanobind `STABLE_ABI`) under a regular CPython >= 3.12, and a
free-threaded module (nanobind `FREE_THREADED`, tag `cp3XY-cp3XYt`) under a
free-threaded CPython. The `cmake.root` entry point `blasius = "blasius"` puts
`site-packages/blasius` on the prefix path of a Consumer that has `blasius` in
`build-system.requires`.

```sh
# The wheel by hand, with tooling from the repo venv and a prebuilt baseline:
.venv/bin/python -m pip wheel . --no-build-isolation --no-deps -w dist \
    -Ccmake.define.BLASIUS_BASELINE_DIR=<prebuilt baseline lib/blasius dir>
# The checks:
taskset -c 0-7 cmake --workflow --preset python
```

### Python package tests

The `python` label is out of the default test presets because each run builds
libblasius again inside the wheel build (`ctest --preset python`, or `-L python`
on any build tree; the `full` workflow runs it). `tests/python/wheel_check.py`
builds the wheel with `pip wheel` from the tooling venv, reusing the build
tree's Shipped baseline when it has both widths, installs it into a fresh venv
and checks the contents, the import (`RTLD_LOCAL`, one mapping, no provider
mapped), `readelf -d`, the helpers with C, `-lblasius` and CMake Consumers, a
Consumer extension wheel built with `blasius_wheel_rpath`, and the helper's
refusal of an `INSTALL_DIR` that climbs out of site-packages. Without the
tooling the tests report Skipped.

`python.free_threaded` needs a free-threaded CPython: `BLASIUS_PYTHON_FT`
(default: `python3.14t` or `python3.13t` on `PATH`; e.g. `uv python install
3.14t` and pass its path). It builds the free-threaded wheel and imports it with
the GIL disabled.

`python.bindings_<case>` run one test of `tests/python/bindings_check.py` in
the installed wheel's venv, one pytest process per test: every binding against the fixture providers
of `tests/capi` and `tests/cxx`, with the same expected results, plus caller
attribution by module (`tests/python/fake_consumer.py`), `ConfigError`,
injected config (`set_config_text`, `set_config_file`), an import that opens
nothing while `load = eager` opens every configured Slot at the first call or
`load_all()`, and a 16-thread stress
(`python.bindings_stress`, and `python.bindings_ft_stress` on the
free-threaded wheel with the GIL off).
`python.consumers_*` are the `linked` and `loaded` stand-ins over the installed
wheel; see
[CONSUMER_STANDINS.md](CONSUMER_STANDINS.md).
`python.dropin_<case>` run `blasius.dropin` ([DROP_IN.md](DROP_IN.md)) under the
NumPy and SciPy wheels pinned in `tests/python/dropin_requirements.txt`, which
`python.dropin_install` fetches from PyPI into the build directory (offline: Skipped).
`python.run_<case>` run `python -m blasius run` with the same wheels.
`dropin.suite.<provider>` (label `slow`) run the `numpy.linalg`, `scipy.linalg` and
`scipy.sparse.linalg` test suites through BLASius and expect as many passes as
`dropin.suite.direct` had without it. The providers are the Shipped baseline, the
OpenBLAS files that the two wheels bundle, and oneMKL where
`-DBLASIUS_TEST_MKL_RT=<libmkl_rt.so.3>` names one:

```sh
taskset -c 0-7 ctest --test-dir build/default -L dropin -LE slow   # with the wheel build
taskset -c 0-7 ctest --test-dir build/default -R '^dropin.suite'   # minutes per provider
```

`dropin.system.*` test the drop-in libraries with a distribution's names
([DROP_IN_SYSTEM.md](DROP_IN_SYSTEM.md)). `dropin.system.numpy`, `dropin.system.octave` and
`dropin.system.julia` run the machine's own (`-DBLASIUS_TEST_SYSTEM_PYTHON=<python3>` names another interpreter), and
`dropin.blas_testing.*` and `dropin.lapack_testing.*` (label `slow`) the reference BLAS and LAPACK
test programs. What isn't installed is Skipped.

`tests/dropin/run_aarch64_qemu.sh` runs these and the wheels' tests on [aarch64](#aarch64) under qemu.

`python/addons/torch` is the `blasius-torch` package, which serves [PyTorch](DROP_IN.md#pytorch) behind
`import blasius.dropin`. `python.torch_*` build its wheel and test when it acts, without PyTorch.
`torch.<version>.<case>` run it with real ones, which `-DBLASIUS_TEST_TORCH` names: a list of Python
interpreters, each with another PyTorch from PyPI (for the CPU), NumPy and SciPy. The tests install nothing
there. For a new PyTorch version, run `torch.<version>.names` first. It fails when PyTorch calls a routine
that `python/addons/torch/names.txt` lacks.

```sh
pip install torch --index-url https://download.pytorch.org/whl/cpu   # in a venv of its own
pip install numpy scipy setuptools
cmake --preset default -DBLASIUS_TEST_TORCH="<venv>/bin/python;<another venv>/bin/python"
taskset -c 0-7 ctest --test-dir build/default -R 'torch'
```

`python.bindings_scipy_openblas` is opt-in: it reports Skipped unless
`scipy-openblas32` (and optionally `scipy-openblas64`) is installed in the
tooling venv.

On macOS the extension's rpath is `@loader_path/lib`, `get_library()` names
`libblasius.0.N.dylib` and `blasius_wheel_rpath` gives `@loader_path/...`. The same
checks run there, `python.readelf` with `otool`, but none of `blasius.dropin`.

### The JAX add-on

`python/addons/jax` is the source of `blasius-jax`, the optional package that `pip install blasius[jax]`
brings ([DROP_IN.md](DROP_IN.md#jax)). It is a wheel with a patch version of its own, built against an
installed `blasius`:

```sh
.venv/bin/python -m pip wheel python/addons/jax --no-deps -w dist
```

It holds a small Python module, `_blasius_jax`, and `libblasius_jax.so`: JAX's own CPU LAPACK handlers,
compiled unchanged, with `libblasius_fortran64.a` as their LAPACK and Abseil linked in statically. The
build downloads the sources that `ext/*.pin` names. `-C cmake.define.BLASIUS_JAX_DOWNLOADS=<folder>` keeps
them in a folder, and a build that finds them there downloads nothing.

**How an add-on is found.** It registers an entry point in the group `blasius.dropin`. The name of the
entry point is a module, here `jaxlib.lapack`. When the program imports that module, `blasius.dropin` calls
the add-on's `before()` just before the module's code runs and `after(module)` just after it
(`python/blasius/_addons.py`). `python.addons_unit` and `python.dropin_addon` test this with a made-up
add-on.

**Tests.** The label `jax` builds the wheel, installs it with each version in
`tests/addons/jax/jax_versions.txt` into an environment of its own, and runs `jax_cases.py` there. The
versions need about 100 MB of downloads each, so the label is also `slow`. Version 0.7.1 has no wheels for
Python 3.14 and needs a Python 3.12 or 3.13 (`-DBLASIUS_PYTHON_JAX=<python>`). Offline, the tests report
Skipped.

```sh
taskset -c 0-7 ctest --test-dir build/default -L jax
```

**A new jaxlib.** The add-on touches only the versions from `_FIRST` to `_LAST` in
`_blasius_jax/__init__.py`, and leaves a newer one alone with a Warning. To accept a new version:

1. Compare the files in `ext/jax.pin` with those of the new version. When a handler changed, take the new
   files. A changed handler may no longer fit the older versions.
2. Add the version to `jax_versions.txt`, raise `_LAST`, and run the tests.
3. Leave `ext/xla.pin` as it is while that works. JAX refuses a handler that was built with newer FFI
   headers than its own, and takes one that was built with older ones.

## Linker-name shims

`-lblasius` needs a file named `libblasius.so` (ELF) or `libblasius.tbd`
(Mach-O). The CMake install provides it as a symlink to the versioned real file.
The wheel cannot hold symlinks and must not hold a second real copy, so with
`-DBLASIUS_WHEEL_LAYOUT=ON` the install is one real file per library
(`libblasius.so.0.N`, `libblasius_override.so.0.N`; no symlinks) plus a text
shim each:

- ELF: a GNU linker script, `INPUT(libblasius.so.0.N)`. `dlopen` of it fails
  cleanly.
- Mach-O: a `.tbd` stubified from the built dylib (`llvm-readtapi -stubify`, or
  `xcrun tapi stubify`): same install name, exports and arch slices.
  `-DBLASIUS_TBD_FILETYPE` picks `tbd-v4` (default) or `tbd-v5`.

The shims are always built into `<build>/shims/` by the `blasius_shims` target.
`cmake/BLASiusShim.cmake` generates and checks them (`-DMODE=generate|check`);
a wheel build can run the check on its final lib directory. The check fails when
the SONAME (or install name, symbol set, archs) no longer matches, and the wheel
layout's install runs it on the installed pair.

Tests (label `shims`): `shims_stale`, `shims_layout` (bfd, lld, gold),
`shims_macho_proxy` (cross-links with `ld64.lld`; on macOS it uses Apple's own
tools), `shims_macho_native` (macOS: the main build's own shims), and `shims_wheel_layout`
(nested wheel-layout build; pass `-DBLASIUS_AUDITWHEEL=<path to auditwheel>` to
also run `auditwheel show` and `repair` over a wheel packed from it).

Apple's ld-1167 reads both `tbd-v4` and `tbd-v5` (macOS 15.8.5). Still to run: the
same tests with ld-1267.

## Shipped baseline build flags

One pinned OpenBLAS flag set serves every build of the Shipped baseline:
wheel, sdist and CMake install.

- **`NUM_THREADS=64`** everywhere, cross builds included. It is a cap, not a
  count: OpenBLAS starts min(CPUs, 64) − 1 workers. OpenBLAS's own default,
  the build host's core count, would cap every user at the build machine's
  cores (a build under `taskset -c 0-7` reported `MAX_THREADS=8`), and a cross
  build would get 0, a single-threaded library.
- **`TARGET`**, the ISA floor of OpenBLAS's common code, from
  `ext/baseline/openblas_targets.txt`: `NEHALEM` (x86-64-v2) on x86_64, `ARMV8`
  on every arm64 platform. Without it the common code takes the build host's
  ISA (AVX2 and FMA3 on a Zen 3 builder). `DYNAMIC_ARCH=ON` still picks the
  kernels at run time, with OpenBLAS's default `DYNAMIC_LIST` and
  `DYNAMIC_OLDER=OFF`. A CPU below the floor gets `SIGILL`.
- **`BLASIUS_BASELINE_THREADING=pthreads|openmp|serial`**, default (unset)
  `pthreads`, which published wheels ship. It owns `USE_OPENMP`, `USE_THREAD`,
  `USE_LOCKING` and `NUM_THREADS`; setting one of them in
  `BLASIUS_OPENBLAS_FLAGS` fails configure.
  - `pthreads`: OpenBLAS's own thread pool (`USE_LOCKING=OFF`).
  - `openmp`: links the C compiler's own OpenMP runtime (`find_package(OpenMP)`):
    libgomp with GCC, libomp with clang. Configure fails when there is none,
    e.g. Apple clang without `libomp`. Fortran LAPACK has OpenMP directives of
    its own, so its compiler must use the same runtime: GCC with gfortran, or
    clang with Flang. GCC with Flang (the Linux default compiler pair) fails
    configure and names the remedies (the `openmp` preset uses gfortran). Those
    routines also `USE OMP_LIB`, and a Fortran compiler without that module
    fails configure too: Arch's Flang 23 has none, so the `openmp-clang`
    preset uses C_LAPACK.
  - `serial`: `USE_THREAD=OFF` with `USE_LOCKING=ON`; without locking a
    serial OpenBLAS isn't safe for concurrent callers.
- **`BLASIUS_OPENBLAS_FLAGS`** is the expert override for every other flag;
  a `TARGET=...` item there replaces the floor.
- **The variant follows into the run time.** `presets/providers.toml`
  describes the pthreads build. The variant built (`threading` and
  `openmp_family` in `baseline-build.json`) is compiled into libblasius
  (`src/config/shipped_baseline_build.hpp.in`), so the OpenMP family
  refusal (ADR 0001) and introspection see `gnu` or `llvm` for an openmp
  build. Thread control asks the library (`openblas_get_parallel`): OpenBLAS's
  setter for pthreads, `omp_set_num_threads` for openmp, none for serial.
- **A prebuilt baseline is what it is.** With `BLASIUS_BASELINE_DIR`, an unset
  `BLASIUS_BASELINE_THREADING` takes the baseline's own variant, and a set one
  that differs fails configure; a baseline whose build record names no threading
  variant counts as pthreads.
  The variant in use is the INTERNAL cache entry
  `BLASIUS_BASELINE_THREADING_BUILT`.

### Threading variants

The cache key holds the variant, `TARGET` and `NUM_THREADS`, so each variant
is its own cold build. The opt-in presets `openmp` (gcc), `openmp-clang`,
`serial` and `serial-tsan` (Linux x86_64, not in the default tier) run the
usual tests on the other variants:

```sh
cmake --preset serial -DBLASIUS_BASELINE_DIR="$(python3 tools/ci/baseline.py --threading serial | tail -1)"
taskset -c 0-7 cmake --workflow --preset serial
# The other variants' baselines:
python3 tools/ci/baseline.py --threading openmp --fortran-compiler gfortran  # openmp
python3 tools/ci/baseline.py --cc clang --threading openmp --lapack c        # openmp-clang
```

The `openmp-clang` test preset leaves out seven cases that put an
Intel-runtime stand-in beside the Shipped baseline (four config and Swap cases,
and `bench.rank`, `bench.threads` and `bench.write` with their MKL stand-in): an
llvm-family baseline refuses it by design (ADR 0001), which
`test_shipped_baseline.cpp` checks.

### Checks

`blasius_baseline_build_flags` reads `MAX_THREADS=64` and the
variant back from both libraries and runs a dgemm on more than one thread (or,
serial, on none), on Linux only; `blasius_baseline_target_floor_<width>` checks the x86_64
`config.h` and the default core list; `blasius_baseline_openmp_runtime_<width>`
checks the `DT_NEEDED` on the recorded OpenMP runtime (libgomp for gnu, libomp
for llvm, none for pthreads and serial); the `threading` label holds the
configure checks (owned flags, a missing OpenMP runtime, `MAX_CPU_NUMBER=64`
from a configure on 4 CPUs); `[threading]` cases in `test_shipped_baseline.cpp`
check the facts, the family refusal and 8 concurrent Consumer threads.

## LAPACK flavour and Fortran compiler

`BLASIUS_LAPACK_FLAVOUR=C|Fortran`
picks OpenBLAS's C_LAPACK or its Fortran LAPACK. A Fortran build's compiler is
`BLASIUS_FORTRAN_COMPILER=gfortran|flang`, or an explicit
`CMAKE_Fortran_COMPILER` (or `FC`), whose compiler ID gives its kind; the
two must agree when both are given.

- **Linux default: Fortran with LLVM Flang** (ADR 0011).
  macOS builds C_LAPACK: Flang has not been measured on a Mac.
- **No silent fallback.** When Flang is the compiler (by default or by
  choice) and none is found, configure fails with one message naming the
  install and both escapes, `-DBLASIUS_FORTRAN_COMPILER=gfortran` and
  `-DBLASIUS_LAPACK_FLAVOUR=C`. `tools/ci/baseline.py` fails the same way
  (`--fortran-compiler gfortran`, `--lapack c`). gfortran is the documented
  fallback for source builds; it can't build the manylinux wheels, because
  manylinux_2_28's `libgfortran` pulls in `libquadmath`.
- **Flang version floor: 20.** The floor is the lowest LLVM Flang major that
  builds both widths and passes the LAPACK gate with
  `known_failures/linux-x86_64/fortran_flang.txt`; the evidence is in
  `ext/baseline/fortran.cmake`, which holds the value
  (`_blasius_flang_floor`). A Flang below it fails configure (and
  `baseline.py`) with the same message, naming the floor. The version is
  read from `<compiler> --version`.
- **LLVM Flang** (`flang` or `flang-new`) only: classic and AOCC Flang are
  refused.
- **A gfortran under another file name** (`aarch64-linux-gnu-gfortran`,
  `gfortran-14`) gets the gfortran flags from BLASius, chosen by the CMake
  compiler ID, not the file name (`_blasius_nested_gfortran_flags` in
  `ext/baseline/fortran.cmake`): `-frecursive` and `-fno-optimize-sibling-calls`
  for both widths, `-fdefault-integer-8` for ILP64, and `-DF_INTERFACE_GFORT`
  for the C code. OpenBLAS applies its own copies by file name only, and
  would otherwise build ILP64 LAPACK with 32-bit `INTEGER`; for a plain
  `gfortran` both apply, which is harmless. LLVM Flang gets none of them.
- **A build directory keeps its Fortran compiler kind.** Changing gfortran
  for Flang, or the reverse, needs a fresh build directory.
- **Per-platform defaults.** `ext/baseline/lapack/platform_defaults.txt` gives
  each platform's default flavour and Fortran compiler; the CMake options and
  `tools/ci/baseline.py` both default from it. `linux-x86_64` and
  `linux-aarch64` are Fortran with Flang. A platform
  that isn't listed gets C, and gfortran when Fortran is chosen: today that is
  macOS, on both processors.
- **A new compiler version or source folder rebuilds the baseline in place.**
  The build directory records the compilers that built the baseline (Fortran
  path and `--version` line, C path and version) and the OpenBLAS source, in
  `compiler-identity.txt`. When any of them changes, for example after a
  Flang upgrade at the same path, the next configure detects the Fortran
  compiler again and drops the nested OpenBLAS builds, so the baseline is
  rebuilt. `tools/ci/baseline.py` has the compiler's version in its cache key,
  so a new version is a new artefact.

### What a build records

- **The build record.** `baseline-build.json` sits next to the baseline
  libraries (`lib/blasius/` in the build tree, `<libdir>/blasius/` when
  installed and in the wheel; `share/blasius/` for an embedded baseline) and
  holds `openblas_version`, `lapack_flavour`, `fortran_compiler` (kind),
  `fortran_compiler_version` (the full `--version` line), `c_compiler`,
  `threading`, `openmp_family`, `target`, `num_threads`, `openblas_flags`
  (every flag passed beyond the pipeline-fixed ones) and `widths`. A
  prebuilt baseline installs the record it was built with.
- **What was chosen** is readable outside `ext/baseline`: the INTERNAL cache
  entries `BLASIUS_BASELINE_LAPACK` (`C` | `Fortran`),
  `BLASIUS_BASELINE_FORTRAN_COMPILER` (`gfortran` | `flang` | empty) and
  `BLASIUS_BASELINE_OPENMP_FAMILY` (`none` | `gnu` | `llvm` | `intel`), and the
  target properties `BLASIUS_LAPACK_FLAVOUR` and `BLASIUS_FORTRAN_COMPILER`
  on each `blasius_openblas_<width>` library (built or prebuilt; its file is
  `$<TARGET_FILE:...>`). An embedded baseline has them on the
  `blasius_embedded_baseline_<width>` target, with its object's path in
  `BLASIUS_BASELINE_OBJECT`.
- `tools/ci/baseline.py --lapack c|fortran --fortran-compiler gfortran|flang
  [--fc <path>]` builds each combination under its own cache key.

### Compiler checks

The checks (label `fortran`, in the default test run on Linux) configure
`ext/baseline` standalone to check the platform default, a Flang configure,
the missing-Flang error (a `PATH` without Flang) and both escapes from it,
the below-floor error (a Flang wrapper reporting an old version), the
in-place rebuild after a version change, a compiler conflict, and the
gfortran flags for an oddly named gfortran (both widths) and their
absence for Flang. A check whose compiler isn't installed reports
SKIPPED.

## LAPACK test suite gate

`BLASIUS_LAPACK_TESTS=ON` (the `lapack` preset) builds the reference LAPACK
testing drivers that ship in the pinned OpenBLAS source and runs them against
both widths of the Shipped baseline: one CTest test per driver and input file
(label `lapack`, 94 per width), plus `*_absent` and `*_broken` checks. It runs on Linux only,
because it rewrites ELF object files.

```sh
export BLASIUS_BASELINE_DIR=<prebuilt baseline lib/blasius dir>   # else the baseline builds cold
taskset -c 0-7 cmake --workflow --preset lapack
```

Per LAPACK flavour and Fortran compiler, with prebuilt baselines from the cache
(each one a cold build of both widths the first time):

```sh
# Fortran+Flang, the Linux default, with Flang-built drivers too
export BLASIUS_BASELINE_DIR=$(python3 tools/ci/baseline.py | tail -1)
# C_LAPACK; Fortran+gfortran is the same with --lapack fortran --fortran-compiler gfortran
export BLASIUS_BASELINE_DIR=$(python3 tools/ci/baseline.py --lapack c | tail -1)
cmake --preset lapack --fresh -DBLASIUS_LAPACK_FLAVOUR=C
taskset -c 0-7 cmake --build --preset lapack && taskset -c 0-7 ctest --preset lapack
```

The gate reads the flavour and compiler from the baseline's `key.json` and
picks the matching known-failure list. `--fresh` matters when switching: a
build directory keeps the drivers' Fortran compiler of its first configure.

- **Needs a Fortran compiler.** The drivers are Fortran programs, built with
  gfortran or LLVM Flang, chosen like the baseline's compiler
  ([above](#lapack-flavour-and-fortran-compiler)), so Flang by default. For a
  C_LAPACK baseline it is a tool only: that baseline contains no Fortran and
  needs no Fortran runtime; only the driver executables use one.
- **How the drivers reach a localized library.** The baseline exports only
  `blasius_<width>_*` names (ADR 0006), so each driver's object code is
  rewritten to call those names (`ext/baseline/lapack/link_driver.cmake`).
  The drivers' own `xerbla_` is reached through the baseline's
  `openblas_set_xerbla` hook. Limits: the library's internal ILAENV is the one
  in use (block-size sweeps reach only the drivers' own calls), and the XBLAS
  drivers are not built.
- **Absent and broken routines are listed, not skipped:**
  `ext/baseline/lapack/known_absent.txt` (the XBLAS `*svxx` / `*rfsx` family,
  54 names) and `known_broken.txt` (`lsamen_`, replaced by a correct one in the
  driver shim, with a probe test that fails when upstream is fixed).

### Known failures

The gate fails only on new failures. Each platform and
LAPACK flavour × Fortran compiler has a list,
`ext/baseline/lapack/known_failures/<platform>/<flavour>.txt` (`c_lapack`
or `fortran_<compiler>`, the compiler being `gfortran` or `flang`). The
flavour and compiler come from the prebuilt baseline's `key.json`, or else
from this build's `BLASIUS_LAPACK_FLAVOUR` and Fortran compiler.
`-DBLASIUS_LAPACK_KNOWN_FAILURES=<file>` points the gate at another list.

- **Format:** each line is `<driver>_<input> <problem>`, the same for both
  widths. A problem is a driver output line, with runs of blanks collapsed,
  that reports a test over threshold, a wrong error exit (INFO or illegal
  value), or FAILED. It can also be `exit status <status>` or
  `no end-of-tests line`.
- **Crashing runs:** a run that crashes is listed once, as `<run> crash`,
  because where it dies varies from run to run.
- **Unstable runs:** a run whose problems vary between runs and widths
  without it crashing (C_LAPACK's complex stack garbage on linux-aarch64)
  is listed once, as `<run> unstable`: every problem it prints counts as
  known.
- **Updating the list:** a problem the list doesn't have fails the run. A
  listed problem that no longer happens is only reported ("known failure
  not seen, remove it from ..."), so trim the list by hand when an OpenBLAS
  bump fixes something.
- **A new combination** (a platform, or a compiler) starts with no list, so
  every failure fails the gate until its list is written from a real run.

## Embedded Shipped baseline

`ctest -L embedded` runs `tests/embedded/embedded_check.cmake` twice
(`embedded_baseline_shared`, `embedded_baseline_static`). Each configures a
nested BLASius tree with `BLASIUS_BASELINE_LINK=embedded` (shared, or static
with the link mode left to its default), builds OpenBLAS at both widths from the
source the main build fetched, installs it, and runs the out-of-tree Consumer in
`tests/embedded/consumer`. The output lists each artefact's size. The nested
tree persists under `<build>/tests/embedded-<mode>/build`, and ccache makes a
rebuild cheap.

The first of the two compiles OpenBLAS and keeps the static libraries in
`<build>/openblas-archives`; the second reuses them, as does any later run with
the same OpenBLAS source, options and compilers. Delete the folder to compile
again. To share it between build directories, set
`BLASIUS_TEST_OPENBLAS_ARCHIVES=<folder>` in the environment of `ctest`. This is
for the tests only: every other build compiles OpenBLAS itself. The tests' nested
builds use 8 jobs, or `CMAKE_BUILD_PARALLEL_LEVEL` if it is set.

To run the whole suite on an embedded build, configure with
`-DBLASIUS_BASELINE_LINK=embedded`: `blasius_shipped_baseline_tests` then checks
the embedded baseline instead of the staged files.

## Building a Flang toolchain

BLASius uses a Flang it is given and never builds one: no CMake option fetches
or builds llvm-project (ADR 0011). The Linux wheels use the official LLVM
release binaries with a manylinux_2_28 sysroot
([WHEELS.md](WHEELS.md#the-linux-baseline-stage)). `tools/flang/build.sh` is the
**opt-in** for when you want a Flang built from source.

What it builds, from the pinned llvm-project release tarball (`LLVM_VERSION`,
default 23.1.6, SHA-256 pinned in the script): clang, MLIR and Flang, plus
flang-rt as a PIC static `libflang_rt.runtime.a`; on aarch64 also the
compiler-rt builtins. `FLANG_RUNTIME_F128_MATH_LIB` stays empty and the
compiler's own `libquadmath` detection is switched off, so nothing in the
prefix needs `libquadmath`. The compiler links libstdc++ statically and uses no
zlib, zstd, libxml2 or terminfo, so it needs only glibc. Its driver does not
link `-pie` by default (`CLANG_DEFAULT_PIE_ON_LINUX=OFF`), because the
manylinux_2_28 gcc compiles non-PIE objects and the LAPACK gate's mixed C and
Fortran drivers fail to link as PIE there.

Run it in the stock manylinux_2_28 image to get a prefix that needs at most
glibc 2.28, or on any Linux host. The job count is always passed in, never
taken from `nproc`:

```sh
docker run --rm --cpuset-cpus=0-7 --user $(id -u):$(id -g) -e HOME=/work/home \
    -v $HOME/.cache/blasius/flang:/work -v $PWD/tools/flang:/tools:ro \
    quay.io/pypa/manylinux_2_28_x86_64:latest bash -c '
  export PATH=/opt/python/cp312-cp312/bin:$HOME/.local/bin:$PATH \
         PYTHON3=/opt/python/cp312-cp312/bin/python3
  pip install --user ninja
  /tools/build.sh --prefix /work/prefix --workdir /work --jobs 8 --link-jobs 2 --cpus 0-7'
# plain host: tools/flang/build.sh --prefix ~/flang --jobs 8 --cpus 0-7 --clean
```

It then checks the result and fails if a check fails: no `libquadmath` file,
`NEEDED` entry or symbol reference anywhere in the prefix; the runtime archive
has no absolute relocations in code and a shared library linked with it runs;
and no `GLIBC_` symbol version above 2.28 in the toolchain's binaries
(`--max-glibc`) or, with `--baseline-dir <lib/blasius dir>`, in a baseline built
with it. `--check-only` reruns the checks on an existing prefix.

Use the prefix like any other Flang:

```sh
cmake --preset default -DCMAKE_Fortran_COMPILER=<prefix>/bin/flang
export BLASIUS_BASELINE_DIR=$(python3 tools/ci/baseline.py --fc <prefix>/bin/flang \
    --fortran-compiler flang | tail -1)
```

Cost, measured on the x86_64 development host (8 physical cores, 31 GB RAM,
`--jobs 8 --link-jobs 2`, no memory trouble at those settings): **100 min
wall** for the cold configure, build and install, **about 7.3 GiB peak** for
source, build tree and prefix together (sampled once a minute), plus the 171 MB
tarball, and a **1.6 GB prefix**. `--clean` deletes the source and build tree
after a successful run. The aarch64 build is written but not yet run: it
builds natively on arm64 Linux, never emulated.

## Running every test

A test whose library or tool is missing reports Skipped. A release is tested with none skipped, so
give each library its path. All of these are optional for daily work, and these are for Linux:

```sh
cmake --preset default \
    -DBLASIUS_TEST_MKL_RT=<venv>/lib/libmkl_rt.so.3 \
    -DBLASIUS_TEST_MKLROOT=<venv> \
    -DBLASIUS_TEST_AOCL_LIBFLAME=<aoclda.libs>/libflame-<hash>.so \
    -DBLASIUS_TEST_AOCL_SPARSE_LIB=<aoclda.libs>/libaoclsparse-<hash>.so.<version> \
    -DBLASIUS_TEST_SCIPY_OPENBLAS=<venv>/lib/python3.14/site-packages/scipy.libs/libscipy_openblas-<hash>.so \
    -DBLASIUS_TEST_OPENBLAS_STATIC=<libopenblas.a> \
    -DBLASIUS_TEST_TORCH=<torch venv>/bin/python \
    -DBLASIUS_TEST_RUST=ON
```

- `<venv>` has `pip install mkl scipy`, and `<aoclda.libs>` comes with the `aoclda` wheel.
- `<torch venv>`: see [Python package tests](#python-package-tests).
- The Rust tutorial needs `cargo`, and the network for its crates on the first run.
- The static OpenBLAS needs plain names, LAPACKE and no Fortran runtime: build it with `C_LAPACK=1 NOFORTRAN=1`.
- The Python tests also need `pip install scipy-openblas32 scipy-openblas64` in the tooling venv.
- arpack-ng, for the `slow` tests: `-DBLASIUS_TEST_ARPACK=<archive>` ([Fortran entry points](#fortran-entry-points)).
- FlexiBLAS: see [Coexistence tests](#coexistence-tests).

A test that a platform or a build cannot have is not registered there: the tests of the `armpl` word
exist on Arm only, and the test of `BLASIUS_AUTO_ORDER` in builds that set it, as the clang presets do.

The static link tests (`ctest -L static_reg`) have one opt-in real provider:
`-DBLASIUS_TEST_OPENBLAS_STATIC=<libopenblas.a>` (plain names, with LAPACKE) links it
through `BLASius::static_openblas_lp64`; without it `static_reg.real_openblas` skips, and
fails under `BLASIUS_EXPECT_PROVIDER=openblas`.

### BLASIUS_EXPECT_PROVIDER

Convention for tests that depend on a vendor provider being present:
`BLASIUS_EXPECT_PROVIDER=<word>` (for example `openblas`, `mkl`) turns the
related skips into failures, and `mkl` also enforces the 50 ms limit on
preparing oneMKL. `auto` fails when no word of this machine's `auto` order has a
library. A new test that skips for a missing provider should check this variable
first.

## Coexistence tests

`ctest -L coexistence` loads BLASius and libblastrampoline, or BLASius and FlexiBLAS, into one
process and checks that each side's calls reach its own provider: the guarantee in
[ADOPTING.md §7](ADOPTING.md#beside-libblastrampoline-or-flexiblas). A library that isn't installed
skips its tests, and `BLASIUS_EXPECT_PROVIDER=lbt`, `flexiblas` or `flexiblas64` makes that a
failure.

```sh
ctest --test-dir build/default -L coexistence     # libblastrampoline.so.5 from the system
tests/coexistence/run_flexiblas_fedora.sh         # FlexiBLAS, in a Fedora container (docker)
```

For a copy the loader doesn't find by itself, configure with its path:
`-DBLASIUS_TEST_LBT=<path>`, `-DBLASIUS_TEST_FLEXIBLAS=<path>` (32-bit integers) or
`-DBLASIUS_TEST_FLEXIBLAS64=<path>` (64-bit).

FlexiBLAS is LGPL. The tests open an installed copy and call only the standard BLAS and CBLAS
routines, declared from those interfaces: never read its source or include its headers to extend
them. Its provider is chosen through its environment variable before it loads, so no test changes
it while the process runs.

## Tests in containers

These need docker, usable by your user.

| What | Command |
|---|---|
| The wheels and the sdist | `cmake --workflow --preset wheels` ([WHEELS.md](WHEELS.md#building-and-checking-locally)) |
| The Linux baseline that the wheels use | `python3 tools/ci/baseline.py --manylinux-flang` ([WHEELS.md](WHEELS.md#the-linux-baseline-stage)) |
| FlexiBLAS beside BLASius, in Fedora | `tests/coexistence/run_flexiblas_fedora.sh` ([Coexistence tests](#coexistence-tests)) |
| aarch64 under emulation | the scripts [below](#aarch64) |

## aarch64

The aarch64 results so far come from emulation: the tests have not run on aarch64 hardware. There,
use the ordinary build and tests.

On an x86_64 host, scripts cross-compile in an amd64 `debian:trixie-slim` container with
`gcc-aarch64-linux-gnu`, and run the binaries under `/usr/bin/qemu-aarch64-static`. The Flang script
builds on the host instead. `docker run --platform linux/arm64` is not used. Run `ulimit -c 0` before
your own qemu or crash tests; the scripts do it themselves.

| Script | What it runs |
|---|---|
| `src/isolation/tests/run_aarch64_qemu.sh` | the rebinding code on its own |
| `tests/isolation/run_aarch64_qemu.sh` | the provider load pipeline |
| `tests/static_reg/run_aarch64_qemu.sh` | the static link fixtures |
| `tests/preload/run_aarch64_qemu.sh` | the `preload` provider source |
| `tests/bypass/run_aarch64_qemu.sh` | the Consumer scan and Bypass |
| `tests/embedded/run_aarch64_qemu.sh` | the static embedded Shipped baseline (the `embedded_baseline_static` check, cross-built); its nested build persists under `~/.cache/blasius/baseline/aarch64-embedded` |
| `tests/fortran/run_aarch64_qemu.sh build/default/_deps/blasius_ref_lapack-src` | the Fortran entry points |
| `tests/dropin/run_aarch64_qemu.sh <aarch64 baseline>` | the drop-in libraries, with the NumPy and SciPy wheels |
| `tools/ci/lapack_aarch64_flang.sh`, `tools/ci/lapack_aarch64.sh` | the Shipped baseline and its LAPACK gate (below) |

The Shipped baseline and the [LAPACK gate](#lapack-test-suite-gate):

- **Fortran with Flang (the default):** `tools/ci/aarch64_llvm_setup.sh
  <dir> <llvm-project source>` builds, once, a cross toolchain from the host's
  clang and Flang (a Debian trixie sysroot, an aarch64 `flang-rt` and
  compiler-rt builtins built from the llvm-project source the host Flang came
  from, wrappers and a toolchain file). `tools/ci/lapack_aarch64_flang.sh
  <dir>/aarch64-llvm.cmake <build dir>` then builds both widths and runs the
  baseline tests and the gate under `qemu-aarch64-static`, against
  `known_failures/linux-aarch64/fortran_flang.txt`. That list comes from qemu
  runs; a native arm64 gate run must confirm it before the first release.
- **C_LAPACK:** `tools/ci/baseline_aarch64.sh` then
  `tools/ci/lapack_aarch64.sh` (gcc cross build in a container, gfortran
  drivers, run under `qemu-aarch64-static`), against
  `known_failures/linux-aarch64/c_lapack.txt`.

## macOS

BLASius is tested on one Intel Mac (macOS 15.8.5). It has not been run on Apple Silicon.
[ADOPTING.md](ADOPTING.md#10-macos) lists what macOS lacks for users. For a developer:

```sh
cmake -B build -G Ninja -DBLASIUS_TESTS=ON
cmake --build build -j4                              # -j: your physical cores
ctest --test-dir build -j4 --output-on-failure -LE 'lint|slow|python'
```

- **No Fortran compiler is needed.** The Shipped baseline builds OpenBLAS's C_LAPACK. gfortran is
  used for the tests of the Fortran names and modules, if configure finds one.
- **Providers in the tests** are the Shipped baseline, Accelerate, OpenBLAS from Homebrew and
  fixtures. oneMKL is supported on Linux only, and AOCL has no macOS build.
- **Python 3.11 or newer** is needed for `docs.style` and `docs.examples_covered`. macOS's own
  `/usr/bin/python3` is older, so configure looks for Homebrew's, and leaves these tests out without one.
- **Not registered there,** because they read or build ELF files or preload with `LD_PRELOAD`: the
  provider isolation, drop-in, coexistence, configuration-file and allocator tests, the LAPACK gate
  and its Fortran checks, and the wheel tests in docker. Static registration has one kind of test,
  that it is refused with an error.
- **The label `macos-release`** marks the tests that exist only there: the `.tbd` shim with Apple's
  linker, the C++ wrapper's 64-bit pointers and two [Consumer stand-ins](CONSUMER_STANDINS.md).

Release checks on Apple Silicon (not run yet): an arm64 baseline builds with `TARGET=ARMV8` and reports
`MAX_THREADS=64` from the renamed `openblas_get_config` (by hand:
`blasius_baseline_build_flags` is Linux-only); and
`BLASIUS_BASELINE_THREADING=openmp` with Apple clang and no `libomp` fails
configure with the `brew install libomp` remedy, then builds once
`-DOpenMP_ROOT=$(brew --prefix libomp)` is given.

[WHEELS.md](WHEELS.md#release-checks) has the release checks of the wheels.

## The oldest supported CMake

BLASius builds with CMake 3.24 and later. A newer CMake accepts commands and settings that 3.24
rejects, so test a change to the build files with 3.24 too. Give the test suite a 3.24 program, and
`cmake_floor_configures` configures BLASius with it, without a baseline:

```sh
python3 -m venv ~/cmake-3.24 && ~/cmake-3.24/bin/pip install 'cmake==3.24.*'
cmake --preset default -DBLASIUS_TEST_CMAKE_FLOOR=$HOME/cmake-3.24/bin/cmake
ctest --test-dir build/default -R cmake_floor_configures --output-on-failure
```

Without the option the test isn't registered.
