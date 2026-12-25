#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Build or reuse the Shipped baseline under a local cache.

Computes a cache key from everything that changes the artefact (OpenBLAS tag
and SHA-256, platform, compiler, OpenBLAS flags, the threading variant, the
OpenBLAS TARGET and NUM_THREADS, widths, LAPACK flavour, the Fortran compiler
of a Fortran build, and a hash of the pipeline scripts), then either reuses the artefact under
``~/.cache/blasius/baseline/<key>`` or builds it with ext/baseline as a
top-level CMake project. The last line on stdout is the BLASIUS_BASELINE_DIR
to configure BLASius with:

    cmake -S . -B build -DBLASIUS_BASELINE_DIR="$(python3 tools/ci/baseline.py)"

The OpenBLAS build tree is kept per "static key" (the key without the
pipeline-script hash), so changing only the rename step relinks without
rebuilding OpenBLAS.

Nothing in the key or the cache layout depends on the checkout path: the
pipeline is hashed by content, and CMake is run on a copy of ext/baseline (and
of any toolchain file) kept under the cache at a fixed per-static-key path, so
a build tree started from one worktree is valid from any other.

The Linux wheel baseline (--manylinux-flang) is built by a
stage: the pinned LLVM release (ext/baseline/llvm.pin) runs in an Ubuntu docker
container and builds against a sysroot taken from the pinned manylinux_2_28
image. The stage checks the glibc floor of its output, and the wheel build then
only reuses it (--reuse-only) from inside the stock manylinux_2_28 container.

Standard library only.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import re
import shlex
import shutil
import subprocess
import sys
import urllib.request
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
BASELINE_SRC = REPO / "ext" / "baseline"
# Files whose content defines the pipeline; any change gives a new key.
PIPELINE_FILES = (
    BASELINE_SRC / "CMakeLists.txt",
    BASELINE_SRC / "fortran.cmake",
    BASELINE_SRC / "rename.cmake",
    BASELINE_SRC / "openblas.pin",
    BASELINE_SRC / "openblas_fixes.cmake",
    BASELINE_SRC / "openblas_targets.txt",
    BASELINE_SRC / "openblas_cores.txt",
    BASELINE_SRC / "llvm.pin",
    Path(__file__).resolve(),
)


def log(msg: str) -> None:
    print(f"[baseline] {msg}", file=sys.stderr, flush=True)


def read_pin(name: str = "openblas.pin") -> dict[str, str]:
    pin = {}
    for line in (BASELINE_SRC / name).read_text().splitlines():
        m = re.match(r"^([a-z0-9_]+)=(.*)$", line)
        if m:
            pin[m.group(1)] = m.group(2)
    return pin


def default_flags() -> str:
    """BLASIUS_OPENBLAS_FLAGS default, read from the CMake so they never drift."""
    text = (BASELINE_SRC / "CMakeLists.txt").read_text()
    m = re.search(r'set\(BLASIUS_OPENBLAS_FLAGS\s+"([^"]*)"', text)
    if not m:
        raise SystemExit("cannot find BLASIUS_OPENBLAS_FLAGS default in ext/baseline/CMakeLists.txt")
    return m.group(1)


def num_threads() -> str:
    """The pinned OpenBLAS NUM_THREADS, read from the CMake."""
    text = (BASELINE_SRC / "CMakeLists.txt").read_text()
    m = re.search(r"set\(_blasius_openblas_num_threads\s+(\d+)\)", text)
    if not m:
        raise SystemExit("cannot find _blasius_openblas_num_threads in ext/baseline/CMakeLists.txt")
    return m.group(1)


def openblas_target(flags: str, toolchain: str | None) -> str:
    """The OpenBLAS TARGET the build gets, as ext/baseline/CMakeLists.txt picks it.

    A TARGET=... flag wins; otherwise openblas_targets.txt by processor: the
    toolchain file's CMAKE_SYSTEM_PROCESSOR for a cross build, else this
    machine's. "" when the processor is not listed.
    """
    for flag in flags.split(";"):
        if flag.startswith("TARGET="):
            return flag[len("TARGET="):]
    processor = platform.machine()
    if toolchain:
        m = re.search(r"set\(\s*CMAKE_SYSTEM_PROCESSOR\s+\"?([^\s\")]+)", Path(toolchain).read_text())
        if m:
            processor = m.group(1)
    for line in (BASELINE_SRC / "openblas_targets.txt").read_text().splitlines():
        fields = line.split()
        if fields and not fields[0].startswith("#") and fields[0] == processor.lower():
            return fields[1]
    return ""


