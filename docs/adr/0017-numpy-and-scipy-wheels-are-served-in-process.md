---
status: accepted
---

# The NumPy and SciPy wheels are served in the process, on request

`import blasius.dropin`, before NumPy, makes the unmodified NumPy and SciPy wheels from PyPI call BLASius. It opens two **drop-in libraries**, `libblasius_scipy_ilp64.so.0.N` and `libblasius_scipy_lp64.so.0.N`, with `RTLD_GLOBAL`. They export the names those wheels look for (`scipy_cblas_dgemm64_` and `scipy_dgemm_64_`, `scipy_cblas_dgemm` and `scipy_dgemm_`), and the loader searches the global scope before the OpenBLAS that a wheel bundles.

## Why these wheels, and why this way

- **Nothing else reaches them at run time.** Each wheel finds its OpenBLAS by an absolute rule (`DT_RPATH` and a file name with a hash), under names with a `scipy_` prefix. `LD_LIBRARY_PATH`, a distribution's choice of `libblas.so.3` and the other BLAS dispatchers don't apply. Changing their provider otherwise takes a rebuild.
- **No installed file changes.** `pip check` still passes, and an upgrade of NumPy or SciPy undoes nothing.
- **The global scope is what makes it work, so it has to be asked for.** ADR 0002 keeps every name but `blasius_*` out of it. These names carry the prefix of one family of wheels, and only this import adds them.

## Decisions

- **Never automatic.** `import blasius` does none of this, and no `.pth` file or entry point does it either. A library must not import `blasius.dropin` on its user's behalf: it changes every NumPy call of the process.
- **Too late is an error.** Once NumPy's extension modules are loaded, their calls are bound. Opening the libraries then would move only the modules loaded later: most of SciPy, and not NumPy. So the import raises `RuntimeError`. It isn't an `ImportError`, which code that treats BLASius as optional would swallow.
- **A launcher for programs that are not to be changed.** `python -m blasius run <script>` imports the module and runs the program in the same process, under the same rules. It is part of the `blasius` command, so there is one command, not two. It doesn't use `LD_PRELOAD` (below), so a spawned child isn't served; it does tell `multiprocessing`'s fork server, the default from Python 3.14, to import the module first.
- **What is not served can be asked for.** `blasius_scan_bypasses` lists every loaded module whose BLAS or LAPACK calls go to another library, as a Bypass, whether or not it links to BLASius. `blasius.dropin.report()` puts it into words, and the launcher logs it when the program ends. It is a call of its own because `blasius_get_bypasses` answers for the last publish, and a Slot that nothing calls never has one. The status of a Swap doesn't take these modules into account: in a program with two BLAS libraries on purpose every Swap would warn.
- **The libraries are jumps and hold no state.** Each export goes to the `blasius_` name of the same routine, C or Fortran (ADR 0014), so one Swap moves NumPy, SciPy and every other Consumer. They come from the tables the stubs come from.
- **The provider is the usual one:** Default search (ADR 0007), so the Shipped baseline unless configured. The OpenBLAS a wheel bundles can be named as a provider like any other library.
- **They ship in the `blasius` wheel,** beside `libblasius`, about 1.7 MB unpacked, and nowhere else. They exist on Linux, on x86_64 and aarch64: they need the Fortran entry points, and are written for ELF.
- **They count as BLASius** to the Consumer scan, the `preload` source and the check that refuses a provider which leads back to BLASius.
- **`libblasius` joins the global scope with them,** because the loader adds a library's dependencies too. Its names all begin with `blasius_`.

## Considered options

- **`LD_PRELOAD` of the same libraries.** It works and beats `RTLD_LOCAL`, but every child process inherits it, whatever it is: a program built against a newer C++ runtime than the one `libblasius` finds could fail to start. Python code can't check that it happened, and threadpoolctl would not know BLASius.
- **Replacing the bundled file, or patching the wheels' `DT_NEEDED`.** Edits another package's files.
- **`LD_AUDIT`.** glibc only, and set from the environment like a preload, with nothing over it.
- **Rebinding NumPy after it has loaded.** Misses the modules loaded later and any address already taken, and writes to objects BLASius doesn't own (ADR 0002).
- **A library named like the bundled one,** so that threadpoolctl would find it. It would say it is OpenBLAS when it is not. `import blasius` registers a controller instead.

## Consequences

- **The bundled OpenBLAS stays mapped and idle.** `np.show_config()` and `threadpoolctl.threadpool_info()` still list it.
- **The names are no promise of NumPy or SciPy.** A release may change the prefix or link statically. The tests pin a version of each and check every name its extension modules ask for; an unknown name binds to the bundled library, and the report names the module.
- **Only this process is served.** A forked child is; a spawned one imports the module again, which under the launcher only the program can do.
- **NumPy and SciPy from other places aren't reached.** conda and Linux distributions use plain names.
- **A program's own `XERBLA` isn't called,** as for every Fortran caller (ADR 0014).
