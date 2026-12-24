<!-- SPDX-License-Identifier: Apache-2.0 -->
# Linker name for a versioned library in a wheel

## Question

Wheels cannot hold symlinks, so a wheel that ships `libblasius.so.0.1` (SONAME `libblasius.so.0.1`) has no `libblasius.so` symlink beside it. What file, if any, has to sit in the wheel's library directory so that a Consumer can link with plain `-lblasius`, on ELF with GNU ld (bfd), gold and lld, and on Mach-O? And does that file survive `auditwheel repair` and `delocate-wheel`, on the library's wheel and on a Consumer wheel that links it?

## System

- Linux x86_64. GNU ld 2.47 (bfd), gold, LLD 23.1.1. auditwheel 6.8.2, delocate 0.13.0, pip 26.2.1.
- Mach-O by proxy only: cross-linked on Linux with `ld64.lld` 23.1.1 for arm64 (`-platform_version macos 15.0 15.0`), not with Apple's linker. delocate ran on Linux, with `llvm-otool` and `llvm-install-name-tool` standing in for the Apple tools, and no `codesign`.

## Method

- **Library.** A one-function C library, `int blasius_version(void)`, built as `libblasius.so.0.1` with `-Wl,-soname,libblasius.so.0.1`, and on Mach-O as `libblasius.0.1.dylib` with install name `@rpath/libblasius.0.1.dylib` and current and compatibility version 0.1.
- **Library directory layouts**, each a `site-packages/blasius/lib` tree:
  - *plain*: the versioned file only;
  - *copy*: plus a second real copy named `libblasius.so` (`libblasius.dylib`);
  - *script*: plus a text file `libblasius.so` containing the GNU linker script `INPUT(libblasius.so.0.1)`, a relative path;
  - *script, absolute*: the same with an absolute path in `INPUT`;
  - *tbd* (Mach-O): plus `libblasius.tbd`, written by `llvm-readtapi --stubify` (TBD v5 JSON).
- **Consumer.** A shared object with one function that calls `blasius_version`, linked with `-Wl,-z,defs` so an unresolved name fails the link, and an rpath to the layout. It was linked by `-lblasius` with `-L`, by `-l:libblasius.so.0.1` (GNU syntax), by `-lblasius.0.1` (Mach-O), and by full path. For each: did it link, which `DT_NEEDED` (or `LC_LOAD_DYLIB`) did it record, and did an executable calling it run.
- **Wheels.** For the plain, copy and script layouts, a `blasius` wheel (`py3-none-linux_x86_64`) was packed with `wheel pack` and run through `auditwheel show` and `auditwheel repair`. A Consumer wheel holding an extension linked against each layout, with rpath `$ORIGIN/../blasius/lib`, was repaired with `--exclude libblasius.so.0.1`, and again without it while `LD_LIBRARY_PATH` made the library findable. The repaired wheels were unpacked and read back with `readelf -d`. On Mach-O, `delocate-wheel` and `delocate-listdeps` ran on the equivalent wheels.
- **Hazards of the script.** `dlopen` of the script file, `pip install --target` of the wheel, and `ctypes.util.find_library("blasius")`.

## Results

### ELF: bfd, gold and lld agree

| Library directory holds | Link with | Links | `DT_NEEDED` |
|---|---|---|---|
| `libblasius.so.0.1` only | `-lblasius` | **no** | – |
| `libblasius.so.0.1` only | `-l:libblasius.so.0.1` | yes | `libblasius.so.0.1` |
| `libblasius.so.0.1` only | full path | yes | `libblasius.so.0.1` |
| + real copy `libblasius.so` | `-lblasius` | yes | `libblasius.so.0.1` |
| + script `INPUT(libblasius.so.0.1)` | `-lblasius` | yes | `libblasius.so.0.1` |
| + script, absolute `INPUT` | `-lblasius` | yes | `libblasius.so.0.1` |
| + script, passed by full path with no `-L` | – | yes | `libblasius.so.0.1` |