def missing_cores(processor: str, nm_output: str) -> list[str]:
    """The kernel tables of openblas_cores.txt that a library lacks, from what nm prints for it."""
    for line in (BASELINE_SRC / "openblas_cores.txt").read_text().splitlines():
        name, *cores = line.split() or ["#"]
        if name == processor:
            return [c for c in cores if not re.search(rf" [dD] gotoblas_{c}$", nm_output, re.M)]
    return []


def openblas_dep() -> str:
    """The FetchContent dependency name. It names the OpenBLAS source directory
    the cached build trees were configured from, so a rename needs new trees."""
    text = (BASELINE_SRC / "CMakeLists.txt").read_text()
    m = re.search(r"set\(BLASIUS_OPENBLAS_DEP\s+(\w+)\)", text)
    if not m:
        raise SystemExit("cannot find BLASIUS_OPENBLAS_DEP in ext/baseline/CMakeLists.txt")
    return m.group(1)


def version_line(path: str) -> str:
    try:
        out = subprocess.run([path, "--version"], capture_output=True, text=True, check=True).stdout
        return out.splitlines()[0] if out else ""
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def compiler_id(cc: str) -> str:
    path = shutil.which(cc) or cc
    return f"{os.path.realpath(path)} {version_line(path)}"


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def platform_defaults() -> tuple[str, str]:
    """(flavour, Fortran compiler) for this platform, from lapack/platform_defaults.txt.

    Same file and same fallback (C, gfortran) as ext/baseline/fortran.cmake.
    """
    flavour, fc = "C", "gfortran"
    plat = f"{sys.platform}-{platform.machine()}".lower()
    table = BASELINE_SRC / "lapack" / "platform_defaults.txt"
    for line in table.read_text().splitlines():
        fields = line.split()
        if not fields or fields[0].startswith("#") or fields[0] != plat:
            continue
        if (len(fields) not in (2, 3) or fields[1] not in ("C", "Fortran")
                or fields[2:] not in ([], ["gfortran"], ["flang"])):
            raise SystemExit(f"{table}: bad line for {plat}: {line!r}")
        flavour = fields[1]
        fc = fields[2] if len(fields) == 3 else fc
    return flavour, fc


# LLVM Flang's --version line; distributions may put their name first
# ("Debian flang-new version 19.1.7", "Homebrew flang version 23.1.6").
FLANG_VERSION = re.compile(r"^(?:\S+ )?(?:flang|flang-new) version (\d+)")


def fortran_kind(path: str, version_line: str) -> str:
    """gfortran or flang (LLVM Flang), from the compiler's --version line.

    CMake checks the same at configure time from the compiler ID (fortran.cmake);
    this only lets the key name the kind. Classic and AOCC Flang are refused,
    like any other compiler.
    """
    if version_line.startswith("GNU Fortran"):
        return "gfortran"
    if FLANG_VERSION.match(version_line):
        return "flang"
    raise SystemExit(f"Fortran compiler {path} ({version_line!r}) is not supported: use gfortran "
                     "or LLVM Flang (flang, flang-new); classic and AOCC Flang are refused")


def flang_floor() -> int:
    """The oldest LLVM Flang major the baseline accepts, from fortran.cmake."""
    text = (BASELINE_SRC / "fortran.cmake").read_text()
    m = re.search(r"set\(_blasius_flang_floor (\d+)\)", text)
    if not m:
        raise SystemExit("cannot find _blasius_flang_floor in ext/baseline/fortran.cmake")
    return int(m.group(1))


def flang_error(what: str) -> SystemExit:
    """The same message as fortran.cmake's for a missing or too old Flang."""
    plat = f"{sys.platform}-{platform.machine()}".lower()
    return SystemExit(
        f"{what} The Shipped baseline on {plat} is Fortran LAPACK built with LLVM Flang "
        f"(ADR 0011). Either install LLVM Flang {flang_floor()} or newer (docs/DEVELOPMENT.md "
        "lists the packages), or choose another baseline explicitly: --fortran-compiler gfortran "
        "(BLASIUS_FORTRAN_COMPILER=gfortran, the fallback for source builds) or --lapack c "
        "(BLASIUS_LAPACK_FLAVOUR=C). Nothing is chosen automatically.")


