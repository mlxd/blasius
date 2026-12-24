<!-- SPDX-License-Identifier: Apache-2.0 -->
# Consumer call-shape patterns

## Question

Python packages with compiled extensions reach a wheel-provided BLAS/LAPACK through two binding patterns:

- **linked**: a natively linked C++ kernels library that leaves CBLAS/LAPACKE names undefined, resolved through a dynamic link;
- **loaded**: a Python wheel's extension that opens the provider with `dlopen` and fetches Fortran routines with `dlsym`.

For one Consumer of each pattern, which routines do they call, with what index width, matrix layout and Symbol mangling? How do they find the provider at build time and at run time, and how do they share it when both are in one process? What does BLASius's C interface and loader contract have to cover for them to adopt it?

## System

- Static inspection only; no Consumer code was run.
- Each Consumer's source at one fixed revision, and its released wheels: `manylinux_2_28` x86_64 for both, macOS arm64 for both. The linked Consumer's macOS kernels library is a universal binary (arm64 and x86_64 slices).
- Provider wheels: scipy-openblas32 0.3.31.188.0 and 0.3.34.237.0, and NumPy 2.5.4 with its bundled scipy-openblas64 build.
- Tools: `readelf`, `nm`, `strings` and `llvm-otool` on the wheels' shared objects; the wheels' PyPI dependency metadata.

## Method

- **Call sites.** In each Consumer's source, every BLAS/LAPACK call: the routine, the declaration it compiles against (a system header or the Consumer's own prototypes), the integer type of each index argument, the layout argument, and how the symbol name is formed (a prefix macro, a hard-coded string). Also the build switches that compile each path in or out, and the wheel build scripts, to see which switches the shipped wheels set.
- **Build time.** How the build finds the provider's directory, what it bakes in (an rpath, a path macro), and the link flags it passes.
- **Run time.** The `dlopen` flags and the path each `dlopen` resolves through; how the linked Consumer's generated programs are linked and then loaded.
- **Wheels.** For every extension module and plugin library: undefined dynamic symbols, `DT_NEEDED`, `DT_RPATH`/`DT_RUNPATH`, Mach-O `LC_RPATH` and imported symbols, and `strings` for names fetched by `dlsym` and for library file names. The declared run-time dependencies from PyPI metadata.
- **Providers.** SONAME and the exported names of both scipy-openblas32 versions; the names and SONAME of NumPy's bundled ILP64 copy.

## Results

### linked: own prototypes, bound at link time

