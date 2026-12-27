---
status: accepted
---

# Fortran entry points are typed functions

The Fortran entry points of [ADR 0014](0014-fortran-names-are-entry-points-on-the-dense-surface.md) were assembler trampolines. An assembler source is written for one processor and one object format, so BLASius had these names on x86_64 and aarch64 only, and each further processor would have needed code of its own.

We want BLASius to compile on any Linux target, and on macOS for arm64 and x86_64. So `blasius_dgemm_` is now an ordinary C++ function with the signature of `DGEMM` (six are C, below), and the plain names in the archives and the drop-in libraries are ordinary C functions. The tree has no assembler source and no inline instruction. This replaces the trampolines of ADR 0014. What it says about the names, the Slots, Gaps and results stands.

## Decisions

- **One generated list of signatures,** a row per routine. The stubs in `libblasius`, the archives and the drop-in libraries are all made from it. The build writes it, since at about 560 KB it is too large to commit.
- **The list comes from a committed record,** `ext/ref-lapack.arguments`, and not from the Reference-LAPACK sources. The record is 21 KB and has the argument types of every routine, so a build that needs the sources for nothing else doesn't download them. `tools/gen_fortran_signatures.py --record` writes it from the pinned release. The generator stops when the record and the table of names do not hold the same routines and results.
- **A macro makes the names and a template makes the call.** Only the preprocessor can make a function's name. Each kind of routine has one macro, and `fortran_stubs.cpp` includes the list once per integer width.
- **A stub declares no hidden CHARACTER lengths and passes 1 for each CHARACTER(1) argument.** A Fortran compiler passes a length behind the arguments for each one, and most C callers leave them out. All but 11 of the 2448 CHARACTER arguments are one character long, so the stub knows the length whatever the caller did. LAPACK's own `lapack.h` passes 1 too, and OpenBLAS's own `dgemm_` declares no lengths.
- **Six routines take text of any length** (`xerbla`, `ilaenv`, `ilaenv2stage`, `iparam2stage`, `iparmq`, `lsamen`). Their stubs declare the lengths and pass them on, so a C caller has to give them. `chla_transtype` returns a CHARACTER, so its stub takes the address and the length of the result first, as Fortran compilers pass them. A CHARACTER declaration that is neither kind stops `--record`.
- **`?lasyf_aa` and `?lahef_aa` get a spare INFO.** oneMKL has these six with an INFO at the end, as LAPACK 3.7.0 had, and its 32-bit interface writes to it. LAPACK 3.12.1 has none. Called as LAPACK 3.12.1 has them, oneMKL took the hidden length for the address and crashed, through the trampolines as well. The stub puts the address of an INFO of its own there. A provider without INFO sees it in place of the length, which it doesn't read.
- **The six functions with a COMPLEX result are defined in C** (`cdotc`, `cdotu`, `zdotc`, `zdotu`, `cladiv`, `zladiv`). gfortran and Flang return COMPLEX as C returns `float _Complex`, and standard C++ has no such type. So `fortran_complex.c` defines these entry points in standard C, and the archives and the drop-in libraries, which are C already, return the same type. Each entry point passes the address of its result to a C++ function that isn't exported, and that function finds the provider's routine. An address needs no complex type, so the C++ side has none.
- **The provider lookup is one function per width,** and not part of each stub. The stubs then take 0.62 MB of code in place of 1.26 MB, for about 1 ns per call.
- **The unwinding data stays.** Without it, a backtrace taken inside a provider ends at the stub.
- **Asm labels stay.** `blasius.h` binds `cblas_dgemm` to `blasius_cblas_dgemm` with `__asm__("name")` behind the declaration. That holds no instruction, and works on any processor with GCC and Clang. The other ways are worse. Macros break C++ code that uses one of the names in a namespace of its own. `#pragma redefine_extname` leaves out the leading underscore on macOS. Inline functions, `weakref` and C++ references don't compile next to another `cblas.h`.

## Considered options

- **Assembly for more processors.** Each needs somebody who knows it and a machine to test on, for code that a compiler writes as well.
- **Assembly where we have it, typed functions elsewhere.** Two implementations to keep equal, and most users would run the one that the other processors don't test.
- **Stubs that declare the lengths and pass on what the caller gave.** For a caller that left them out, they read what happens to lie there. They may also write there, since a function owns the stack slots of its arguments. They are larger too: 0.95 MB of code against 0.62 MB.
- **`?lasyf_aa` and `?lahef_aa` as Gaps on oneMKL.** The Baseline provider would serve them. That needs a rule for one provider, and the calls no longer reach the library the user chose.
- **A struct of two members for a COMPLEX result, in C++.** It comes back like a COMPLEX on x86_64, aarch64, riscv64, ppc64le, s390x and armv7. But that is each processor's calling convention, and no standard says so. On 32-bit x86 a gfortran program that called such a stub crashed. With `-flto` and a static `libblasius`, gfortran warns that the types of the function don't match.
- **`__complex__ float` in C++.** It's the right type everywhere, but it's an extension of GCC and Clang.

## Consequences

- **Any Linux or macOS target has the Fortran names,** and any Linux target the drop-in libraries. What we test on is unchanged, and the documentation names only that as supported.
- **Cost.** On Linux x86_64 (Ryzen 5800X3D, GCC 16.2), against a provider that returns at once:

  | ns per call | `dscal` (4 arguments) | `dgemm` (13) | `dsyevr` (21) |
  |---|---|---|---|
  | provider called directly | 2.4 | 3.8 | 5.9 |
  | assembly | 6.8 | 8.6 | 10.6 |
  | typed function | 6.2 | 10.0 | 14.5 |

  The stubs take 0.62 MB of code and 0.24 MB of unwinding data, where the trampolines took 0.07 MB and 0.12 MB. `libblasius` grows from 17.9 MB to 18.7 MB, stripped. On x86_64 and aarch64 a plain Fortran name is still a single jump, and the archives and drop-in libraries keep their size. The six in C make one more call inside `libblasius`. Against `__complex__` in C++ that is about 1 ns more at most, and it costs nothing measurable in build time or size. Against the struct that BLASius returned before, `cdotc` and `cdotu` take 3 to 6 ns longer when GCC compiles `libblasius`: GCC writes the two halves of a `float _Complex` result to memory one by one and reads them back as one value. With Clang the struct and `float _Complex` take the same time.
- **A stub follows the signatures of LAPACK 3.12.1.** A trampoline passed on whatever came, so it also served a caller and a provider that agreed on another argument list. Now an argument that 3.12.1 doesn't have is dropped. The one case we know of is oneMKL's INFO above: a caller of its 11-argument form gets nothing back in INFO.
- **A new release can change a signature,** so a test compares the pinned release with the record and names each routine that differs. Between LAPACK 3.7.1 and 3.12.1 no argument count and no CHARACTER declaration changed.
- **A build with `BLASIUS_FORTRAN_ADAPTERS=OFF` downloads no Reference-LAPACK** and has all the Fortran names. It has the `blasius_lp64` and `blasius_ilp64` modules only when `BLASIUS_LAPACK_SRC` names a copy (ADR 0016).
- **Sanitizers, coverage and link-time optimisation see the stubs,** as they do the C ones.
- `lint.no-assembly` fails when an assembler source or an inline instruction comes back.
