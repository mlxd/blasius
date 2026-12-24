<!-- SPDX-License-Identifier: Apache-2.0 -->
# AOCL as a provider

## Question

What does AMD's AOCL expose as a provider on Linux x86_64? Which libraries carry CBLAS and LAPACKE, under which names in each integer width, how are its threads controlled, where does each install channel put the libraries, and can they be fetched without interaction?

## System

- Linux x86_64, AMD Zen 3, 8 physical cores (16 hardware threads).
- AOCL 5.3 binaries: AMD's AOCC-built `libblis-mt` and `libflame` vendored in the PyPI `aoclda` 5.3.0.1 wheel (`manylinux_2_28`).
- conda-forge `aocl-blas`, `aocl-lapack` and `aocl-utils` 5.2 (GCC-built).
- AOCL-BLAS and AOCL-LAPACK source at tag `5.3.2` (`amd/blis`, `amd/libflame`, BSD-3-Clause plus MIT), AMD's AOCL 5.3 user guide, download pages and EULA.

## Method

- **Build options and symbol rules** were read from the `amd/blis` and `amd/libflame` CMake and configure scripts and headers at tag `5.3.2`.
- **Binary facts** came from `readelf -d` and `nm -D` on the two builds, and from calling `bli_info_get_version_str`, `bli_info_get_enable_cblas`, `bli_info_get_int_type_size`, `bli_info_get_blas_int_type_size` and the `bli_thread_*` and `fla_thread_*` getters and setters through `ctypes`. Exported `cblas_*` and `LAPACKE_*` names were compared with BLASius's generated routine tables (142 CBLAS, 2483 LAPACKE names).
- **The dual-width probe:** the conda build was copied into two directories, A and B, and `A/libflame.so` then `B/libflame.so` were opened with `dlopen(RTLD_LOCAL)`. The mapped objects were then listed.
- **Not opened:** AMD's EULA-gated master tarball, `.deb` and `.rpm`. Their download URLs were checked with `HEAD` requests only. Nothing was disassembled.

## Results

### Libraries and names

| Component | Library | SONAME | Surface |
|---|---|---|---|
| AOCL-BLAS, sequential | `libblis.so` | `libblis.so.5` | Fortran BLAS, CBLAS when built with it, native `bli_*` |
| AOCL-BLAS, OpenMP | `libblis-mt.so` | `libblis-mt.so.5` | the same |
| AOCL-LAPACK | `libflame.so` | `libflame.so` (unversioned) | Fortran LAPACK, LAPACKE (compiled in; no separate `liblapacke`), `FLA_*` |
| AOCL-Utils | `libaoclutils.so` | `libaoclutils.so` | CPU identification for `libflame` |

- `libflame.so` has `DT_NEEDED libblis-mt.so.5` and `libaoclutils.so`, `RPATH $ORIGIN/`, and undefined internal `bli_*` symbols (`bli_rntm_init_from_global`, Zen-specific kernels). It runs only against the AOCL-BLAS it was built with.
- `dlsym` on a `libflame.so` handle reaches `cblas_ddot` through its `DT_NEEDED` `libblis-mt`, so one library path serves both surfaces when the BLAS was built with CBLAS.
- Upstream BLIS and conda-forge `blis` also install `libblis.so`. `bli_info_get_version_str()` returns `"AOCL-BLAS 5.3.0 Build …"` and tells them apart.

| Build | `cblas_*` exported | BLASius CBLAS names present | `LAPACKE_*` exported | BLASius LAPACKE names present |
|---|---|---|---|---|
| AMD 5.3 (`aoclda` wheel) | 177 (`bli_info_get_enable_cblas() = 1`) | 142 of 142 | 2577 | 2383 of 2483 |
| conda-forge 5.2 | **0** (`= 0`) | 0 | 2577 | 2383 of 2483 |

- CBLAS is off by default in the source (`ENABLE_CBLAS OFF`, `--enable-cblas`); the conda-forge feedstock does not turn it on.
- The 100 missing LAPACKE names are the extra-precision `?{ge,gb,po,sy,he}{rfsx,svxx}` drivers and the test-matrix generators `?lagge`, `?laghe`, `?lagsy`, `?latms`, each with `_work`. AOCL adds about 194 others (`LAPACKE_?gedmd`, `?langb`, the `*_nancheck` and `*_trans` helpers).

### Integer widths

- **Both widths export identical, unprefixed names.** BLIS appends only the Fortran underscore and has no prefix or suffix option on Linux. The width only changes the integer type: `BLAS_INT_SIZE=64` makes `f77_int` 64-bit, and `libflame`'s `ENABLE_ILP64` defines `LAPACK_ILP64`.
- A `_64`-suffixed LAPACKE option exists (`BUILD_INDEX64_EXT_API`), but it is off by default, forced off under `ENABLE_ILP64`, and has no CBLAS counterpart. Neither build exports a `_64` name.
- AMD installs the widths as `lib_LP64` and `lib_ILP64` directories holding the same file names; `lib` is a symlink to the chosen default. The width is chosen by the directory loaded.
- **Same-SONAME hazard (measured).** After opening `A/libflame.so` then `B/libflame.so`, both `RTLD_LOCAL`, only `A/libblis-mt.so.5` was mapped: glibc satisfied B's `DT_NEEDED` with the already-loaded SONAME, so B's `libflame` bound to A's BLAS. With AOCL in both width slots, one width's LAPACKE would call the other width's BLAS. Opening the two `libblis-mt.so.5` files by full path maps both, so CBLAS-only use is unaffected.
- **`i?amax` return type.** BLIS declares `f77_int cblas_idamax(…)`, 32-bit in LP64, where BLASius's table has `size_t`. The SysV x86-64 ABI leaves the upper half of `rax` unspecified for a 32-bit return.