| Aspect | Finding |
|---|---|
| Library | A kernels library built as a Python extension (`abi3`) that links **no BLAS**. The Linux x86_64 wheel's copy has 44 undefined `scipy_cblas_*`/`scipy_LAPACKE_*` dynamic symbols |
| Declarations | Its own prototypes, with the CBLAS/LAPACKE enum values copied into the source; `lapack_int` is `int`. No `cblas.h` or `lapacke.h` is included |
| CBLAS (4) | `cblas_{s,d,c,z}trsm` |
| LAPACKE (40), high-level only, no `_work` | `{s,d,c,z}` × `getrf`, `geqrf`, `orgqr`/`ungqr`, `potrf`, `gesdd`, `syevd`/`heevd`, `geev`, `gees`, `gehrd`, `sytrd`/`hetrd` |
| Index width | LP64 throughout |
| Layout | Mostly `LAPACK_ROW_MAJOR`/`CblasRowMajor`; some kernels pass `CblasColMajor`. A provider must serve both |
| Symbol mangling | A compile-time prefix macro: `scipy_` everywhere except macOS arm64, where it is empty (plain names) |
| Binding mode | Dynamic link, made per generated program by a JIT compiler. It finds the provider package with `importlib.util.find_spec` plus a `lib*openblas*.so` glob, then links the program with `-L<dir> -Wl,-rpath,<dir> -l<provider> -l<kernels>`. Linux adds `-Wl,--disable-new-dtags` (a `DT_RPATH`, which the program's dependencies inherit) and `--no-as-needed` |
| Loading | Each program is loaded with `ctypes.CDLL`, so `RTLD_LOCAL`. The Consumer's runtime opens its plugin libraries with `RTLD_LAZY \| RTLD_NODELETE` on Linux and `RTLD_LAZY` on macOS, local scope in both |
| macOS arm64 | Links a bundled `liblapacke.3.dylib`: reference LAPACKE built over Accelerate. It exports 4817 symbols and imports Accelerate's LP64 `$NEWLAPACK` names, so Accelerate is the provider there, by dynamic link |
| Declared dependency | scipy-openblas32 at least 0.3.26 and below 0.3.33. 0.3.33 broke the Consumer's linear-algebra tests for a cause that was not identified |

One declaration does not match LAPACKE: the `?gees` select callback is declared `bool(*)(T, T)` where LAPACKE has `lapack_logical(*)(const T*, const T*)`. Every call passes a null `select`, so the mismatch never reaches a call, but a wrapper with strict signature checks flags the declaration.

### loaded: `dlopen` and `dlsym` at run time

| Aspect | Finding |
|---|---|
| Routines in the shipped wheels | Fortran `cheev_` and `zheev_` only, fetched by `dlsym` under the hard-coded names `scipy_cheev_` and `scipy_zheev_` |
| Arguments | All by pointer; integers are `int`, so LP64 |
| Call shape | The row-major input is transposed to column-major by hand; then a workspace query (`lwork = -1`) and the real call, with `jobz = 'V'`, `uplo = 'L'` |
| Caller | One path, which diagonalises a Hermitian matrix. Every CPU and GPU variant of the Consumer shares it, so a GPU build still needs a CPU LAPACK for this path |
| Build switch | Compiled only when a provider-enable macro is defined; otherwise the function aborts. Every shipped wheel defines it |
| Loader | A process-wide singleton calls `dlopen` once, with `RTLD_LAZY \| RTLD_NODELETE` (local scope). Development builds bake an absolute directory into a path macro and open `<dir>/libscipy_openblas.{so,dylib,dll}`. Wheel builds leave the macro empty and open the bare file name, which resolves through the object's own rpath `$ORIGIN/../scipy_openblas32/lib` (`@loader_path/../scipy_openblas32/lib` on macOS). The file name is hard-coded |
| Wheels | No `DT_NEEDED` on any BLAS and no undefined BLAS/LAPACK dynamic symbols. `strings` finds `scipy_cheev_`, `scipy_zheev_` and `libscipy_openblas.so` in the Python module and in the plugin library the same wheel ships for the linked Consumer's runtime |
| Declared dependency | scipy-openblas32 at least 0.3.26, as a run-time dependency. It is not vendored: wheel repair cannot see a `dlopen` target |
| Opt-in BLAS path | Off in every shipped wheel: `cblas_{c,z}dotc_sub` and `cblas_{c,z}axpy` under plain names, linked, with a `size_t` length passed into CBLAS's `int` (LP64 assumed). The build finds MKL first, then a generic CBLAS |
| GPU variants | Use the GPU vendor's BLAS and solver libraries, a separate Backend |

### Both patterns in one process

- **Linux: one instance.** The loaded Consumer's `dlopen` of the bare name through `$ORIGIN/../scipy_openblas32/lib`, and the linked Consumer's program `DT_NEEDED` through an absolute rpath to the same directory, both reach `libscipy_openblas.so` with SONAME `libscipy_openblas.so`. glibc deduplicates by SONAME, so the process holds one scipy-openblas32 instance shared by both. The loaded Consumer's plugin, opened by the linked Consumer's runtime, takes the same path.
- **Version coupling.** pip must pick one scipy-openblas32 that satisfies both declared ranges; the tighter upper bound wins.
- **macOS arm64: two providers.** The loaded Consumer opens scipy-openblas32 for `?heev_`, while the linked Consumer's programs call Accelerate through the LAPACKE shim. The names are disjoint (`scipy_*` against plain), so they do not clash.
- **NumPy.** NumPy 2.5.4 bundles `numpy.libs/libscipy_openblas64_-<hash>.so`, an ILP64 build with names such as `scipy_cblas_dgemm64_` and `scipy_zheev_64_` and a hashed SONAME. It cannot collide with the LP64 `scipy_*` names.
- **Thread control.** Neither Consumer calls a BLAS thread-control function such as `scipy_openblas_set_num_threads`; their own threading is separate.
- **Provider exports.** scipy-openblas32 0.3.33 and later stopped exporting about 6100 internal kernel symbols (`blas_*`, `*gemm_kernel*`, …). The public `scipy_cblas_*`, `scipy_LAPACKE_*`, `scipy_*_` and `scipy_openblas_*` surface is the same in 0.3.31.188.0 and 0.3.34.237.0.

## Conclusion

- **A C-only interface covers the linked pattern**: 4 CBLAS and 40 high-level LAPACKE routines, LP64, in both layouts. The high-level LAPACKE entries allocate their own workspace inside the provider, so the interface needs them and not only the `_work` level.
- **It does not cover the loaded pattern's shipped calls.** Fortran `cheev_`/`zheev_` have no C name. Either the interface exports Fortran `?heev_`, or the loaded pattern moves to LAPACKE. `LAPACKE_?heev_work` in `LAPACK_COL_MAJOR` keeps its workspace query, its buffers and its column-major layout, so the move is small.
- **Every call is LP64.** Neither pattern needs ILP64, though an ILP64 provider (NumPy's) shares the process.
- **Both patterns hard-code the provider's Symbol mangling** (the `scipy_` prefix) **and its file name**. Adopting BLASius replaces both with BLASius's exported names and library.
- **The loader contract has to give** the loaded pattern a wheel-relative rpath (`$ORIGIN/../<package>/lib`), the linked pattern a library directory that Python can discover and pass to `-L` and `-rpath`, and both one SONAME, so that they share one libblasius instance.
- **On macOS arm64 the linked pattern's provider is Accelerate**, so the per-platform Baseline provider and Default search have to allow for it.

## Limits

- **Static only.** The single shared instance on Linux is inferred from the ELF metadata and glibc's loader rules; it was not run. No Consumer program was built or loaded.
- One revision of each Consumer and one release of each wheel were read. Later releases can change routines, bounds or flags.
- **Not investigated:** the cause of the test failure that put the upper bound below scipy-openblas32 0.3.33; an earlier unexplained shared-library conflict when OpenBLAS and the Accelerate LAPACKE shim were linked into one program on macOS, after which the linked Consumer stopped doing that.
- Windows wheels were not inspected.

## Used by

- [ADR 0010: v1 exports no Fortran-style names](../adr/0010-v1-exports-no-fortran-style-names.md)
- [Consumer stand-ins](../CONSUMER_STANDINS.md), which model the two patterns in `tests/consumers/`
- [Adopting BLASius in a Consumer](../ADOPTING.md), its moves to the exported names and away from Fortran-name calls
