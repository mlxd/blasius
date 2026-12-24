---
status: accepted
---

# The Fortran modules ship as source

BLASius ships four Fortran modules as generated source, and a Consumer compiles them in its own project: `blasius_config` (Provider choice, Swap, threads), `blasius` (BLAS and LAPACK on whole arrays) and `blasius_lp64` and `blasius_ilp64` (an explicit interface to every Fortran name of [ADR 0014](0014-fortran-names-are-entry-points-on-the-dense-surface.md), one module per integer width).

## Why source

- **A compiled module is read only by the compiler that wrote it.** gfortran and Flang cannot read each other's `.mod` files, and neither promises that another version of itself can.
- **`libblasius` keeps no Fortran run-time dependency.** What needs one, such as `error stop`, is in the Consumer's own object. Building BLASius needs no Fortran compiler for the modules.

## Decisions

- **Four modules, by what they need.** `blasius_config` and `blasius` call only C names, so they work wherever `libblasius` does. The width modules need the Fortran names, so they are installed and compiled only where the target has those (Linux and macOS, on x86_64 and aarch64).
- **Generated,** by `tools/gen_fortran_modules.py`: constants and settings from the C headers, which come from the C++ definitions (ADR 0005); the C prototypes from the CBLAS and LAPACKE tables; the argument types of the 2089 Fortran names from Reference-LAPACK's own declarations. A new C function whose shape the generator does not know fails the generation, until it gets a rule or is left out by name.
- **A default `INTEGER` everywhere in `blasius_config` and `blasius`.** The Consumer's compiler options therefore choose the width: `blasius` calls the 64-bit routines, and so the `dense` ILP64 Slot, when it is compiled with `-fdefault-integer-8`. This is the rule that `BLASius::fortran` and `BLASius::fortran64` follow. A width module states its kinds, whatever the options are.
- **An optional `stat`, and `error stop` without it.** That is how Fortran's own statements behave. The two statuses that are not failures (ADR 0005) never stop a program. A LAPACK call puts LAPACKE's `info` in `stat`.
- **A section is passed where it is when its columns are contiguous,** with its true leading dimension, and copied otherwise. A plain assumed-size interface would copy `a(1:2, :)` without saying so.
- **The names of a width module are specific procedures, renamed on `use`,** not generics. A generic would refuse an array element for an array, which Fortran 77 callers pass all the time. The interfaces state no intent, because the reference sources state it only in comments.
- **COMPLEX functions are bound as C functions.** `libblasius` returns the result as C does, so the module works also with a compiler that returns its own COMPLEX functions through a hidden argument.
- **A CMake function, `blasius_add_fortran_modules(<target> [ILP64])`,** makes a static library in the Consumer's project. For other build systems, pkg-config's `fortrandir` names the directory of the source.

## Considered options

- **Prebuilt `.mod` files,** one set per compiler and version. The list never ends, and a missing entry is a broken build for somebody.
- **An imported target that adds the source to whatever links it.** Two targets of one project would each compile the modules and define the same symbols.
- **One generic module over both integer kinds.** It breaks calls that pass an array element, and `gemm` has no integer argument that could tell the widths apart.
- **`gemm` always on the 64-bit routines.** They take any array, but a program that chose a provider for the LP64 Slot would be served by another one.

## Consequences

- About 1.6 MB of generated source is in the development component. The build generates it, so it is not in the repository. A Consumer compiles it in a few seconds.
- `blasius_lp64` and `blasius_ilp64` are generated from Reference-LAPACK, so a build with `BLASIUS_FORTRAN_ADAPTERS=OFF` has them only when `BLASIUS_LAPACK_SRC` names a copy.
- `blasius` has the calls most programs make, not all of LAPACK. A new one is an entry in the generator's `OPS` table.
- A setting added to the C headers reaches Fortran with the next build.
