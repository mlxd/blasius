# Glossary

BLASius is a dispatch layer that presents one stable interface (CBLAS, LAPACKE and sparse in C, and the Fortran BLAS and LAPACK names) to its Consumers while the implementation behind it is chosen, and re-chosen, at link time or run time.

This is the glossary for the documentation and the code. A term with a capital letter there has the
meaning given here. The _Avoid_ line under a term lists words that are not used for it. For a first
reading, take Provider, Shipped baseline, Consumer, Slot, Swap and Gap.

## Language

### Providers

**Surface**:
A family of routines that always dispatch together to one provider: dense (CBLAS, LAPACKE and the Fortran BLAS and LAPACK names), sparse, and GPU (dense BLAS on device memory, in the separate library `libblasius_gpu`).
_Avoid_: API, interface, layer

**Adapter**:
BLASius code that maps a Surface onto a provider whose own API differs in structure (e.g. oneMKL inspector-executor sparse, LAPACKE over Accelerate's Fortran-style LAPACK, or CBLAS over a provider's Fortran-style BLAS), where Symbol mangling cannot reach it.
_Avoid_: backend, wrapper, shim

**Provider**:
Anything that implements a Surface for BLASius to dispatch into: a library (e.g. scipy-openblas, OpenBLAS, oneMKL, Accelerate, AOCL, ArmPL) or BLASius's own built-in reference code. Dense and sparse alike are providers. Each provider runs on exactly one Backend.
_Avoid_: backend, vendor library, implementation

**Backend**:
The hardware a provider executes on (e.g. CPU, CUDA GPU, ROCm GPU). A vendor shipping CPU and GPU libraries offers two providers.
_Avoid_: device type, target (when meaning hardware); never use for a provider

**Baseline provider**:
The provider that Default search starts from and that Gaps fall back to, per Surface and index width. It is the Shipped baseline unless configured otherwise. The GPU Surface has none.
_Avoid_: default provider, fallback

**Shipped baseline**:
The provider BLASius guarantees is present with no user action, per Surface and index width, so a consumer always has a working implementation (e.g. the built-in reference code for sparse). It takes over when a configured Baseline provider can't be used. The GPU Surface has none.
_Avoid_: bundled provider, vendored provider

**Gap**:
A routine in a Surface that the Active provider cannot serve, either natively or through an Adapter. Calls to a Gap go to the Baseline provider for the same Surface and index width. On the sparse Surface the routine is an operation on a matrix, and the provider that lacks it is the one the matrix was created with. On the GPU Surface a Gap is never routed: the call returns a status, because the CPU could serve it only through a hidden copy of the data.
_Avoid_: missing symbol, hole, unsupported routine

**Unserved routine**:
A routine in a Surface that neither the Active provider nor the Baseline provider can serve, natively or through an Adapter, including when the Active provider is the Baseline provider. Unlike a Gap, no provider runs the call.
_Avoid_: double miss, unsupported routine

**Default search**:
The ordered list of providers BLASius tries when no provider has been chosen by any configuration source: the Baseline provider, then the Shipped baseline. The GPU Surface has none: no GPU library is opened until the program names one.
_Avoid_: baseline, default provider

**Best-available search**:
The opt-in ordered list of providers BLASius probes, per index width, for the first one usable on this machine, ending at the Baseline provider. It is chosen with the word `auto`.
_Avoid_: auto-detect, default search

### Binding

**Binding mode**:
How BLASius obtains a provider's entry points: runtime load (BLASius opens it), dynamic link (the loader already mapped it as a dependency), static link (linked into the same image and registered at build time), or preload (taken from an object preloaded into the process).
_Avoid_: linking style, dispatch path

**Bypass**:
A Consumer's standard-name references bound directly to a provider at link or load time, so its calls never reach BLASius and Swap, Gaps and thread control don't apply to them. Chosen deliberately, unlike Capture. In a program served through a Drop-in library, any loaded module whose BLAS or LAPACK calls still go to another library is a Bypass too, chosen or not.
_Avoid_: link-time override, direct link

**Symbol mangling**:
The prefix/suffix rule that maps a spec routine name (e.g. `cblas_dgemm`) onto the name a provider actually exports (e.g. `scipy_cblas_dgemm64_`). Plain names are the empty mangling.
_Avoid_: renaming, symbol translation

**Fortran Symbol mangling**:
The Symbol mangling of a provider's Fortran-style routines: prefix, base name, an optional trailing underscore, suffix (e.g. `dgetrf_`, `scipy_dgetrf_64_`, Accelerate's `dgetrf$NEWLAPACK$ILP64`). Kept separate from the C rule; by default it is derived from it.
_Avoid_: Fortran name decoration

**Fortran return convention**:
How a provider's Fortran-style functions hand back their result: `gnu` (gfortran, Flang), `intel` (complex results through a hidden first argument) or `f2c` (also REAL results widened to double). It is part of the provider's identity, alongside its Fortran Symbol mangling.
_Avoid_: calling convention, complex return ABI