def check_flang_floor(path: str, version_line: str) -> None:
    m = FLANG_VERSION.match(version_line)
    if m and int(m.group(1)) < flang_floor():
        raise flang_error(f"{path} is LLVM Flang {m.group(1)} ({version_line}), below the "
                          f"floor of {flang_floor()}.")


def fortran_inputs(args: argparse.Namespace, default_kind: str) -> tuple[str, str]:
    """(kind, identity) of the Fortran compiler a Fortran build uses.

    An explicit compiler (--fc, or $FC) is its own kind. Otherwise the kind
    (--fortran-compiler, else the platform default) is looked up on PATH under
    the names fortran.cmake looks for.
    """
    wanted = None if args.fortran_compiler == "auto" else args.fortran_compiler
    if args.fc:
        path = shutil.which(args.fc) or args.fc
    else:
        kind = wanted or default_kind
        names = ("gfortran",) if kind == "gfortran" else ("flang", "flang-new")
        path = next((shutil.which(n) for n in names if shutil.which(n)), None)
        # No silent fallback: a missing compiler is an error.
        if not path and kind == "flang":
            raise flang_error("LLVM Flang (flang or flang-new) was not found on PATH.")
        if not path:
            raise SystemExit("The Fortran compiler gfortran was not found on PATH: install it, "
                             "or name one with --fc")
    line = version_line(path)
    kind = fortran_kind(path, line)
    if args.fc and wanted and kind != wanted:
        raise SystemExit(f"--fc {args.fc} is {kind}, not {wanted} (--fortran-compiler)")
    if kind == "flang":
        check_flang_floor(path, line)
    return kind, compiler_id(path)


# ---- Linux wheel baseline: LLVM release toolchain + manylinux_2_28 sysroot ---
#
# ADR 0011 and docs/WHEELS.md. The official LLVM release compiler needs
# glibc 2.34, so it cannot run inside the manylinux_2_28 container. A stage
# outside it runs the release clang/flang in an Ubuntu container and points
# them at a sysroot copied from the manylinux_2_28 image (--sysroot: headers
# and libraries for C and Fortran objects and for the link), so every baseline
# object sees glibc 2.28. The cache key carries the LLVM release (version and
# SHA-256) and the sysroot image digest; the wheel build, in the stock
# manylinux_2_28 container, derives the same key and only reuses the result.

STAGE_MOUNT = "/stage"                 # in the stage container: llvm/ and sysroot/
STAGE_CACHE = "/root/.cache/blasius"   # the baseline cache, as the wheel container sees it
STAGE_PREFIX = "blasius-baseline"      # docker container names; only these are ever run


def stage_arch() -> str:
    machine = platform.machine().lower()
    if sys.platform != "linux" or machine not in ("x86_64", "amd64", "aarch64", "arm64"):
        raise SystemExit("--manylinux-flang builds the Linux wheel baseline: Linux x86_64 or aarch64 only")
    return "aarch64" if machine in ("aarch64", "arm64") else "x86_64"


