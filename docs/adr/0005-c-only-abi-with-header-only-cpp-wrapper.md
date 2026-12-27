---
status: accepted
---

# C-only ABI with a header-only C++ wrapper

BLASius ships as one library, `libblasius`, with default-hidden visibility, as CMake target `BLASius::blasius`. The standard-name libraries beside it are ADR 0002's. The library exports a **C ABI only**, an hourglass: Consumers built with different toolchains and C++ standard libraries share one copy of `libblasius` in a process. Where the host tooling is already C++, the recommended API is a header-only C++20 wrapper over that C ABI.

## C API rules

These apply to control, introspection, threads and sparse. CBLAS and LAPACKE stay raw, because their specs fix them.

- Opaque handles.
- Status returns on anything that can fail, `blasius_set_num_threads` included.
- Output buffers carry a capacity and report the size needed. Constant strings with static lifetime may return `const char*`.
- No exception crosses the ABI: everything is caught and converted to a status.
- Exceptions to the rules: symbol lookup returns a generic function pointer, and the sparse create functions keep raw array pointers (ADR 0015).
- There is no `struct_size` rule, because the ABI may break at each 0.x minor.
- **Enums.** The public C enums have a fixed `int` underlying type under C++, so an enum argument may carry any `int`. A call that returns a status answers a value outside its enum with `BLASIUS_STATUS_BAD_VALUE`; a sparse call returns `BLASIUS_SPARSE_INVALID_ARG`.

## C++ defines the ABI; the C headers are generated

BLASius's own public types and functions are defined in C++, with language features the compiler checks. The C headers are the interoperability surface for C and other languages: they are derived from the C++ and are never the primary definition. C idioms (`typedef`, macros) appear only where C needs them.