**Provider spec**:
One provider identity as configuration states it: a provider word, a library path, or a library name for the loader to search, together with its Symbol mangling, Fortran return convention, Binding mode, LAPACKE and CBLAS sources, OpenMP runtime family and threading variant. It is taken whole from one configuration source, never merged across sources. Written as text it is one string, e.g. `mkl,threading=serial`.
_Avoid_: provider config, provider string

**Capture**:
A call that reaches a different implementation than the one BLASius would dispatch it to, because the name it binds by was defined elsewhere first. It can happen in either direction: a provider's calls landing on BLASius (stub capture), a Consumer's calls landing on a provider (Consumer capture), or one provider's calls landing on another (cross-provider capture).
_Avoid_: hijack, interposition (when meaning the unwanted case)

**Drop-in library**:
A shared library that exports the names an unmodified program looks for, each one jump to `libblasius`, so that the program calls BLASius without being rebuilt or relinked. There are two kinds: the names of the NumPy and SciPy wheels, and the file names and symbols of a distribution's BLAS and LAPACK (`libblas.so.3`).
_Avoid_: shim, interposer, override (the library Consumers link)

**Slot**:
One Surface and index width pair, e.g. dense LP64. Each Slot has its own Active provider, resolves once and Swaps independently. `all` names both widths of a Surface at once, but is not itself a Slot. The GPU Surface has no Slots: its sizes are always 64-bit, and each GPU context has its own provider.
_Avoid_: channel, width (when meaning the pair)

**Active provider**:
The provider that calls on a given Surface and index width dispatch to right now. Each Surface and index width pair has its own.
_Avoid_: current backend, loaded provider

**Swap**:
Changing the Active provider for a Surface and index width while the process runs, including while other threads are mid-call; calls already in flight finish on the old provider. On the GPU Surface it changes the provider of new GPU contexts only, within one Backend.
_Avoid_: reload, hot-swap, reset

**GPU context**:
One provider and one stream of the Consumer, bound together for life, through which every call on the GPU Surface goes. The stream is borrowed. It is not the CUDA context, which the Consumer has made current.
_Avoid_: handle (the vendor's object inside it), queue, session

**Serving runtime**:
The OpenMP runtime object that actually runs a provider's parallel regions, which may differ from the one the provider was built against or the one mapped beside it: a GCC-built provider whose `GOMP_*` calls bind to LLVM `libomp` is served by `libomp`. BLASius finds it by binding the provider's own `GOMP_parallel` or `__kmpc_fork_call` the way the provider's relocations bind (global scope first), then asks `dladdr` which object defines it, and sets the thread count there. Introspection reports its path per Slot; none for a provider that is not OpenMP-served. At most one LLVM-family serving runtime (an object defining `__kmpc_fork_call`: LLVM `libomp` or Intel `libiomp5`) may serve providers in a process. Swap prepare refuses a provider whose serving runtime is a different LLVM-family object from one that serves a retained or Active provider, or that has started in the process; `KMP_DUPLICATE_LIB_OK` changes nothing. A provider whose calls bound to another provider's runtime is served by that runtime, which is not a conflict.
_Avoid_: OpenMP backend, loaded OpenMP runtime (a runtime that is mapped but serves nothing is not the serving runtime)

**Runtime preload**:
Opening the OpenMP runtime a threaded provider file leaves undefined, with `RTLD_GLOBAL`, before the file is opened (ArmPL `_mp`, which has no `DT_NEEDED` on a runtime). The runtime is the one the preset's `openmp_family` names: taken from the provider's own directory when it ships one, else from the system. It is never a different runtime chosen to unify with another. `threading=serial` never preloads. An LLVM-family preload is held to the one-runtime rule of **Serving runtime** and is refused before the `dlopen`.

**Requested count**:
The one thread count N that BLASius delivers on every thread that calls through it, set by `threads` (the C call, the file, `BLASIUS_THREADS`); `0` means the physical cores in the process's CPU affinity mask, worked out when applied. With none requested, BLASius calls no setter and each provider's own default and environment variables apply.
_Avoid_: thread limit, thread setting (a provider's own count is not the requested count)

### Consumers

**Consumer**:
A library or application that calls BLASius, by its C or its Fortran names, instead of a provider directly.
_Avoid_: client, user

**Consumer default**:
A configuration request made in code that BLASius uses only when the environment, the config file and any Application override say nothing about that field. It is how a Consumer library states a preference without taking the choice away from the user.
_Avoid_: library config, soft config

**Application override**:
A configuration request made in code that outranks every other source, including the environment. It speaks for the process as a whole, so a Consumer library should make one only when acting on the user's explicit request.
_Avoid_: programmatic config (when meaning this tier), hard config
