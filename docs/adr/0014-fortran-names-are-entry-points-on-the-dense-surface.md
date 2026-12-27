---
status: accepted
---

# Fortran names are entry points on the dense Surface

_The trampolines are superseded by [ADR 0020](0020-fortran-entry-points-are-typed-functions.md): an entry point is a typed C++ function, on any processor. The rest of this record stands._

`libblasius` exports Fortran-style entry points beside its C names, prefixed and in both widths: `blasius_dgemm_` takes 32-bit integers and `blasius_dgemm_64_` takes 64-bit ones. They are a second way into the dense Surface, not a Surface of their own: same Slots, same Active provider, same Gap rule, so one Swap moves the C and the Fortran callers together. The plain names (`dgemm_`, `dgemm_64_`) come from opt-in static archives.

They cover the BLAS and LAPACK of Reference-LAPACK 3.12.1: 155 BLAS and 1934 LAPACK routines, so 4178 names. This replaces [ADR 0010](0010-v1-exports-no-fortran-style-names.md), which kept the first version C-only.

## Why

- **Most existing callers of BLAS and LAPACK use the Fortran names,** also from C and C++. Moving each of them to CBLAS and LAPACKE is work that nothing else asks for, and a Fortran program has no such move.
- **The hazards ADR 0010 lists have small answers.**
  - *Hidden CHARACTER lengths, and callers that leave them out.* An entry point needs no signature. It is a trampoline that finds the provider's routine and jumps to it with the caller's registers and stack untouched, so what the caller passed is what the provider sees.
  - *COMPLEX results.* Only six functions have one. They are written in C++ over a form of the same routine that stores its result at an address and has no convention to get wrong: the provider's CBLAS for `cdotc`, `cdotu`, `zdotc` and `zdotu`, and its `sladiv` and `dladiv` subroutines for `cladiv` and `zladiv`, which is how the reference computes them too.
  - *ILP64 spelling.* `dgemm_64_` is what LAPACK 3.12, OpenBLAS's `64_` builds, MKL and libblastrampoline all call it. Only C names vary.
  - *Provider-internal calls.* `libblasius` exports nothing plain, so no provider can bind to it, and rebinding keeps a provider's own calls inside it (ADR 0001).

## Decisions

- **The names are generated** by `tools/gen_fortran_names.py` from the sources of the release pinned in `ext/ref-lapack.pin`: one row per routine, holding its name, its result type and which argument INFO is, and nothing else about its arguments. The routines are those an ordinary build of the release has: no deprecated or test-matrix ones, and none of the 130 that need the XBLAS library.
- **Trampolines on ELF and Mach-O, x86_64 and aarch64.** Both object formats run the same instructions; only the assembler directives and the underscore before a C name differ. On any other target the build succeeds and offers none of these names. Mach-O on arm64 is assembled but has not been run.
- **Prefixed names live in `libblasius`.** The plain ones are in `libblasius_fortran.a` (`BLASius::fortran`) and, with 64-bit integers behind the names without a suffix, `libblasius_fortran64.a` (`BLASius::fortran64`), built as ADR 0002's `compat` archives are: weak and hidden, one member per routine. The shared libraries with plain names are the drop-in libraries of [ADR 0018](0018-plain-name-drop-in-libraries-have-their-own-directory.md).
- **One COMPLEX convention for callers:** gfortran's and Flang's, in registers. A Consumer built by a compiler that returns COMPLEX through a hidden argument cannot use these six functions.
- **A REAL function of a provider with `fortran_returns = f2c` is a Gap.** It returns a `double` where the caller reads a `float`. The one CHARACTER function, `chla_transtype`, needs no rule: every convention passes the address and length of its result ahead of the arguments.
- **Accelerate is called by its `$NEWLAPACK` and `$NEWLAPACK$ILP64` names,** never the legacy ones, whose `sdot_` returns a `double`. The new names take no hidden CHARACTER lengths; a caller passes them after the arguments, where Accelerate does not look. It has all but 20 of the 2089 routines on macOS 15, and those are Gaps.
- **`?gemmtr` is served by the provider's `?gemmt`** where it has one, else by its own `?gemmtr`. The two take the same arguments; `?gemmt` is the older name for what LAPACK 3.12.1 added as `?gemmtr`. OpenBLAS 0.3.34's CMake build exports a `?gemmtr` that computes something else. The Shipped baseline corrects its own (ADR 0006), but a user's OpenBLAS can have the defect, and oneMKL has only `?gemmt`.
- **A program's own `XERBLA`, `ILAENV` or other LAPACK auxiliary is not supported.** A provider that BLASius loads calls the one it carries.
- **An Unserved routine reports through INFO,** as its LAPACKE name does (ADR 0008), when it has one: 1522 of the LAPACK routines do, always as the last argument, from the 3rd to the 35th. An entry point cannot do this, since it knows no arguments. The symbol table can: the entry of an Unserved routine gets a small C++ function that has INFO at that position, one per position and width. Hidden CHARACTER lengths come after INFO and don't matter to it. `fortran.unserved=abort` turns this off. A routine without INFO logs and aborts, as a CBLAS one does, and so do `xerbla` and `xerbla_array`, whose INFO is an input that the caller may keep in read-only memory. A program that ignores INFO goes on with outputs that were never set.
- **The Shipped baseline leaves 28 routines Unserved** when the Active provider lacks them too: `?laqz0` to `?laqz4`, `?larf1f`, `?larf1l`, `sroundup_lwork` and `droundup_lwork`. All are auxiliaries. It contains them, but OpenBLAS's list of exported names does not, and its symbols are renamed from that list.

## Considered options

- **A Surface of its own, with its own Active provider.** One program could then run its C and its Fortran calls on two libraries, which nobody asked for, and thread control and Swap would have two answers.
- **Typed C++ stubs,** as for the C names. They need every argument list and every hidden length right, for thousands of routines, and give nothing back: the type is only used to pass the arguments on. This stays the fallback for a target where the trampolines cannot be written.
- **`blasius_dgemm_64`,** the C names' pattern. Of the providers only MKL has a Fortran `dgemm_64`, and it has `dgemm_64_` too, as OpenBLAS and LAPACK 3.12 do.
- **Plain names in `libblasius`.** ADR 0002 rejected this for the C names; a provider's internal calls use exactly these names.

## Consequences

- `libblasius` exports 5250 C stubs and 4178 Fortran entry points. The LAPACK ones add about 0.55 MB to it, and each provider's symbol table grows by about 15 KB per width. `capi_exports_prefixed` requires exactly the table's names.
- A Fortran entry point always calls the provider's Fortran routine. A provider that has only CBLAS has a Gap at every one of them but the four COMPLEX dot products; no Adapter goes that way.
- Coverage, routes, lookups by name, the Consumer scan for a Bypass and `blasius_check_names` still speak of C names only.
- A sanitizer does not see inside a trampoline. It holds no logic: the lookup is C++, and the rest saves and restores argument registers.
- A provider registered at link time (ADR 0003) hands over its Fortran names as well.
- The acceptance test is Reference-LAPACK's own test programs, `BLAS/TESTING` and `TESTING`: called through BLASius, they must print what they print when linked to the provider directly. arpack-ng, built on the plain names, must pass its own tests.
