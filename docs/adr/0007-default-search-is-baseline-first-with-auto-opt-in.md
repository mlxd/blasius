---
status: accepted
---

# Default search is baseline-first, and `auto` is an opt-in

**Default search** has two entries on every platform and for both widths: the **Baseline provider**, then the **Shipped baseline**. There is no system probing: a system OpenBLAS, scipy-openblas, netlib or MKL is never picked up unless it is named. A machine that has only a vendor library installed (MKL, say) runs on the Shipped baseline, possibly slower, until someone opts in with one word. BLASius does no run-time probing to hint about this; `blasius info` and `blasius bench` report it instead. A Consumer that relies on Accelerate on macOS arm64 (for example through a reference LAPACKE built over it) keeps it by opting in to `accelerate`.

With nothing chosen in a build with no Shipped baseline for a width (`BLASIUS_BASELINE_LINK=none`, or a width left out of `BLASIUS_BASELINE_WIDTHS`), there is no probing either: the first call logs an Error naming the configuration options and aborts.

**Best-available search** is the opt-in, chosen with the word `auto`. It probes vendor-tuned providers only, per width, and each list ends at the Baseline provider:

| Platform | Order |
|---|---|
| Linux x86_64, Intel (`cpuid`) | `mkl` |
| Linux x86_64, AMD | `aocl`, then `mkl` |
| Linux x86_64, other | none |
| Linux aarch64 | `armpl` |
| macOS arm64 | `accelerate` |
| macOS x86_64 | none |

- **Where the order comes from.** The table is compiled in as the default. `-DBLASIUS_AUTO_ORDER=<words>` replaces this build's platform row, and an empty value empties it, so `auto` resolves to the Baseline provider. A run-time `auto_order` field overrides both under the normal source precedence, per width. Published wheels ship the default table.
- **Resolution.** Each width resolves independently, so mixed results are valid (LP64 on `mkl`, ILP64 on the baseline). A candidate goes through the same discovery and Swap prepare as a named word: it loads, its mangling matches, it serves that width. A candidate that finds nothing, fails, is refused at prepare (a second LLVM-family OpenMP runtime, the same names in both widths), or was loaded elsewhere with exports that collide in global scope is skipped, logged at Info. The winner is logged at Info and visible through per-width introspection. Keys written on `auto` (`threading=`, `omp=`, `binding=`, `lapacke=`, `cblas=`) apply to every word it tries; a path, `lib=` or Symbol mangling key on `auto` is rejected, since each word carries its own.
- **Dense only.** Sparse takes no part in `auto` or `blasius bench`. It stays on its configured provider or the built-in reference code.

**Unavailable named provider.** BLASius logs a Warning and falls back to the Baseline provider. `on_missing=abort` turns that into a hard failure, so one knob covers this and Gaps (ADR 0008). It covers a named sparse provider too, unless `sparse.on_missing` says otherwise (ADR 0015). Programmatic loads and Swaps return a failure status and keep the old provider. A provider on a platform it doesn't support counts as unavailable.

## One-word providers

`armpl` loads `_mp` and `aocl` loads `MT` by default; `threading=serial` selects the serial file. ArmPL's Linux `_mp` file leaves its OpenMP runtime undefined with no `DT_NEEDED` on one, so BLASius preloads the runtime the preset names with `RTLD_GLOBAL` before opening it (a **Runtime preload**). The preload is held to the one-LLVM-family-runtime rule of ADR 0001 and refused before the `dlopen` when it would break it; the remaining cost is oversubscription in Consumers that already use OpenMP. On macOS, where `_mp` depends on a bundled `libomp` that an absolute-path load can't find unaided, `armpl` falls back to the serial file with a Warning when that runtime can't be preloaded.

Each word is one data entry (`presets/providers.toml`). Discovery is first match: explicit path, then the vendor environment variable, then the lib dir that `import blasius` hands in for a pip-installed library, then standard install locations, then the bare loader name. Where a glob finds several versions, the highest wins.

| Word | Platforms | Discovery after explicit path | Width selected by | Mangling |
|---|---|---|---|---|
| `openblas` | Linux, macOS | Homebrew keg on macOS; loader names | soname, plain or `64_` tried at load | Plain or `64_` |
| `scipy-openblas` | Linux, macOS | `import blasius` hands in the wheels' lib dirs; elsewhere explicit path only | Separate packages | `scipy_`, plus `64_` on ILP64 |
| `netlib` | Linux | Loader names | soname | Plain or `_64` |
| `mkl` | Linux x86_64 | `$MKLROOT/lib`, the lib dir of a pip-installed `mkl` that `import blasius` hands in, `/opt/intel/oneapi/mkl/latest/lib`, a file matching `libmkl_rt.so*` | `_64` entry points for ILP64 (MKL 2022 or later) | Plain or `_64` |
| `armpl` | Linux aarch64, macOS arm64 | `$ARMPL_LIBRARIES`, `$ARMPL_DIR/lib`, `/opt/arm/arm-performance-libraries/lib` (Linux), `/opt/arm/armpl_*/lib`, bare name | File (`lp64` or `ilp64`) | Plain |
| `aocl` | Linux x86_64 | `$AOCL_ROOT`, then AMD's package and `install.sh` trees under `/opt/AMD/aocl/` and `~/aocl/`; gcc build preferred over aocc | Directory (`lib_LP64` or `lib_ILP64`); `libflame.so` serves both Surfaces | Plain |
| `accelerate` | macOS 15 or later | Framework path, probed with `dlopen` | Suffix | `$NEWLAPACK` or `$NEWLAPACK$ILP64` |

