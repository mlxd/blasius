<!-- SPDX-License-Identifier: Apache-2.0 -->
# Allocator testing

This page is for contributors who run the tests under another `malloc`, or who add a test that should. BLASius must work under tcmalloc, jemalloc, mimalloc and custom allocators (ADR 0001 ruled out `RTLD_DEEPBIND` for this reason). Two test-only pieces back that up. Both live in `tests/alloc/`, build only with `-DBLASIUS_TESTS=ON`, and are never installed.

- The **test allocator**: an interposing `malloc` family that is strict about ownership and counts per library.
- The **allocator matrix**: a CMake function that runs a test executable under glibc, the test allocator and, optionally, pinned builds of tcmalloc, jemalloc and mimalloc.

Linux only: both rely on `LD_PRELOAD`, and there is no macOS equivalent.

## Running the matrix

The default build has the matrix for glibc and the test allocator, and the default tests run it:

```sh
ctest --test-dir build/default -j8 -L alloc:        # the whole matrix
ctest --test-dir build/default -L alloc:testalloc   # one allocator
ctest --test-dir build/default -L alloc_unit        # the test allocator's own unit tests
```

Each allocator also has an `alloc:<allocator>:active` check that fails if `malloc` does not resolve to that allocator, so a dropped preload cannot silently run the matrix on glibc. Matrix tests depend on that check through a CTest fixture.

## Enabling the third-party allocators

glibc and the in-tree allocator need nothing. For the other three:

```sh
cmake --preset default -DBLASIUS_ALLOC_MATRIX=ON
taskset -c 0-7 cmake --build --preset default
taskset -c 0-7 ctest --test-dir build/default -j8 -L alloc:
```

With `BLASIUS_ALLOC_MATRIX=OFF` (the default) nothing is downloaded. When ON, the sources are fetched at build time (not configure time) into `BLASIUS_ALLOC_DOWNLOAD_DIR` (default `<build>/alloc-downloads`; point it at a shared directory to reuse archives across build trees) and built with ExternalProject under `<build>/alloc-ext`. `BLASIUS_ALLOC_BUILD_JOBS` defaults to the physical core count.

| Allocator | Version | Licence | Library preloaded |
|---|---|---|---|
| mimalloc | v3.6.1 | MIT | `libmimalloc.so` |
| jemalloc | 5.4.0 | BSD-2-Clause | `libjemalloc.so` |
| tcmalloc (gperftools) | 2.19.3 | BSD-3-Clause | `libtcmalloc_minimal.so` |

Each is pinned by release archive URL and SHA-256 in `tests/alloc/FetchAllocators.cmake`. To bump one, change the URL, download it, and put `sha256sum` of the archive in `URL_HASH`.

## Opting a test in

One line after the test target is defined:

```cmake
blasius_add_alloc_matrix(TARGET my_tests)
```

Options: `NAME <n>` (default: the target name), `ARGS ...`, `WORKING_DIRECTORY <dir>`, `ENVIRONMENT VAR=value ...`, `ALLOCATORS <a>...` (default: every enabled allocator), `SKIP_RETURN_CODE <n>`.

Each allocator gives one CTest test `alloc:<allocator>:<name>` with labels `alloc` and `alloc:<allocator>`.

The matrix runs the whole executable once per allocator. `blasius_mgr_tests`, `blasius_sparse_tests`, the provider-isolation pipeline fixtures (`tests/isolation/`) and three static-registration tests (`tests/static_reg/`) are in it.

## Sanitizers

Allocator preloads do not combine with ASan or TSan. Configure sanitizer builds as their own build trees, with `-fsanitize=...` in `CMAKE_C_FLAGS`/`CMAKE_CXX_FLAGS` (or the linker flags). When CMake sees `-fsanitize` there, it skips the whole of `tests/alloc` (allocator, unit tests, matrix, downloads) and prints `Allocator tests disabled`. `blasius_add_alloc_matrix` then does nothing.

## Death tests and core dumps