class StagePins:
    """ext/baseline/llvm.pin for this architecture, and the paths the stage uses."""

    def __init__(self) -> None:
        pin = read_pin("llvm.pin")
        self.arch = stage_arch()
        self.version = pin["version"]
        self.url = pin[f"{self.arch}_url"]
        self.sha256 = pin[f"{self.arch}_sha256"]
        self.stage_image = pin["stage_image"]
        self.sysroot_image = pin[f"sysroot_image_{self.arch}"]
        self.glibc_floor = pin["glibc_floor"]
        self.gcc_toolset = pin["gcc_toolset"]
        self.gcc_version = pin["gcc_version"]
        m = re.search(r"@sha256:([0-9a-f]{64})$", self.sysroot_image)
        if not m:
            raise SystemExit(f"{BASELINE_SRC / 'llvm.pin'}: sysroot_image_{self.arch} is not pinned by digest")
        self.sysroot_digest = m.group(1)
        self.triple = f"{self.arch}-redhat-linux"
        self.tarball = self.url.rsplit("/", 1)[1]
        self.llvm_dir_name = self.tarball.removesuffix(".tar.xz")
        # Paths inside the stage container; fixed, so the toolchain file and so
        # the cache key never depend on where the cache lives on the host.
        self.llvm = f"{STAGE_MOUNT}/llvm/{self.llvm_dir_name}"
        self.sysroot = f"{STAGE_MOUNT}/sysroot/{self.sysroot_digest[:16]}"

    def toolchain_text(self) -> str:
        gcc = f"{self.sysroot}/usr/lib/gcc/{self.triple}/{self.gcc_version}"
        return (
            "# Generated by tools/ci/baseline.py (--manylinux-flang).\n"
            "# Release clang and flang against the manylinux_2_28 sysroot: C and Fortran objects and\n"
            "# the link see glibc 2.28 headers and libraries, never the host's.\n"
            f'set(_blasius_sysroot_flags "--sysroot={self.sysroot} --gcc-install-dir={gcc}")\n'
            'set(CMAKE_C_FLAGS_INIT "${_blasius_sysroot_flags}")\n'
            'set(CMAKE_Fortran_FLAGS_INIT "${_blasius_sysroot_flags}")\n'
            'set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld")\n'
            'set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld")\n'
            'set(CMAKE_MODULE_LINKER_FLAGS_INIT "-fuse-ld=lld")\n')


def stage_dir_of(args: argparse.Namespace) -> Path:
    return Path(args.stage_dir or Path(args.cache_dir) / "manylinux-flang")