Every linked Consumer ran. A relative `INPUT` resolves from the script's own directory on all three linkers, so the script needs no install-time path.

### auditwheel

- **Library wheel**, for each of the plain, copy and script layouts: `auditwheel show` reports `manylinux_2_5`; `repair` exits 0 and keeps the library directory byte for byte, the 25-byte script included.
- **Consumer wheel** linked by `-l:` or `-lblasius`: `repair --exclude libblasius.so.0.1` exits 0, grafts nothing, and keeps `NEEDED libblasius.so.0.1` and the `RUNPATH`. Without `--exclude`, and with the library findable, it grafts a private `consumer.libs/libblasius-<hash>.so.0.1`.
- `pip install --target` keeps both files, and `-lblasius` against the installed directory links.
- `dlopen` of the script fails cleanly with "file too short", rather than loading a second instance. `ctypes.util.find_library("blasius")` returns `libblasius.so.0.1` when the directory is on `LD_LIBRARY_PATH`, and `None` otherwise.

### Mach-O (`ld64.lld` proxy)

| Library directory holds | Link with | Links | `LC_LOAD_DYLIB` |
|---|---|---|---|
| `libblasius.0.1.dylib` only | `-lblasius` | **no** | – |
| `libblasius.0.1.dylib` only | `-lblasius.0.1` | yes | `@rpath/libblasius.0.1.dylib` |
| `libblasius.0.1.dylib` only | `-l:libblasius.0.1.dylib` | **no** (Mach-O has no `-l:`) | – |
| `libblasius.0.1.dylib` only | full path | yes | `@rpath/libblasius.0.1.dylib` |
| + real copy `libblasius.dylib` | `-lblasius` | yes | `@rpath/libblasius.0.1.dylib` |
| + `libblasius.tbd` (TBD v5 JSON) | `-lblasius` | yes | `@rpath/libblasius.0.1.dylib` |

### delocate (Linux, with shims)

- **Library wheel** with the `.tbd`: `delocate-wheel` exits 0 and keeps both files; `delocate-listdeps` lists nothing.
- **Consumer wheel**: `--exclude libblasius` alone **fails** with "Could not find all dependencies", because delocate still resolves `@rpath/libblasius.0.1.dylib` through the Consumer's `LC_RPATH` (`@loader_path/../blasius/lib`), and that path is not in the Consumer's own wheel. It succeeds, grafting nothing and keeping the load commands and `LC_RPATH`, with either the library directory on `DYLD_LIBRARY_PATH` (or `DYLD_FALLBACK_LIBRARY_PATH`), or `--ignore-missing-dependencies`.

## Conclusion

`-lblasius` against a versioned SONAME needs a linker-name file in the wheel's library directory. On ELF, a one-line GNU linker script `INPUT(libblasius.so.0.1)` with a relative path works on bfd, gold and lld, records the versioned SONAME, survives `auditwheel repair` and `pip install --target` unchanged, and cannot be loaded as a second instance. On Mach-O, a `.tbd` stub does the same job through `ld64.lld` and survives `delocate-wheel`. A Consumer wheel must exclude the library when it is repaired (`auditwheel repair --exclude libblasius.so.0.1`; on Mach-O, `delocate-wheel --exclude libblasius` plus the library directory on `DYLD_LIBRARY_PATH` or `--ignore-missing-dependencies`), or the repair tool grafts a private copy.

## Limits

- **Apple's own linker was not run.** ld-1167 has since read both TBD v4 and v5, on an Intel Mac (macOS 15.8.5); ld-1267 is untested.
- **delocate on macOS was not run here**, including `codesign`. It has since passed on the same Intel Mac, not on Apple Silicon ([release checks](../WHEELS.md#release-checks)).

## Used by

- [ADR 0005: C-only ABI with a header-only C++ wrapper](../adr/0005-c-only-abi-with-header-only-cpp-wrapper.md)
- [Development guide: linker-name shims](../DEVELOPMENT.md#linker-name-shims)
- [Shipping a shared C library in a wheel for other wheels to link](shared-lib-wheel-linking.md)