- `mkl` uses the `_64` names rather than `MKL_INTERFACE_LAYER`, because that layer is process-wide and can't serve two Slots. MKL older than 2022 therefore needs explicit configuration for ILP64. `libmkl_rt.so*` is matched with a glob because the PyPI `mkl` 2026 wheel ships `libmkl_rt.so.3` with no unversioned name.
- `import blasius` hands in the lib dir of an installed `mkl` distribution, and `pip install "blasius[mkl]"` brings one. That only makes the word findable: its presence never selects it, because then numerics would depend on what an environment happens to hold.
- `scipy-openblas` can't be found by name outside Python: the wheel's `lib/` is on no loader path, and the NumPy and SciPy copies have hashed names. Its declared support is narrower than where it loads, because its x86_64 and macOS wheels bundle `libquadmath`; [Providers](../PROVIDERS.md) has the licence facts.
- The `aocl`, `armpl` and Homebrew discovery locations come from the vendors' install layouts and documentation; the oneAPI MKL path has not been run.

## `blasius bench`

An explicit command, shipped in the wheel and the CMake package, because wheels can't run anything at install. It prints a ranked order and the config lines, and changes configuration only with `--write`; if the target is read-only, `--write` fails and the printed lines are added by hand. Opt-in `-DBLASIUS_BENCH_ON_INSTALL=ON` runs it during `cmake --install`, and is skipped with a Warning when cross-compiling or staging with `DESTDIR`.

- It measures per width, across the Baseline provider and every provider word the platform has, including `openblas` and `netlib`, with `dgemm`, `dgetrf`, `dgeqrf`, `dsyevd` and `dgesdd` at a few sizes on all threads, capped at about a minute per width by default (`--routines` sets a custom list). It uses one subprocess per provider with the thread count pinned by the family's environment variable, because a distribution OpenBLAS can accept an in-process thread setting and silently ignore it.
- It writes `provider=auto` plus a ranked `auto_order`, so uninstalling the winner falls through to the next provider. Providers ranked below the Baseline provider are dropped. A provider must beat the next by at least 5% to outrank it; otherwise the table order holds. The score reflects this fixed set of routines, not a Consumer's workload.

## Considered options

- **`auto` by default (best-available first).** Numerics would depend on what each machine has installed, and vendor libraries nobody chose would be loaded. A single OpenBLAS release can change results: a linked-pattern Consumer pins scipy-openblas32 below 0.3.33, because that release broke its linear-algebra tests.
- **A system list in Default search.** It has the same problem: what runs depends on what the machine happens to have.
- **System OpenBLAS, scipy-openblas and netlib in the `auto` table.** They are not vendor-tuned. They are reached by name, or by earning a place through `blasius bench`.
- **AOCL on Intel.** Intel CPUs are not AMD's tuning target.
- **ArmPL on macOS.** Accelerate is always present on supported versions, so ArmPL would never be reached.
- **Separate knobs for an unavailable provider and for Gaps.** One knob is simpler to state. The cost is that a load failure can't be made fatal while Gap fallback stays allowed.
- **`MKL_INTERFACE_LAYER` for ILP64 MKL.** It is process-wide, so it can't serve LP64 and ILP64 Slots at once.

## Consequences

- MKL on AMD, in the `aocl` then `mkl` order, is a judgement call and not a measured result. MKL against OpenBLAS on Zen is unmeasured.
- On macOS, `accelerate` has run with BLASius on an Intel Mac (macOS 15.8.5) at both widths. The Homebrew `openblas` keg has run there too, at LP64. `armpl` has not been run with BLASius on macOS, and nothing has on Apple Silicon. Accelerate's names, `$NEWLAPACK` suffixes and computation, ArmPL `_mp` with its bundled `libomp` preloaded by absolute path, and Homebrew OpenBLAS at its keg path were confirmed by standalone probes on GitHub-hosted macOS 15 and 26 arm64 runners (virtual machines with SIP disabled).

Evidence: [Apple Accelerate as a provider](../findings/accelerate-provider.md), [AOCL as a provider](../findings/aocl-provider.md), [ArmPL as a provider](../findings/armpl-provider.md), [scipy-openblas wheel contents and redistribution](../findings/scipy-openblas-wheels.md), [macOS dyld override mechanics](../findings/macos-dyld-override.md), [macOS arm64 smoke test](../findings/macos-arm64-smoke.md), [Consumer call-shape patterns](../findings/consumer-call-patterns.md).