- **Where the C++ lives.** `include/blasius/abi/<x>.hpp`, one per generated C header `blasius_<x>.h`, in namespace `blasius::abi` (the library's internal types live in `blasius`). Each holds the enums as `enum class … : int` with the C values, the structs, the opaque handle and callback aliases, `constexpr int` constants, and the `extern "C"` functions with C++ parameter types. They are C++20, like all of BLASius, so a C++ program that includes the C headers needs C++20 too. The library defines its entry points with these types, and `blasius.hpp` brings the enums into `blasius` and uses them directly, with no casts to and from C enums.
- **Mechanism.** Two interchangeable generators print the C headers, byte for byte the same: a C++26 static-reflection program (`tools/gen_c_headers.cpp`), built when the compiler supports reflection (GCC 16 with `-freflection`), and a libclang program (`tools/gen_c_headers.py`, libclang pinned in the repo `.venv`) for every other compiler. Doc comments are copied from the C++ source. The outputs are committed with a "generated, do not edit" banner. `codegen.c_headers_paths_agree` runs both paths where both exist; `lint.codegen` regenerates and fails on drift.
- **Names.** A fixed rule: `blasius::abi::width` is `blasius_width`, and enumerator `lp64` is `BLASIUS_WIDTH_LP64` (a trailing `_`, as in `auto_`, is dropped). Overrides declared next to the C++ definition keep established C names: `c_enumerator_prefix(E)` for the six enums whose constants drop or change the type word (`BLASIUS_DENSE_LP64`, `BLASIUS_SPARSE_OK`, `BLASIUS_SHADOW_LATE`, `BLASIUS_LOG_ERROR`), and `c_type(T S::*)` for the two `uint64_t` fields, which reflection cannot tell from `size_t`.
- **C names under C++.** Under C++ a generated C header includes its abi header and makes the C names refer to the C++ definitions (`using blasius_status = ::blasius::abi::status;`), so C, C++ and the library share one set of declarations. A C enumerator name is a `blasius::abi::c_enumerator` constant: it converts to its enum and, as a C enumerator does, to `int`, so C++ code that compares a LAPACKE `info` with `BLASIUS_LAPACK_INFO_UNSERVED` or indexes with `BLASIUS_WIDTH_LP64` compiles. The C++ names (`blasius::status::ok`) stay scoped.
- The raw CBLAS and LAPACKE surfaces keep their upstream-derived tables (ADR 0012).

How to change the C API: `docs/DEVELOPMENT.md`, "The public C headers".

## The C++ wrapper

C++20, `std::span` and `std::string_view`, RAII sparse handles, `[[nodiscard]]` status returns, no exceptions. It is usable under `-fno-exceptions`.

- **LAPACKE `info`.** `blasius::lapack_info_result(info)` wraps any raw LAPACKE return and decodes it through the C classifier `blasius_lapack_info_classify`, so the reserved band (ADR 0008) has one source of truth. It returns `expected<lapack_ran<I>, lapack_failure<I>>` in the caller's own integer type `I`. Failures (`illegal_argument`, `out_of_memory`, `unserved`, `unknown_blasius`) are the error, and `ok` and `numerical` are the value, so `if (!r)` means the call failed and a positive `info` never reads as plain success. The kind enum `lapack_info_kind` is the C `blasius_lapack_info_kind`.
- There are no generated typed LAPACKE calls in the wrapper.

**Behind the hourglass.** Provider load (explicit, environment, Default search), thread control per width, the thread-control kind and provider presence are reached through the C functions. The dispatch table's capabilities are kept, but no C++ class is exported. Independent dispatch tables and a reset stay internal, for tests.

## Symbol lookup

Spec lookup (`blasius_lookup`; in C++ `blasius::lookup`, typed through `symbol::as<Sig>()` or `lookup<Sig>`) returns what dispatch would call now: the native routine, an Adapter entry, or the Baseline provider's routine for a Gap. On a Slot that has not resolved yet, a lookup runs first-use resolution, as a call would. Named lookup (`blasius_lookup_named`) does the same against a named provider, prepared as a Swap would but not published. Raw lookup (`blasius_lookup_raw`) returns the provider's verbatim symbol, or a not-found status.

A returned pointer is pinned to the provider that was current at lookup, does not follow Swap, and is valid for the process lifetime. That is documented, because it is the route for skipping dispatch overhead. Calls through a looked-up pointer skip the per-thread re-apply of the requested thread count.

## Pinned Adapter entries

A routine served through an Adapter (the LAPACKE Adapter, or the CBLAS Adapter of ADR 0012) has a **composite entry** in the provider's table, which reads the Active table at entry and so follows Swap (ADR 0009). A spec or named lookup whose answer would be that composite returns a **pinned Adapter entry** instead, at both widths. That includes an Adapter-served Gap on the Baseline provider (ADR 0008).

- **Entries.** One entry is pre-compiled per (slot, routine, width), as `Pinned<R, W, Slot>::entry`, a class template over the generated signature `SignatureAt<R, W>` (`src/mgr/generated/dense_signatures.hpp`) and the slot. Its body binds its slot's Fortran table to the calling thread and calls the Adapter. Composite entries are the same kind of template, `Composite<R, W>::entry`. Each slot is its own source file, generated by CMake and instantiating that one slot, so compiler memory per file stays flat whatever the slot count, and the slots build in parallel.
- **How the tables are filled.** The composite table is filled by a pack expansion in its static's initializer itself, a template lambda called with `std::make_index_sequence`, so every store is visible there and Clang folds the table into initialized data. A slot's table is filled by `Fill<Slot, std::index_sequence<I...>>::fill(PinnedSlotEntries&)`, a static member marked `[[gnu::noinline, gnu::cold]]` and excluded from sanitizers, as one pack expansion in one function. Both expansions store into a dummy array, because a comma fold over 2625 routines exceeds Clang's bracket depth. The signature header is written as full specializations, so naming all 5250 (routine, width) pairs adds about 15 MB (GCC) and 22 MB (Clang) to including it.
- **Pool.** Compiled in is the default form, in every build, shared and static, so a fully static `libblasius.a` needs no `dlopen` for pinned lookups. Each index width has K compiled-in slots, numbered 0…K−1, set by the CMake option `BLASIUS_ADAPTER_PIN_SLOTS`. The default is 2, which wheels and the sdist ship. The value must be a non-negative integer no larger than 64, checked at configure time with a hard error otherwise. 0 builds no pinned entries and costs no code. Each slot costs about 1.3 MB of code across both widths, unwind tables included (GCC `-O2`, x86_64). The option is ignored, with a status message, when the Adapters aren't built.
- **Cap.** The slot table holds 64 slots per width at run time, whatever K is. Compiled-in slots take 0…K−1; slots registered later take the numbers after them, up to the cap. `blasius_get_build_info` reports the compiled-in count, the slots used per width and the cap.
- **Runtime pin libraries.** The configuration field `adapter_pin_libs = <path>,<path>`, from every source with the normal precedence (typed `set_`/`default_` pairs in C, C++ and Python, `BLASIUS_ADAPTER_PIN_LIBS`, `blasius.toml`, and `blasius_explain`), names shared libraries that each add one slot of pinned entries, for both Surfaces and both widths, after the compiled-in ones. The field adds and never removes. A library is `dlopen`ed (never eagerly) when a lookup finds no free slot and the table has room, in list order, once per path; its slot takes the next number. A pin library is built from the same per-slot source as a compiled-in slot, with the slot number given at load instead of compiled in, and it needs no link against `libblasius`: it exports one function, which reports its build, and `libblasius` lends it the two calls an entry makes (bind a Fortran table to the calling thread, and put it back). A path that can't be opened, or has no such function, is skipped with one Warning. A static `libblasius.a` ignores the field, with one Warning.
- **User build interface and static registration.** The installed CMake package provides `blasius_add_adapter_pin_library(<target> [STATIC])`, which builds a pin library from sources BLASius installs under the `BLASius_Development` component (the per-slot source, its private headers, both generated routine tables, the generated dense routine enumeration and signatures), and compiles in the package's version and table hash. Without `STATIC` it is a shared pin library for `adapter_pin_libs`. With `STATIC` it is an archive linked into a program beside a static `libblasius.a`, and it registers itself at link time by the ADR 0003 pattern: each pin object puts one descriptor in the linker section `blasius_pins`, and `libblasius` walks the section at the first lookup that needs a slot. No configuration, no `dlopen` and no constructor are involved. Those slots take the numbers after the compiled-in ones and before runtime libraries', under the same cap and the same exact-build check; a mismatched archive is skipped with one Warning. Because a pin archive has no referrer, the target links it whole-archive. A shared `libblasius` never sees a program's section, so the static route needs a static `libblasius.a`. A program links one pin archive, since the archive's entries share one copy of the per-slot code. The section walk is ELF-only.
- **Exact-build check.** A pin library reports the full BLASius version and a hash of the generated files its entries are compiled from, and `libblasius` accepts it only when both equal its own. Otherwise it is skipped with one Warning naming both versions and both hashes, and the lookup falls back to `BLASIUS_STATUS_UNSUPPORTED` as for a full pool. The hash is the SHA-256 of the SHA-256 digests of the CBLAS table, the LAPACKE table and `dense_signatures.hpp` (`cmake/BlasiusPinTableHash.cmake`).
- **Slot identity.** The identity is (resolved library path, Fortran Symbol mangling, Fortran return convention, width), not one Swap's table, since a provider may be prepared in more than one table. A slot is assigned, thread-safely, on the first Adapter-route lookup of an identity. It keeps the first Fortran table prepared for that identity for the process lifetime. A later lookup of the same identity, after a Swap back or through a named lookup, reuses the slot and returns the same pointer.
- **Full pool.** When every slot at the width holds another identity, or the build has 0 slots, the lookup returns `BLASIUS_STATUS_UNSUPPORTED` with no pointer. BLASius logs one Warning per process through the log sink, naming the provider and the limit, or saying that the build has 0 slots. Calls through the stubs are unaffected.

## Python binds through nanobind

The extension module binds the header-only C++ wrapper, so the Python API mirrors the C++ one and is type-checked at build time. It is built with nanobind's stable ABI and tagged `cp312-abi3-<platform>` (Python 3.12 or later), plus one free-threaded wheel per free-threaded CPython the wheel build supports (`cp314-cp314t-<platform>`). The module is one more Consumer of the C ABI and links `libblasius.so.0.N` dynamically, so there is still one instance per process. `import blasius` loads `libblasius` as the extension module's `DT_NEEDED` dependency, with a relative rpath and `RTLD_LOCAL`, so plain `cblas_*` names stay out of global scope. A Consumer extension imported afterwards matches it by SONAME or install name.

## Package forms

Binary `blasius` wheels on PyPI, a PyPI sdist, a CMake package (`install` plus `find_package(BLASius)`, or FetchContent / `add_subdirectory`), and pkg-config files for meson and other non-CMake builds. Wheels are built for `manylinux_2_28` x86_64 and aarch64, and the wheel build also targets macOS arm64 15.0 or later; macOS wheels have been built and checked on an Intel Mac (macOS 15.8.5), not on Apple Silicon. The sdist fetches the pinned OpenBLAS at build time (ADR 0006). Static linking is CMake-only and never goes into a wheel.

## Versioning

While BLASius is at 0.x, the SONAME tracks the minor and the ABI may break at each minor:

- ELF: SONAME `libblasius.so.0.N`. A CMake install ships the real file `libblasius.so.0.N.P` with its symlinks; a wheel ships one real file named after the SONAME.
- Mach-O: install name `@rpath/libblasius.0.N.dylib`, with `-current_version 0.N.P` and `-compatibility_version 0.N.0`.
- `libblasius_override` (ADR 0002) is versioned in lockstep.
- Consumers pin `blasius>=0.N.P,<0.(N+1)`, where P is the lowest patch they need. `BLASiusConfigVersion.cmake` uses CMake's `SameMinorVersion`.
- There are no run-time version checks: the SONAME rejects a different minor, and a patch doesn't change the ABI. `blasius_version()` and `blasius.__version__` are diagnostics only. The one exception is the exact-build check of a pin library (above): a pin library holds code compiled from `libblasius`'s own generated tables, so it is accepted only from the same full version and the same table hash.
- Between releases the version is the next one with `-dev` (`0.2.0-dev`; pip writes `0.2.0.dev0`), and the SONAME already carries the new minor. `CMakeLists.txt` states it; it is not derived from git tags, because a tag says what was released, not which minor comes next, and a source archive has no tags. `blasius_version()`, `blasius.__version__` and the pkg-config files have the mark. CMake's package version is numbers only, so a development build satisfies `find_package(BLASius 0.2)`, and `BLASIUS_VERSION_FULL` has the mark. A pin library from a development build is refused by the release, and the other way round.
- Two Consumers built against different minors can't be installed together at 0.x. Under pip that is a resolver conflict. Standard SemVer starts at 1.0.

## Duplicate-instance guard

At load, each instance checks the environment variable `__BLASIUS_INSTANCE_<pid>` and, if it is absent, sets it to its own address and path. If another instance holds it, BLASius logs one Warning naming both paths and saying that Swap and configuration in one instance don't reach the other. The pid in the key keeps exec'd children from false positives, and a record counts only when the path it names is mapped in this process.

## Consumer linking

- **A Consumer wheel built against BLASius** puts `blasius` in `build-system.requires` and `dependencies`, finds it with `find_package(BLASius)` through `blasius.get_cmake_dir()` (or pkg-config through `get_pkgconfig_dir()`), gives its binaries a wheel-relative rpath, and excludes `libblasius` during wheel repair.
- **A Consumer that links generated code at run time** (a JIT compiler) links each program with `get_library()` plus an rpath, or `-L<get_lib_dir()> -lblasius` plus the same rpath.
- Either way the Consumer links `libblasius` dynamically (`DT_NEEDED`) and leaves provider choice to BLASius configuration instead of opening a provider itself.
- The locating contract is `get_cmake_dir`, `get_include_dir`, `get_lib_dir`, `get_library` and `get_pkgconfig_dir`. The CMake target links by full path (`IMPORTED_LOCATION`).
- The CMake package provides `blasius_wheel_rpath(<target> INSTALL_DIR <path relative to site-packages>)`. It computes the rpath for ELF (`$ORIGIN/…/blasius/lib`) and Mach-O (`@loader_path/…/blasius/lib`) and fails at configure time if the rpath would escape site-packages, because auditwheel silently drops such an rpath.
- Repair flags are a documented requirement, not tooling: auditwheel `--exclude libblasius.so.0.N`; delocate `--exclude libblasius` plus the BLASius lib dir on `DYLD_LIBRARY_PATH` or `--ignore-missing-dependencies`. Without them each Consumer wheel vendors a private, renamed copy, and the process silently gets two instances.
- FetchContent and `add_subdirectory` are for development and non-Python Consumers. Python wheels consume the `blasius` wheel.

## `-lblasius` shims

In a wheel layout the lib dir holds only the versioned file, so plain `-lblasius` fails on every linker. A shim ships next to the versioned library, in the wheel and in the CMake install:

- ELF: `libblasius.so` is a GNU linker script holding `INPUT(libblasius.so.0.N)` with a relative name. bfd, gold and lld resolve it from the script's own directory, and it survives `auditwheel repair` and `pip install --target` unchanged.
- Mach-O: `libblasius.tbd` is a text stub generated from the built dylib (`llvm-readtapi --stubify` or `xcrun tapi stubify`, TBD v4 by default), with the same install name, export set and architectures.
- Neither shim is loadable, so the versioned file stays the only real copy. A build check fails on a stale shim. The SONAME or install name must always be set, or a full-path ELF link would write the build path into `DT_NEEDED`.

## Static and embedded builds

The exported static target hides BLASius symbols from the Consumer's own shared library (`--exclude-libs` on ELF, `-hidden-l` on Mach-O). One static Consumer per process is documented. A dedicated option `BLASIUS_SHARED` (default `ON`) ignores a parent project's `BUILD_SHARED_LIBS`, so a parent can't silently make `libblasius` static.

## Loading

No provider opens until first use. An optional eager load, `blasius_load_all()`, `blasius.load_all()` or the config field `load = lazy | eager` (default `lazy`), opens every configured Slot (one whose `provider` or `baseline` some source states): its Active provider and its Baseline provider, never every provider discoverable on the machine. `load = eager` runs that load at the first BLASius call, in every language. `import blasius` reads no configuration and opens no provider, and nothing runs in a library constructor. The cost of an eager load is idle thread pools for both widths from startup.

## Considered options

- **Exporting a C++ dispatch class.** Consumers with different toolchains and C++ standard libraries share one `libblasius`, so a C++ ABI would tie them together, and a Consumer that declares its own C prototypes could not use it.
- **Hand-written C headers as the definition, mirrored by `blasius.hpp`.** The two copies drift, and the C enums needed a compatibility macro so C++ readers could use them.
- **Python through `ctypes`.** Hand-written prototypes are a second, unchecked copy of the C header. A drift corrupts memory silently instead of failing the build.
- **Python through pybind11.** It can't target the stable ABI.
- **A `struct_size` rule for option structs.** Unnecessary while the ABI may break at each 0.x minor.
- **A shared-memory segment for the duplicate-instance guard.** `shm_open` can leak segments on a crash. The environment variable's weakness is that `setenv` at load isn't thread-safe against a concurrent `getenv`, and that is accepted.
- **An abort option for the guard.** Two instances work as long as each Consumer uses only its own, so aborting would kill working processes; the Warning names both paths.
- **A conda package.** Neither binding pattern needs one: conda users install the Consumers' wheels with pip and would install a `blasius` wheel the same way. A conda build would also drop the Shipped baseline (`BLASIUS_BASELINE_LINK=none`) and its rename-and-localize isolation: conda-forge's ILP64 OpenBLAS leaves 13,206 internal names unsuffixed and interposable.
- **Independent dispatch tables and a reset in the public API.** They contradict one state per process, and a reset is unsafe mid-call and contradicts retained providers. A component that wants a private provider must `dlopen` it itself.
- **Linking Consumers by plain `-lblasius` with no shim.** It fails on every linker in the wheel layout.
- **Refusing lookups of Adapter routes** (`BLASIUS_STATUS_UNSUPPORTED`). A Consumer on Accelerate could never skip dispatch for LAPACKE, and a fixed-numerics named lookup of a provider that isn't Active would be impossible.
- **Returning the composite entry from a lookup of an Adapter route.** It follows Swap, so it breaks pinning, and a named lookup would still have to refuse unless the named provider is Active.
- **A `(fn, token)` pair with a bind API**, where the Consumer binds the provider's table around its calls. It changes the API shape, and a missed bind runs the call on the wrong provider.
- **All pinned slots in one source file.** Compiler memory grows with K, about 350 MB per slot, so K = 64 would need about 23 GB.
- **Pin libraries only, with no compiled-in slots** (a `separate | embedded` link option). A fully static `libblasius.a` could then serve no pinned lookup without `dlopen`.
- **Run-time trampolines** for pinned Adapter entries, sized at run time. The macOS hardened runtime blocks writable-then-executable code without a JIT entitlement, and macOS is where Accelerate needs the Adapter.
- **Expanding the entries from a preprocessor X-macro table.** The entries would be macro expansions the compiler can't check against a typed signature. Measured against it (GCC 16 and Clang 23, `-O2`, peak RSS as the median of three runs, `.text` as the sum of `.text*`), the templates over `SignatureAt` reach a peak compile memory per unit of GCC 0.86× (composite) and 0.75× (slot 0), and Clang 1.10× and 1.05×, with `.text` the same size in all four objects and the same size histogram of function symbols. The exported symbols and the ABI are unchanged; the longer internal names grow `.strtab` by 0.2 to 0.6 MB.
- **A signature header of partial specializations** (`Signature<R, Int>`). Each lookup tries all 2625 partial specializations: Clang's composite unit rose from 388 MB to 1065 MB (2.7×), and naming all 5250 pairs added about 455 MB (GCC) and 660 MB (Clang) to including the header.
- **Filling the composite table in a separate function.** Clang didn't inline it into the static's initializer, so it stopped folding the table into initialized data and filled it at run time: +73,592 bytes of `.text`.
- **Passing the index sequence to the slot's `fill` as an extra parameter.** GCC cloned `fill` (IPA-SRA) and dropped the zeroing of the fresh table.

## Consequences

- Every Consumer, in any language or toolchain, reaches BLASius through the same C functions that the Python module and the C++ wrapper use.
- Python caller attribution for configuration (ADR 0004) needs a private C entry point, because `dladdr` from inside the extension finds the extension module, not the calling Python module.
- The bindings hold no Python-side state beyond the log sinks, and every C-layer configuration and introspection call must be safe from concurrent threads, for free-threaded Python.
- Each wheel stays under PyPI's default 100 MB per-file limit; the Linux wheel checks measure every file against it. The Linux wheels pass `auditwheel show` for `manylinux_2_28` with both shims left byte-identical by repair.
- Linker behaviour was measured on Linux with GNU ld, gold and lld. Mach-O was cross-linked with `ld64.lld`, a proxy for Apple's linker. On an Intel Mac (macOS 15.8.5, ld-1167), Apple's linker accepts the `.tbd`, and the library, `blasius_wheel_rpath` and the shims survive `delocate-wheel`. **Not yet checked:** that `-hidden-l` hides the static target's symbols on Mach-O, and Apple Silicon.

Evidence: [Shipping a shared C library in a wheel for other wheels to link](../findings/shared-lib-wheel-linking.md), [Linker name for a versioned library in a wheel](../findings/linker-name.md), [Conda distribution for Consumers](../findings/conda-distribution.md), [Consumer call-shape patterns](../findings/consumer-call-patterns.md).