def sha256_stream(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


# What the stage needs from the release tarball: the compilers, the linker,
# binutils-like tools, and the resource directory (headers, flang modules, the
# PIC flang-rt archive). The full tarball unpacks to about 12 GB.
LLVM_MEMBERS = ("bin/clang", "bin/clang-[0-9]*", "bin/flang", "bin/flang-[0-9]*", "bin/flang-new",
                "bin/lld", "bin/ld.lld", "bin/llvm-ar", "bin/llvm-ranlib", "bin/llvm-nm",
                "bin/llvm-objcopy", "bin/llvm-readelf", "lib/clang")


def ensure_llvm(pins: StagePins, stage: Path) -> None:
    """Download the pinned LLVM release (SHA-256 checked) and unpack what the stage needs."""
    done = stage / "llvm" / pins.llvm_dir_name / ".complete"
    if done.exists():
        return
    dl = stage / "dl"
    dl.mkdir(parents=True, exist_ok=True)
    tarball = dl / pins.tarball
    if not tarball.exists() or sha256_stream(tarball) != pins.sha256:
        part = tarball.with_suffix(".part")
        log(f"downloading {pins.url}")
        with urllib.request.urlopen(pins.url, timeout=120) as r, open(part, "wb") as f:
            shutil.copyfileobj(r, f, 1 << 20)
        part.rename(tarball)
    if sha256_stream(tarball) != pins.sha256:
        raise SystemExit(f"{tarball} does not match the pinned SHA-256 {pins.sha256}")
    target = stage / "llvm" / pins.llvm_dir_name
    shutil.rmtree(target, ignore_errors=True)
    (stage / "llvm").mkdir(parents=True, exist_ok=True)
    members = [f"{pins.llvm_dir_name}/{m}" for m in LLVM_MEMBERS]
    run(["tar", "-xJf", str(tarball), "-C", str(stage / "llvm"), "--wildcards", *members])
    target.joinpath(".complete").touch()


# Copies the glibc headers and libraries and the gcc-toolset's crt files and
# libgcc out of the manylinux_2_28 image. The Fortran, quadmath and OpenMP
# runtimes of the toolset are left out on purpose: nothing of ours may link them.
SYSROOT_SCRIPT = r"""
set -e
out=/out
mkdir -p $out/usr/lib/gcc/{triple}
cp -a /usr/include /usr/lib64 $out/usr/
ln -s usr/lib64 $out/lib64
ln -s usr/lib64 $out/lib
cp -a /opt/rh/{toolset}/root/usr/lib/gcc/{triple}/{gccver} $out/usr/lib/gcc/{triple}/{gccver}
cd $out/usr/lib/gcc/{triple}/{gccver}
rm -rf include finclude libgfortran* libquadmath* libgomp* libitm* libcaf* libisl* \
       libsanitizer* libgcov* libstdc++* libsupc++* libatomic* *.spec
rpm -q glibc glibc-devel > $out/.glibc
echo "{image}" > $out/.image
chown -R {uid}:{gid} $out
"""


def docker(*argv: str) -> None:
    run(["docker", *argv])


def ensure_sysroot(pins: StagePins, stage: Path, cpus: str) -> None:
    final = stage / "sysroot" / pins.sysroot_digest[:16]
    if (final / ".complete").exists():
        return
    tmp = stage / "sysroot" / f"{pins.sysroot_digest[:16]}.tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    tmp.mkdir(parents=True)
    script = SYSROOT_SCRIPT.format(triple=pins.triple, toolset=pins.gcc_toolset, gccver=pins.gcc_version,
                                   image=pins.sysroot_image, uid=os.getuid(), gid=os.getgid())
    docker("run", "--rm", "--name", f"{STAGE_PREFIX}-sysroot", f"--cpuset-cpus={cpus}",
           "-v", f"{tmp}:/out", pins.sysroot_image, "sh", "-c", script)
    shutil.rmtree(final, ignore_errors=True)
    tmp.rename(final)
    (final / ".complete").touch()


# Run as root in the Ubuntu container: the tools it needs, then baseline.py
# again with --in-stage, then the files back to the invoking user. libquadmath0
# is a run-time need of the x86_64 release compiler binaries themselves (a tool of
# the build, in no output): the baseline links and ships neither it nor libgfortran.
# Ubuntu has no libquadmath0 for aarch64.
# libc6-dev: OpenBLAS runs the bare compiler, without the sysroot flags, to ask
# whether it can make the AVX-512 (or SVE) kernels, and that needs C headers.
STAGE_PACKAGES = "python3 python3-pip binutils perl make ca-certificates libc6-dev"


def stage_packages(arch: str) -> str:
    return STAGE_PACKAGES + (" libquadmath0" if arch == "x86_64" else "")


STAGE_SCRIPT = r"""
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends {packages} > /dev/null
pip3 install -q --no-cache-dir cmake=={cmake} ninja=={ninja} > /dev/null 2>&1
rc=0
python3 /src/tools/ci/baseline.py {args} || rc=$?
find {chown} -user 0 -exec chown {uid}:{gid} {{}} +
exit $rc
"""


def stage_in_container(args: argparse.Namespace, pins: StagePins) -> None:
    """Build the baseline in the Ubuntu stage container (needs docker)."""
    if not shutil.which("docker"):
        raise SystemExit(
            "The Linux wheel baseline is not in the cache and docker is not available here to build it: "
            "run `python3 tools/ci/baseline.py --manylinux-flang` once on a host with docker "
            "(docs/WHEELS.md), then repeat this step.")
    stage = stage_dir_of(args)
    ensure_llvm(pins, stage)
    ensure_sysroot(pins, stage, args.stage_cpus)
    inner = ["--manylinux-flang", "--in-stage", "--cache-dir", STAGE_CACHE, "--widths", args.widths,
             "--threading", args.threading, "--jobs", str(args.jobs)]
    if args.flags is not None:
        inner += ["--flags", args.flags]
    if args.version:
        inner += ["--version", args.version]
    pip_pin = read_pin("llvm.pin")
    cache_src = args.cache_volume or str(Path(args.cache_dir))
    chown = STAGE_MOUNT if args.cache_volume else f"{STAGE_MOUNT} {STAGE_CACHE}"
    script = STAGE_SCRIPT.format(args=" ".join(shlex.quote(a) for a in inner), uid=os.getuid(),
                                 gid=os.getgid(), chown=chown, cmake=pip_pin["stage_cmake"],
                                 ninja=pip_pin["stage_ninja"], packages=stage_packages(pins.arch))
    if not args.cache_volume:
        Path(cache_src).mkdir(parents=True, exist_ok=True)
    docker("run", "--rm", "--name", f"{STAGE_PREFIX}-stage", "--network=host",
           f"--cpuset-cpus={args.stage_cpus}",
           "-v", f"{cache_src}:{STAGE_CACHE}", "-v", f"{stage}:{STAGE_MOUNT}",
           "-v", f"{REPO}:/src:ro", pins.stage_image, "sh", "-c", script)


def stage_check_toolchain(pins: StagePins) -> None:
    """In the stage container: the pinned release is what runs."""
    for tool in ("clang", "flang"):
        line = version_line(f"{pins.llvm}/bin/{tool}")
        if f"version {pins.version}" not in line:
            raise SystemExit(f"{pins.llvm}/bin/{tool} says {line!r}, not the pinned LLVM {pins.version}")


def stage_check_output(pins: StagePins, staging: Path) -> None:
    """Before the stage output is marked complete: its build record, the kernel tables, the glibc floor."""
    record = json.loads((staging / "lib" / "blasius" / "baseline-build.json").read_text())
    if record.get("lapack_flavour") != "Fortran" or record.get("fortran_compiler") != "flang" \
            or f"version {pins.version}" not in (record.get("fortran_compiler_version") or ""):
        raise SystemExit(f"baseline-build.json is not Fortran + LLVM Flang {pins.version}: {record}")
    for lib in sorted((staging / "lib" / "blasius").glob("libblasius_openblas_*.so")):
        symbols = subprocess.run([f"{pins.llvm}/bin/llvm-nm", str(lib)], capture_output=True, text=True, check=True).stdout
        if missing := missing_cores(pins.arch, symbols):
            raise SystemExit(f"{lib.name} has no kernels for {', '.join(missing)} (ext/baseline/openblas_cores.txt)")
    run([sys.executable, str(Path(__file__).resolve().parent / "check_glibc_floor.py"),
         "--floor", pins.glibc_floor, str(staging / "lib" / "blasius")])


def key_inputs(args: argparse.Namespace) -> dict[str, str]:
    pin = read_pin()
    version = args.version or pin["version"]
    default_flavour, default_fc = platform_defaults()
    flavour = {"auto": default_flavour, "c": "C", "fortran": "Fortran"}[args.lapack]
    extra: dict[str, str] = {}
    if args.manylinux_flang:
        # The wheel baseline: the pinned LLVM release against the manylinux_2_28
        # sysroot. Its identity is the pins, not a path or a --version line, so
        # the wheel container (which has no compiler) derives the same key.
        if args.lapack == "c" or args.fortran_compiler == "gfortran" or args.fc or args.toolchain \
                or args.cc != os.environ.get("CC", "cc"):
            raise SystemExit("--manylinux-flang is Fortran LAPACK built with the pinned LLVM release "
                             "(llvm.pin): it takes no --lapack c, --fortran-compiler gfortran, --fc, "
                             "--cc or --toolchain")
        pins = StagePins()
        flavour = "Fortran"
        fc_kind, fc_id = "flang", f"llvm-release {pins.version} sha256:{pins.sha256} flang"
        cc_id = f"llvm-release {pins.version} sha256:{pins.sha256} clang"
        toolchain_id = hashlib.sha256(pins.toolchain_text().encode()).hexdigest()
        extra = {"llvm_release": f"{pins.version} sha256:{pins.sha256}",
                 "sysroot_image": pins.sysroot_image, "stage_packages": stage_packages(pins.arch)}
    else:
        # C_LAPACK builds no Fortran, so no Fortran compiler splits its cache.
        fc_kind, fc_id = fortran_inputs(args, default_fc) if flavour == "Fortran" else ("", "")
        cc_id = compiler_id(args.cc)
        toolchain_id = sha256_file(Path(args.toolchain)) if args.toolchain else ""
    flags = args.flags if args.flags is not None else default_flags()
    inputs = {
        "openblas_version": version,
        "openblas_dep": openblas_dep(),
        "openblas_sha256": pin["sha256"] if version == pin["version"] else "unpinned",
        "platform": f"{sys.platform}-{platform.machine()}",
        "compiler": cc_id,
        "toolchain": toolchain_id,
        "flags": flags,
        "threading": args.threading,
        "target": openblas_target(flags, args.toolchain),
        "num_threads": num_threads(),
        "lapack": flavour,
        "fortran_compiler": fc_kind,
        "fortran_compiler_id": fc_id,
        "widths": args.widths,
    }
    inputs.update(extra)
    return inputs


def digest(obj: dict[str, str]) -> str:
    return hashlib.sha256(json.dumps(obj, sort_keys=True).encode()).hexdigest()[:16]


def keys(args: argparse.Namespace) -> tuple[str, str, dict[str, str]]:
    inputs = key_inputs(args)
    static_key = digest(inputs)
    full = dict(inputs)
    full["pipeline"] = hashlib.sha256(
        b"".join(sha256_file(p).encode() for p in PIPELINE_FILES)).hexdigest()
    return static_key, digest(full), full


def sync_tree(src: Path, dst: Path) -> None:
    """Mirror src into dst, rewriting only files whose content differs.

    Unchanged files keep their mtime, so the build tree sees no spurious change.
    """
    dst.mkdir(parents=True, exist_ok=True)
    wanted = set()
    for f in sorted(src.rglob("*")):
        rel = f.relative_to(src)
        wanted.add(rel)
        if f.is_dir():
            (dst / rel).mkdir(exist_ok=True)
        elif not (dst / rel).exists() or (dst / rel).read_bytes() != f.read_bytes():
            shutil.copyfile(f, dst / rel)
    for f in sorted(dst.rglob("*"), reverse=True):
        if f.relative_to(dst) not in wanted:
            shutil.rmtree(f) if f.is_dir() else f.unlink()


def run(cmd: list[str]) -> None:
    log("$ " + " ".join(cmd))
    subprocess.run(cmd, check=True, stdout=sys.stderr)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--cache-dir", default=os.environ.get(
        "BLASIUS_CACHE_DIR", str(Path.home() / ".cache" / "blasius")))
    p.add_argument("--widths", default="both", choices=["lp64", "ilp64", "both"])
    p.add_argument("--flags", default=None,
                   help="BLASIUS_OPENBLAS_FLAGS (NAME=VALUE;...); default: the CMake default")
    p.add_argument("--threading", default="pthreads", choices=["pthreads", "openmp", "serial"],
                   help="BLASIUS_BASELINE_THREADING: the OpenBLAS threading variant (default pthreads)")
    p.add_argument("--lapack", default="auto", type=str.lower, choices=["auto", "c", "fortran"],
                   help="BLASIUS_LAPACK_FLAVOUR: c (C_LAPACK), fortran, or auto = the platform default")
    p.add_argument("--fortran-compiler", default="auto", choices=["auto", "gfortran", "flang"],
                   help="BLASIUS_FORTRAN_COMPILER of a Fortran build: gfortran, flang (LLVM Flang), "
                        "or auto = --fc if given, else the platform default")
    p.add_argument("--fc", default=os.environ.get("FC") or None,
                   help="explicit Fortran compiler for a Fortran build (CMAKE_Fortran_COMPILER; default $FC)")
    p.add_argument("--version", default=None, help="BLASIUS_OPENBLAS_VERSION override")
    p.add_argument("--cc", default=os.environ.get("CC", "cc"))
    p.add_argument("--toolchain", default=None, help="CMake toolchain file (cross builds)")
    p.add_argument("--generator", default="Ninja" if shutil.which("ninja") else None)
    p.add_argument("--jobs", type=int, default=8,
                   help="jobs per nested OpenBLAS build (default 8; never nproc)")
    p.add_argument("--manylinux-flang", action="store_true",
                   help="the Linux wheel baseline: Fortran LAPACK built with the pinned "
                        "LLVM release against a manylinux_2_28 sysroot (ext/baseline/llvm.pin), in a "
                        "docker stage; reused from the cache when present")
    p.add_argument("--reuse-only", action="store_true",
                   help="with --manylinux-flang: never build; fail when the cache lacks the baseline "
                        "(the wheel build, which runs inside manylinux_2_28, uses this)")
    p.add_argument("--stage-dir", default=None,
                   help="with --manylinux-flang: where the LLVM release and the sysroot are kept "
                        "(default <cache-dir>/manylinux-flang)")
    p.add_argument("--cache-volume", default=None,
                   help="with --manylinux-flang: a docker volume to hold the baseline cache instead of "
                        "--cache-dir (the local wheel tests share blasius-wheel-cache with cibuildwheel)")
    p.add_argument("--stage-cpus", default="0-7",
                   help="with --manylinux-flang: --cpuset-cpus of the stage containers (physical cores)")
    p.add_argument("--in-stage", action="store_true", help=argparse.SUPPRESS)
    p.add_argument("--print-key", action="store_true",
                   help="print the cache key and its inputs, build nothing")
    args = p.parse_args()

    static_key, full_key, inputs = keys(args)
    if args.print_key:
        print(json.dumps({"key": full_key, "static_key": static_key, "inputs": inputs},
                         indent=2, sort_keys=True))
        return 0

    root = Path(args.cache_dir) / "baseline"
    final = root / full_key
    baseline_dir = final / "lib" / "blasius"
    if (final / ".complete").exists():
        log(f"reusing {final}")
        print(baseline_dir)
        return 0

    pins = StagePins() if args.manylinux_flang else None
    if pins and not args.in_stage:
        if args.reuse_only:
            raise SystemExit(
                f"The Linux wheel baseline {full_key} is not in {root}. Build the stage first, on a host "
                "with docker: `python3 tools/ci/baseline.py --manylinux-flang` (docs/WHEELS.md). "
                "Nothing falls back to another baseline.")
        stage_in_container(args, pins)
        if args.cache_volume:  # the cache is inside the docker volume: the stage printed the path
            return 0
        if not (final / ".complete").exists():
            raise SystemExit(f"the stage finished without producing {final}")
        print(baseline_dir)
        return 0

    build = root / f"build-{static_key}"
    staging = root / f"{full_key}.tmp"
    shutil.rmtree(staging, ignore_errors=True)
    log(f"building into {final} (OpenBLAS build tree {build})")
    # Fixed, checkout-independent source and toolchain paths for the build tree.
    src = root / f"src-{static_key}"
    sync_tree(BASELINE_SRC, src / "baseline")
    toolchain = None
    if pins:
        stage_check_toolchain(pins)
        args.cc = f"{pins.llvm}/bin/clang"
        args.fc = f"{pins.llvm}/bin/flang"
        toolchain = src / "toolchain" / "manylinux-flang.cmake"
        toolchain.parent.mkdir(parents=True, exist_ok=True)
        toolchain.write_text(pins.toolchain_text())
    elif args.toolchain:
        toolchain = src / "toolchain" / Path(args.toolchain).name
        toolchain.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(args.toolchain, toolchain)
    cfg = ["cmake", "-S", str(src / "baseline"), "-B", str(build),
           f"-DCMAKE_C_COMPILER={args.cc}",
           f"-DCMAKE_INSTALL_PREFIX={staging}",
           "-DCMAKE_INSTALL_LIBDIR=lib",
           f"-DBLASIUS_BASELINE_WIDTHS={args.widths}",
           f"-DBLASIUS_OPENBLAS_FLAGS={inputs['flags']}",
           f"-DBLASIUS_BASELINE_THREADING={inputs['threading']}",
           f"-DBLASIUS_LAPACK_FLAVOUR={inputs['lapack']}",
           f"-DBLASIUS_OPENBLAS_VERSION={inputs['openblas_version']}",
           f"-DBLASIUS_BASELINE_JOBS={args.jobs}",
           # The stage container's CMake caches differ in absolute paths from a host
           # build's: it keeps its own FetchContent directory.
           "-DFETCHCONTENT_BASE_DIR=" + str(root / ("src-manylinux" if pins else "src") / inputs["openblas_version"])]
    if inputs["lapack"] == "Fortran":
        cfg.append(f"-DBLASIUS_FORTRAN_COMPILER={inputs['fortran_compiler']}")
        if args.fc:
            cfg.append(f"-DCMAKE_Fortran_COMPILER={shutil.which(args.fc) or args.fc}")
    if args.generator and not (build / "CMakeCache.txt").exists():
        cfg += ["-G", args.generator]
    if toolchain:
        cfg.append(f"-DCMAKE_TOOLCHAIN_FILE={toolchain}")
    run(cfg)
    run(["cmake", "--build", str(build), "--parallel", str(args.jobs)])
    run(["cmake", "--install", str(build)])
    if not (staging / "lib" / "blasius").is_dir():
        raise SystemExit(f"cmake --install put no lib/blasius/ under {staging}: "
                         "the baseline's install rules did not run")
    if pins:
        stage_check_output(pins, staging)
    (staging / "key.json").write_text(json.dumps(
        {"key": full_key, "static_key": static_key, "inputs": inputs}, indent=2, sort_keys=True))
    (staging / ".complete").touch()
    shutil.rmtree(final, ignore_errors=True)
    staging.rename(final)
    print(baseline_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