A test that aborts on purpose must not leave a core dump: on systemd machines each dump is piped to `systemd-coredump`, which can take minutes and still lets the test pass. `tests/blasius_test_nocore.h` provides `blasius_test_no_core_dumps()` (C and C++, header-only), which sets `RLIMIT_CORE` to 0 and clears `PR_SET_DUMPABLE`. Call it first thing in any process that is expected to abort or crash (the forked child of a death test, a crash fixture's `main`). `ta_probe` does this in `abort_case`. Driver scripts that run crash fixtures under qemu or docker also run `ulimit -c 0` (or `docker run --ulimit core=0`). To check a run: `coredumpctl list --since '<start>'` must list nothing new.

## The test allocator

`libblasius_test_alloc.so` is preloaded with `LD_PRELOAD`. It never forwards to glibc: it carves blocks out of one `mmap` reservation, each with a 64-byte header, and falls back to a fixed static arena if the reservation fails.

- **Ownership.** `free`, `realloc` and `malloc_usable_size` of a pointer that is outside its arena, not a block start, or already freed abort with a message such as `BLASius test allocator: foreign free (...): pointer 0x... released by library /path/libfoo.so (in sym)`. The library is found with `dladdr` on the return address.
- **Counters per library** (the library that made the call): allocations, frees, bytes requested and freed, frees of another library's block (`cross_frees`), and live blocks and bytes by allocating library.
- **Environment knobs**, read at load:

  | Variable | Effect |
  |---|---|
  | `BLASIUS_TA_MISALIGN=<k>` | `malloc`, `calloc` and `realloc` results satisfy `ptr % 64 == k` (`k` a multiple of 16, below 64). Calls with an explicit alignment stay exact. Catches code that assumes 32- or 64-byte alignment from plain `malloc`. |
  | `BLASIUS_TA_POISON=1` | Freed blocks are filled with `0xDD`. |
  | `BLASIUS_TA_FAIL_NTH=<n>` | The n-th allocation fails: NULL with `ENOMEM` (`posix_memalign` returns `ENOMEM`). One shot. |
  | `BLASIUS_TA_FAIL_LIB=<s>` | Count only calls from libraries whose file name contains `<s>`. Without it every call counts, including process start-up, so the n-th allocation is not reproducible. |

- `realloc` always moves a non-empty block, so a stale pointer to the old block shows up (with poison on, as `0xDD`).
- Entry points: `malloc`, `free`, `calloc`, `realloc`, `reallocarray`, `posix_memalign`, `aligned_alloc`, `memalign`, `valloc`, `pvalloc`, `malloc_usable_size`.

A test program reads counters and arms failures through `tests/alloc/blasius_test_alloc.h`. Its functions are weak references, so the program still links without the allocator; guard with `blasius_ta_active()`:

```c
#include "blasius_test_alloc.h"
if (blasius_ta_active()) {
    blasius_ta_libstats s;
    blasius_ta_find("libopenblas", &s);          /* by file name substring */
    blasius_ta_fail_nth(3, "libopenblas");       /* 3rd allocation by that library fails */
}
```

### Self-recursion

The allocator calls nothing that allocates. `dladdr` can, so a thread-local guard sends any nested call to an uncounted `[internal]` bucket and skips the lookup. Lookups are cached per return address.

### Limits to know about

- Load it with `LD_PRELOAD` only. The guard uses the initial-exec TLS model, which a later `dlopen` of the allocator cannot satisfy.
- A call is attributed to the library holding the return address. A tail call (`return malloc(n);` compiled as a jump) hands the caller's address to the allocator and misattributes the call. The unit-test helper library is built without sibling-call optimisation for this reason.
- A library unloaded and replaced at the same address keeps its old attribution. Providers are opened with `RTLD_NODELETE`, so this does not arise in the BLASius tests.
- The arena is virtual address space (up to 64 GiB, reserved with `MAP_NORESERVE`); memory is committed on use and freed blocks are reused by size class, never returned to the OS.
