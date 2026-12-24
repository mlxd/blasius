---
status: accepted
---

# Drop-in libraries with the system's names have a directory of their own

ADR 0017 serves the NumPy and SciPy wheels from inside the process. Programs of a distribution look for `libblas.so.3`, `libcblas.so.3`, `liblapack.so.3` and `liblapacke.so.3` instead. BLASius builds drop-in libraries with those file names, and with the two 64-bit namings in use, in `<libdir>/blasius/dropin/`. A user puts that directory on `LD_LIBRARY_PATH` for a program, and the program's calls reach BLASius.

## Decisions

- **Their own directory, never a default path.** Installing BLASius, as a package or a wheel, must not change what other programs load. Nothing in BLASius sets `LD_LIBRARY_PATH` or looks in the directory.
- **Three families, told apart by file name:** `libblas.so.3` (32-bit integers), `libblas64.so.3` (64-bit, plain names, as Debian and Arch have it) and `libblas64_.so.3` (64-bit, names ending in `64_`, as Fedora and Julia have it).
- **The jumps of ADR 0017.** No table and no state. The library a program finds by a distribution's file name needs the ones below it, as the real ones do, so a program that names only `liblapack.so.3` still finds `dgemm_`.
- **A mark says what they are, not the file name.** Every drop-in library exports `blasius_dropin_library`. A real provider has the same file name and the same symbols, so neither tells them apart.
- **A provider that is one, or needs one, is refused.** `dlsym` on the provider's handle for the mark searches the provider and everything it needs, which is where a jump back into BLASius could come from. Without the refusal, a search for `libblas.so.3` finds the drop-in library first and the call never returns. The Consumer scan and the `preload` source ask for the mark too.
- **They join the global scope when they load.** A provider that BLASius opens afterwards brings plain names of its own. A later library of the program could otherwise bind to them and miss BLASius.
- **No name beyond the tables.** A routine BLASius lacks stays undefined, and the loader names it when a program asks. A jump to some other library would hide that BLASius didn't serve it.
- **They ship in the main wheel and in a top-level install,** not in the install of a project that includes BLASius: that ships an application, not a system's BLAS.

## Considered options

- **The name `libopenblas.so.0`.** Many programs need it. The library would say it is OpenBLAS when it is not, and would have to offer OpenBLAS's own functions.
- **Installing over the distribution's choice** (`update-alternatives`). Changes every program on the machine. A distribution's packager can still do it with these files.
- **Telling the libraries apart by path or file name.** Fails for a copied or renamed directory, and for the build tree.
- **Refusing any provider that defines a plain name also defined in the global scope.** Refuses real providers whenever a program was served.

## Consequences

- **Stub capture (ADR 0002) is possible in a process with these libraries,** because plain names are in the global scope. BLASius's isolation of providers (ADR 0001) covers it, as it does for `libblasius_override`.
- **Two families with plain names can't share a process.** The first one loaded serves both widths. Julia is therefore given the `64_` family.
- **A program's own `XERBLA` isn't called,** as in ADR 0017.
- **Linux on x86_64 and aarch64 only.** They need the Fortran entry points, and are written for ELF.