### Threads

| Library | Controls, highest precedence first | Scope of the setter |
|---|---|---|
| AOCL-BLAS | `bli_thread_set_ways`, `BLIS_{JC,PC,IC,JR,IR}_NT`, `bli_thread_set_num_threads`, `BLIS_NUM_THREADS`, `omp_set_num_threads`, `OMP_NUM_THREADS`, the OpenMP default | sets a global and the caller's thread-local copy; `bli_thread_set_num_threads_local` (new in 5.3) sets the caller only |
| AOCL-LAPACK | `FLA_NUM_THREADS`, then OpenMP; `fla_thread_set_num_threads(int)` | the calling thread's context only |

- The setters take `dim_t`, which is 64-bit in both builds whatever the BLAS width. Environment variables are read once, at initialisation.
- With nothing set, `bli_thread_get_num_threads()` returned 16 (from `omp_get_max_threads`); after `set(3)` it returned 3. After `fla_thread_set_num_threads(2)`, BLIS still reported 3: the two libraries keep separate counts.
- AOCL Dynamic (on by default) may use fewer threads than requested, so a getter reports the cap.
- Some `libflame` kernels call `bli_thread_set_num_threads(1)` and restore it afterwards, a global side effect.
- AMD's binaries run on LLVM `libomp`; GCC builds need `libgomp.so.1`.

### Install channels

| Channel | Library location | Widths | CBLAS |
|---|---|---|---|
| AMD `.deb`/`.rpm` | `/opt/AMD/aocl/aocl-linux-<gcc\|aocc>-5.3.0/<compiler>/{MT,ST}/{lib_LP64,lib_ILP64}` | both | yes |
| AMD tarball and `install.sh` | `~/aocl/<release>/<compiler>/{MT,ST}` by default, or `-t <dir>` | both | yes |
| conda-forge 5.2 | `$CONDA_PREFIX/lib`, shared and OpenMP only | LP64 only | **no** |
| PyPI | no BLAS/LAPACK wheel; `aoclda` vendors hash-renamed copies | — | — |
| Source or Spack (`amdblis`, `amdlibflame`) | the install prefix | either, one per build | with `-DENABLE_CBLAS=ON` |

- No channel puts the libraries on the default loader path. The only documented variable is `AOCL_ROOT`, set by AMD's `amd-libs.cfg` and modules.
- `HEAD` on AMD's 5.3 tarball and `.deb` URLs returns 200 with no cookie or referer, and `install.sh -t <dir> -l blis libflame utils -i lp64` does not prompt. The binaries come under AMD's "Evaluation and Object Code Distribution Agreement" (internal evaluation use; distribution only inside the licensee's products, under a flow-down EULA).

## Conclusion

AOCL fits the plain-name preset shape with no prefix and no suffix, one preset per width, the width coming from the directory loaded. `libflame.so` alone serves CBLAS and LAPACKE when AMD's own build is used; conda-forge's build lacks CBLAS. Two widths of AOCL in one process cross-bind through the shared `libblis-mt.so.5` SONAME, so that combination has to be refused. Discovery has to probe `$AOCL_ROOT` and AMD's install globs, and confirm the library with `bli_info_get_version_str()`, its width with `bli_info_get_blas_int_type_size()` and CBLAS with `bli_info_get_enable_cblas()`. Thread control needs both `bli_thread_set_num_threads` and `fla_thread_set_num_threads`, and the second acts only on the calling thread. The binaries' EULA makes AOCL a user-installed provider; building from the BSD-licensed source is the licence-clean route to both widths with CBLAS.

## Limits

- **AMD's EULA-gated packages were not opened.** Not verified: the ILP64 SONAMEs and `DT_NEEDED` (inferred from the source to be the same `libblis-mt.so.5`), whether `libflame.a` ships, the packages' RPATH, whether the sequential tree's `libflame` links `libblis`, and whether the packages register with `ldconfig`.
- **Not tested:** AOCL ILP64 (the `aoclda` wheel is LP64 only), and the build time of a source build.
- Whether a public CI job may fetch and run AMD's binaries, and whether a cached copy counts as distribution, is a legal question this study does not answer.
- The `amd/libflame` tag `5.3.2` still reports version `5.2.0`, so `FLA_Get_version` strings are not a reliable identifier.
- The scope of each setter was measured later, in the [thread-control scope finding](thread-control-scope.md).

## Used by

- [ADR 0007: default search is baseline-first, and `auto` is an opt-in](../adr/0007-default-search-is-baseline-first-with-auto-opt-in.md), for the `aocl` preset and its discovery locations
- [ADR 0001: targeted rebinding for provider isolation](../adr/0001-targeted-rebinding-for-provider-isolation.md), for the refusal of one provider's two widths when they share names
- [Providers: finding a provider word's library](../PROVIDERS.md#12-finding-a-provider-words-library)
- [Architecture](../ARCHITECTURE.md), the AOCL row of the thread-control table
