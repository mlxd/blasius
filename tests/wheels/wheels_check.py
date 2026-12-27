# SPDX-License-Identifier: Apache-2.0
"""Build the `blasius` sdist and wheels and the two Consumer wheels, and check
them (CTest label `wheels`, the `wheels` workflow preset).

Run with pytest by tests/wheels/CMakeLists.txt with the repo tooling venv's
interpreter, which holds the pinned pytest, build, cibuildwheel, auditwheel,
scikit-build-core, nanobind, meson-python, meson and ninja. Each test below is one CTest test: wheels.<name>
runs `pytest wheels_check.py::test_<name>` (a `-` in the name is `_`), with the
options of conftest.py. The CTest fixtures are noted.

    config          static: the cibuildwheel configuration of both projects
                    (all three platforms), the licence metadata, the fake
                    and meson-python Consumers' pins and --exclude names
                    against the version
    glibc-floor     the glibc-floor check (tools/ci/check_glibc_floor.py) fails a
                    library built against the host's glibc (host cc, no sysroot) and
                    passes one that needs nothing above 2.28
    stage           [fixture] the Linux baseline stage (baseline.py --manylinux-flang):
                    Fortran + the pinned LLVM Flang in baseline-build.json, the
                    glibc floor passes on its output, a deliberate host-header build
                    with the release clang fails the check, and the output sits in
                    the docker volume the wheel build reuses
    sdist           [fixture] build the sdist; no OpenBLAS or Reference-LAPACK
                    inside, the pins and the baseline script are, the licence
                    metadata
    openblas-source [fixture] the pinned OpenBLAS tarball (SHA-256 checked),
                    for the offline builds
    cibuildwheel    [fixture] cp312-abi3 and cp314t manylinux_2_28 wheels (this
                    host's architecture) from the sdist, in a container, with the configured
                    repair; keeps each unrepaired wheel for comparison
    audit           every wheel: auditwheel show, the platform tag, the
                    -lblasius shims unchanged by repair, nothing grafted, one
                    real libblasius, both baselines, the relocatable pkg-config
                    files, no LGPL runtime, licence metadata, and the PyPI
                    100 MB per-file limit (sizes printed)
    free-threaded   the cp314t wheel: tag, free-threaded extension
    consumer-build  [fixture] the fake Consumer with cibuildwheel, repaired
                    with --exclude (configured) and, for `duplicate`, without
    consumer        the --exclude wheel holds no libblasius; installed beside
                    the blasius wheel it imports, calls through BLASius, and
                    /proc/self/maps shows one libblasius
    duplicate       the wheel repaired without --exclude vendors a renamed
                    libblasius: exactly one duplicate-instance Warning naming
                    both paths
    meson-consumer-build  [fixture] the meson-python Consumer, built by its
                    build-wheel.sh in the manylinux_2_28 image with no network:
                    meson-python, meson and ninja (pinned) and the blasius
                    wheel from one wheelhouse, dependency('blasius') through
                    PKG_CONFIG_PATH=blasius.get_pkgconfig_dir(), repaired with
                    --exclude
    meson-consumer  the wheel holds no libblasius; pkg-config with the
                    installed wheel's get_pkgconfig_dir() gives paths inside
                    site-packages; installed beside the blasius wheel it
                    imports, calls through BLASius, one libblasius mapped
    sdist-offline   with the network cut (unshare -rn), the sdist builds with
                    BLASIUS_LAPACK_SRC and BLASIUS_OPENBLAS_SRC in SKBUILD_CMAKE_DEFINE
    sdist-sha       a wrong SHA-256 in the sdist's pin fails the build (the
                    tarball comes from a local file:// URL); the right one
                    configures
    sdist-platform  an unsupported platform fails at configure with a clear
                    message, and so does a static or one-width wheel

A check that cannot run here skips with a reason that CTest's
SKIP_REGULAR_EXPRESSION matches, so CTest reports it Skipped. Standard library
and pytest only (tomllib: Python >= 3.11).
"""

from __future__ import annotations

import hashlib
import json
import os
import platform
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tomllib
import urllib.request
import zipfile
from pathlib import Path

import pytest

PYPI_LIMIT = 100 * 1000 * 1000  # PyPI's default per-file upload limit (100 MB)
LICENSE_EXPRESSION = "Apache-2.0 AND BSD-3-Clause AND BSD-3-Clause-Open-MPI AND BSD-2-Clause-Views AND Apache-2.0 WITH LLVM-exception"
LICENSE_FILES = ["LICENSE", "LICENSES/Apache-2.0.txt", "LICENSES/BSD-2-Clause-Views.txt",
                 "LICENSES/BSD-3-Clause-Open-MPI.txt", "LICENSES/BSD-3-Clause.txt",
                 "LICENSES/LLVM-exception.txt", "NOTICE"]
# Runtimes a wheel must not carry or need: LGPL without a linking exception
# (libquadmath), or a Fortran/OpenMP runtime the C_LAPACK pthreads baseline has
# no business pulling in.
FORBIDDEN_LIBS = re.compile(r"libquadmath|libgfortran|libgomp|libiomp|libomp\b|libflang", re.I)
# NEEDED entries any manylinux wheel may have, plus libblasius itself.
SYSTEM_NEEDED = re.compile(r"^(libc|libm|libdl|libpthread|librt|libstdc\+\+|libgcc_s|ld-linux[-\w]*)\.so[.\d]*$")
LIBBLASIUS_MAP = re.compile(r"^libblasius(-[0-9a-f]+)?\.so\.\d")
DUPLICATE_WARNING = "libblasius is loaded twice"
# The processors the containers may use: eight physical cores, or what a smaller machine has.
CPUS = os.environ.get("BLASIUS_WHEEL_CPUS", "0-7")
CONTAINER_CACHE = "blasius-wheel-cache"  # docker volume holding the container's baseline cache
ARCH = platform.machine()  # x86_64 here; aarch64 on a native arm64 Linux host (a release check)
PLATFORM = f"manylinux_{ARCH}"  # cibuildwheel identifier suffix
POLICY = f"manylinux_2_28_{ARCH}"
# The meson-python Consumer's build tools, pinned in requirements-dev.txt.
MESON_TOOLS = ("meson-python", "meson", "ninja")
# The pkg-config files in the blasius wheel's lib/pkgconfig (cmake/BLASiusPkgConfig.cmake).
PC_NAMES = ("blasius", "blasius-compat", "blasius-compat64", "blasius-override", "blasius-fortran", "blasius-fortran64")


# The prefix of every skip reason: the tests' CTest SKIP_REGULAR_EXPRESSION.
SKIP_TAG = "BLASIUS_SKIP"


def skip(reason: str) -> None:
    pytest.skip(f"{SKIP_TAG}: {reason}")


def run(cmd: list, *, env: dict | None = None, cwd: Path | None = None, expect_fail: bool = False,
        quiet: bool = False) -> str:
    print("+ " + " ".join(str(c) for c in cmd), flush=True)
    p = subprocess.run([str(c) for c in cmd], env=env, cwd=cwd, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
    if expect_fail:
        if p.returncode == 0:
            print(p.stdout)
            pytest.fail(f"expected failure, but it succeeded: {cmd}")
        return p.stdout
    if p.returncode != 0:
        print(p.stdout)
        pytest.fail(f"command failed ({p.returncode}): {cmd}")
    if not quiet:
        print(p.stdout[-6000:])
    return p.stdout


def child_env(**extra: str) -> dict:
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("PYTHON", "BLASIUS_", "__BLASIUS_", "VIRTUAL_ENV", "LD_PRELOAD",
                                "LD_LIBRARY_PATH", "CIBW_", "SKBUILD_", "PIP_"))}
    env.update(extra)
    return env


def soversion_of(version: str) -> str:
    major, minor, _ = version.split(".", 2)
    return f"{major}.{minor}"


def pip_version(version: str) -> str:
    """How a file name and pip spell `version`: a development build is 0.N.P-dev here, 0.N.P.dev0 there."""
    return version.removesuffix("-dev") + (".dev0" if version.endswith("-dev") else "")


def load_toml(path: Path) -> dict:
    return tomllib.loads(path.read_text())


def state(work: Path, name: str) -> dict:
    p = work / f"{name}.json"
    assert p.exists(), f"{p} is missing: its fixture test did not run"
    return json.loads(p.read_text())


def save_state(work: Path, name: str, data: dict) -> None:
    (work / f"{name}.json").write_text(json.dumps(data, indent=1))
    print(json.dumps(data, indent=1))


def fresh(d: Path) -> Path:
    if d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True)
    return d


def mb(n: int) -> str:
    return f"{n / 1e6:.1f} MB"


def need_docker() -> None:
    if not shutil.which("docker"):
        skip("docker is not installed; the manylinux_2_28 builds need it")
    p = subprocess.run(["docker", "info"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if p.returncode != 0:
        skip("`docker info` fails: the docker daemon is not reachable for this user")


def offline_prefix() -> list[str]:
    """`unshare -rn`: a user and network namespace with no network at all."""
    if not shutil.which("unshare"):
        skip("no unshare(1): cannot cut the network for the offline build")
    p = subprocess.run(["unshare", "-rn", "true"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if p.returncode != 0:
        skip("`unshare -rn` is not permitted here (unprivileged user namespaces are off)")
    return ["unshare", "-rn"]


def wheel_tags(zf: zipfile.ZipFile, dist_info: str) -> list[str]:
    return [ln.split(":", 1)[1].strip() for ln in zf.read(f"{dist_info}/WHEEL").decode().splitlines()
            if ln.startswith("Tag:")]


def dist_info_of(zf: zipfile.ZipFile) -> str:
    dis = {n.split("/", 1)[0] for n in zf.namelist() if n.split("/", 1)[0].endswith(".dist-info")}
    assert len(dis) == 1, f"expected one .dist-info, found {dis}"
    return dis.pop()


def check_license_metadata(text: str, where: str) -> None:
    expr = re.findall(r"^License-Expression: (.*)$", text, re.M)
    assert expr == [LICENSE_EXPRESSION], f"{where}: License-Expression {expr}, expected [{LICENSE_EXPRESSION}]"
    files = sorted(re.findall(r"^License-File: (.*)$", text, re.M))
    assert files == sorted(LICENSE_FILES), f"{where}: License-File {files}, expected {sorted(LICENSE_FILES)}"
    assert "Description-Content-Type: text/markdown" in text and "# BLASius" in text, f"{where}: no page for PyPI"
    print(f"{where}: License-Expression {LICENSE_EXPRESSION}; {len(files)} License-File entries")


def cibuildwheel_env(engine_args: list[str], **extra: str) -> dict:
    """The environment for one local cibuildwheel run in a manylinux container.

    docker, not rootless podman: --cpuset-cpus needs the cpuset cgroup controller,
    which a rootless user session doesn't get. The container is limited to
    BLASIUS_WHEEL_CPUS (the eight physical cores), uses the host network (bridge networking fails on some
    hosts) and does not mount the host filesystem.
    """
    engine = (f"docker; create_args: --network=host --cpuset-cpus={CPUS} " + " ".join(engine_args)
              + "; disable_host_mount: true")
    return child_env(CIBW_CONTAINER_ENGINE=engine, CIBW_PLATFORM="linux",
                     CMAKE_BUILD_PARALLEL_LEVEL=os.environ.get("BLASIUS_WHEEL_JOBS", "8"),
                     CIBW_ENVIRONMENT_PASS_LINUX="CMAKE_BUILD_PARALLEL_LEVEL", **extra)


def highlights(log: str) -> None:
    """The lines of a cibuildwheel log that are evidence: repair, audit, smoke test."""
    keys = re.compile(r"Building cp|Running audit command|abi3_audit:|ABI violations|New filename tags|"
                      r"blasius_cblas_ddot|GIL stays|: OK$|Excluding|Grafting|Built \d+ wheel")
    print("cibuildwheel highlights:")
    for ln in log.splitlines():
        if keys.search(ln):
            print("  " + ln.strip())


# ---- config -----------------------------------------------------------------

def test_config(a) -> None:
    src = Path(a.src)
    version = a.version
    major, minor, patch = (int(x) for x in version.removesuffix("-dev").split("."))
    sov = soversion_of(version)
    py = load_toml(src / "pyproject.toml")

    proj = py["project"]
    assert proj["license"] == LICENSE_EXPRESSION, f"project.license {proj['license']!r}"
    assert proj["license-files"] == ["LICENSE", "NOTICE", "LICENSES/*.txt"], f"license-files {proj['license-files']}"
    defs = py["tool"]["scikit-build"]["cmake"]["define"]
    for k, v in {"BLASIUS_SHARED": "ON", "BLASIUS_BASELINE_LINK": "shared", "BLASIUS_BASELINE_WIDTHS": "both",
                 "BLASIUS_WHEEL_LAYOUT": "ON", "CMAKE_INSTALL_LIBDIR": "lib"}.items():
        assert defs.get(k) == v, f"pyproject cmake.define {k} = {defs.get(k)!r}, expected {v!r}"
    assert "BLASIUS_LAPACK_FLAVOUR" not in defs, (
        "pyproject still pins BLASIUS_LAPACK_FLAVOUR: the interim C_LAPACK pin is removed")
    print("pyproject: licence expression and files; shared libblasius, both shared baselines, wheel layout; "
          "no LAPACK flavour pin")

    cibw = py["tool"]["cibuildwheel"]
    assert "cp312-*" in cibw["build"], f"cibuildwheel build {cibw['build']} lacks cp312-* (abi3)"
    ft = [b for b in cibw["build"] if re.fullmatch(r"cp3\d+t-\*", b)]
    assert ft, f"cibuildwheel build {cibw['build']} has no free-threaded selector"
    assert "*-musllinux_*" in cibw.get("skip", []), "musllinux is not skipped"
    assert "BLASIUS_BASELINE_DIR" in json.dumps(cibw.get("config-settings", {})), (
        "config-settings do not pass the cached Shipped baseline")
    assert "tests/wheels/smoke.py" in cibw.get("test-command", ""), "no smoke test-command"
    assert "tests/wheels/abi3_audit.py {abi3_wheel}" in cibw.get("audit-command", ""), (
        "the abi3 audit does not run on the extension modules")
    linux, mac = cibw["linux"], cibw["macos"]
    assert linux["archs"] == ["native"], f"linux archs {linux['archs']}: build natively, never emulated"
    for arch in ("x86_64", "aarch64"):
        assert linux.get(f"manylinux-{arch}-image") == "manylinux_2_28", f"manylinux-{arch}-image"
    assert "tools/ci/baseline.py" in linux["before-all"] and "tools/ci/baseline.py" in mac["before-all"], (
        "before-all does not use the tools/ci/baseline.py cache")
    assert "--manylinux-flang --reuse-only" in linux["before-all"] and "--lapack" not in linux["before-all"], (
        f"linux before-all {linux['before-all']!r}: it must reuse the --manylinux-flang stage output")
    assert linux["repair-wheel-command"].startswith("auditwheel repair "), "linux repair is not auditwheel"
    pin = read_llvm_pin(src)
    for arch in ("x86_64", "aarch64"):
        assert re.fullmatch(r"[0-9a-f]{64}", pin.get(f"{arch}_sha256", "")) is not None, (
            f"llvm.pin {arch}_sha256 is not a SHA-256")
        assert f"llvmorg-{pin['version']}/" in pin[f"{arch}_url"] and f"-{pin['version']}-" in pin[f"{arch}_url"], (
            f"llvm.pin {arch}_url is not LLVM {pin['version']}")
        assert re.search(rf"manylinux_2_28_{arch}@sha256:[0-9a-f]{{64}}$", pin[f"sysroot_image_{arch}"]) is not None, (
            f"llvm.pin sysroot_image_{arch} is not pinned by hash")
    assert re.search(r"@sha256:[0-9a-f]{64}$", pin["stage_image"]) is not None, (
        "llvm.pin stage_image is not pinned by hash")
    assert pin["glibc_floor"] == "2.28", f"llvm.pin glibc_floor {pin['glibc_floor']}"
    print(f"llvm.pin: LLVM {pin['version']} (x86_64 and aarch64 SHA-256 pinned), stage and sysroot images pinned, "
          f"glibc floor {pin['glibc_floor']}")
    assert mac["archs"] == ["arm64"], f"macos archs {mac['archs']}"
    assert mac.get("environment", {}).get("MACOSX_DEPLOYMENT_TARGET") == "15.0", "macOS floor is not 15.0"
    assert mac["repair-wheel-command"].startswith("delocate-wheel "), "macOS repair is not delocate-wheel"
    print(f"blasius cibuildwheel: {cibw['build']}; linux {linux['archs']} manylinux_2_28 x86_64+aarch64; "
          f"macOS arm64, 15.0, delocate")

    fc = load_toml(src / "tests" / "wheels" / "fake_consumer" / "pyproject.toml")
    # `.dev0`: the development build of this series satisfies the pin too.
    pin = f"blasius>={major}.{minor}.{{P}}.dev0,<{major}.{minor + 1}"
    pin_re = re.compile(rf"^blasius>={major}\.{minor}\.(\d+)\.dev0,<{major}\.{minor + 1}$")
    for where, reqs in (("build-system.requires", fc["build-system"]["requires"]),
                        ("dependencies", fc["project"]["dependencies"])):
        pins = [r for r in reqs if r.startswith("blasius")]
        m = pin_re.match(pins[0]) if len(pins) == 1 else None
        assert m is not None and int(m.group(1)) <= patch, (
            f"fake Consumer {where} pins {pins}, expected {pin} with P <= {patch}")
    fl, fm = fc["tool"]["cibuildwheel"]["linux"], fc["tool"]["cibuildwheel"]["macos"]
    assert f"--exclude libblasius.so.{sov} " in fl["repair-wheel-command"], (
        f"fake Consumer auditwheel repair lacks --exclude libblasius.so.{sov}: {fl['repair-wheel-command']}")
    assert "--exclude libblasius " in fm["repair-wheel-command"] and "DYLD_LIBRARY_PATH" in fm["repair-wheel-command"], (
        "fake Consumer delocate-wheel lacks --exclude libblasius with DYLD_LIBRARY_PATH")
    assert fm.get("environment", {}).get("MACOSX_DEPLOYMENT_TARGET") == "15.0", "fake Consumer macOS floor"
    print(f"fake Consumer: pins {fc['project']['dependencies']}; --exclude libblasius.so.{sov} "
          f"(auditwheel), --exclude libblasius + DYLD_LIBRARY_PATH (delocate)")

    mdir = src / "tests" / "wheels" / "meson_consumer"
    mc = load_toml(mdir / "pyproject.toml")
    assert mc["build-system"]["build-backend"] == "mesonpy", "meson Consumer build-backend"
    for where, reqs in (("build-system.requires", mc["build-system"]["requires"]),
                        ("dependencies", mc["project"]["dependencies"])):
        pins = [r for r in reqs if r.startswith("blasius")]
        m = pin_re.match(pins[0]) if len(pins) == 1 else None
        assert m is not None and int(m.group(1)) <= patch, (
            f"meson Consumer {where} pins {pins}, expected {pin} with P <= {patch}")
    tools = {re.split(r"[<>=!~ ]", r, maxsplit=1)[0] for r in mc["build-system"]["requires"]}
    assert set(MESON_TOOLS) <= tools, f"meson Consumer build-system.requires {tools} lacks {set(MESON_TOOLS) - tools}"
    mb_text = (mdir / "meson.build").read_text()
    assert f"version: ['>={major}.{minor}.0', '<{major}.{minor + 1}']" in mb_text, (
        f"meson.build's dependency('blasius') version range is not >={major}.{minor}.0, <{major}.{minor + 1}")
    sh = (mdir / "build-wheel.sh").read_text()
    assert f"auditwheel repair --exclude libblasius.so.{sov} " in sh, (
        f"build-wheel.sh: auditwheel repair lacks --exclude libblasius.so.{sov}")
    assert re.search(r"DYLD_LIBRARY_PATH=.*\\\n\s*delocate-wheel --exclude libblasius ", sh) is not None, (
        "build-wheel.sh: delocate-wheel lacks --exclude libblasius with DYLD_LIBRARY_PATH")
    assert "blasius.get_pkgconfig_dir()" in sh and "--no-build-isolation" in sh, (
        "build-wheel.sh: PKG_CONFIG_PATH is not get_pkgconfig_dir(), or the build is isolated")
    print(f"meson Consumer: pins {mc['project']['dependencies']}, requires {sorted(tools)}; "
          f"--exclude libblasius.so.{sov} (auditwheel), --exclude libblasius + DYLD_LIBRARY_PATH (delocate)")

    reqs = (src / "tools" / "ci" / "requirements-dev.txt").read_text()
    for name in ("cibuildwheel", "auditwheel", "build", *MESON_TOOLS):
        assert re.search(rf"^{name}==\S+$", reqs, re.M) is not None, f"requirements-dev.txt does not pin {name}"
    print(f"requirements-dev.txt pins cibuildwheel, auditwheel, build and {', '.join(MESON_TOOLS)}")


def read_llvm_pin(src: Path) -> dict:
    pin = {}
    for line in (src / "ext" / "baseline" / "llvm.pin").read_text().splitlines():
        m = re.match(r"^([a-z0-9_]+)=(.*)$", line)
        if m:
            pin[m.group(1)] = m.group(2)
    return pin


def load_baseline_module(src: Path):
    """tools/ci/baseline.py as a module, for its StagePins (the stage's pinned paths and flags)."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("blasius_baseline_tool", src / "tools" / "ci" / "baseline.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def pytest_wheels(src: Path, work: Path) -> tuple[str, Path]:
    """The pinned pytest requirement and a wheelhouse holding it.

    tools/ci/bootstrap.py reads the pin from requirements-dev.txt and fetches
    it with its dependencies into <work>/pytest-wheels once per build
    directory; cibuildwheel's test environments install from there offline.
    """
    import importlib.util
    spec = importlib.util.spec_from_file_location("blasius_bootstrap_tool", src / "tools" / "ci" / "bootstrap.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    house = work / "pytest-wheels"
    try:
        return mod.wheelhouse(house), house
    except subprocess.CalledProcessError:
        skip(f"could not fetch the pinned pytest into {house} (offline, with nothing in pip's cache?)")


# ---- glibc-floor ------------------------------------------------------------

THREAD_C = """#include <pthread.h>
static void *f(void *a) { return a; }
int blasius_probe(void) { pthread_t t; pthread_create(&t, 0, f, 0); return pthread_join(t, 0); }
"""
OLD_C = "#include <string.h>\nint blasius_probe(const char *s) { return (int)strlen(s); }\n"


def test_glibc_floor(a) -> None:
    src = Path(a.src)
    tool = src / "tools" / "ci" / "check_glibc_floor.py"
    work = fresh(Path(a.work) / "glibc-floor")
    (work / "thread.c").write_text(THREAD_C)
    (work / "old.c").write_text(OLD_C)
    run([a.cc, "-shared", "-fPIC", work / "thread.c", "-o", work / "thread.so"])
    run([a.cc, "-shared", "-fPIC", work / "old.c", "-o", work / "old.so"])
    ours = [sys.executable, tool, "--readelf", a.readelf]
    needs = run([a.readelf, "--wide", "--dyn-syms", work / "thread.so"], quiet=True)
    if not re.search(r"pthread_create@GLIBC_2\.(29|[3-9]\d)", needs):
        skip("this host's glibc binds pthread_create at or below 2.28: a host-header build cannot show the failure")
    out = run(ours + ["--floor", "2.28", work / "thread.so"], expect_fail=True)
    assert "pthread_create@GLIBC_2." in out, f"the failure does not name the symbol: {out}"
    print("a library built with this host's glibc (pthread_create above 2.28) fails the floor check")
    run(ours + ["--floor", "2.28", work / "old.so"])
    print("a library needing nothing above GLIBC_2.28 passes")
    run(ours + ["--floor", "2.99", work / "thread.so"])
    print("the floor is a parameter: the same library passes a higher floor")


# ---- stage ------------------------------------------------------------------

STAGE_PROBE = r"""
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends gcc libc6-dev binutils python3 > /dev/null
cd /w
cc=%(llvm)s/bin/clang
# The release clang with this container's own glibc headers and libraries: the mistake the stage guards against.
$cc -shared -fPIC -fuse-ld=lld host.c -o host.so
# The same source through the stage's flags (the toolchain file's sysroot).
$cc %(flags)s -shared -fPIC -fuse-ld=lld host.c -o sysroot.so
python3 /src/tools/ci/check_glibc_floor.py --floor %(floor)s sysroot.so
if python3 /src/tools/ci/check_glibc_floor.py --floor %(floor)s host.so; then
    echo "the host-header build passed the floor check" >&2
    exit 1
fi
echo HOST_HEADER_BUILD_REJECTED
"""


def test_stage(a) -> None:
    need_docker()
    src = Path(a.src)
    work = fresh(Path(a.work) / "stage")
    mod = load_baseline_module(src)
    pins = mod.StagePins()
    tool = [sys.executable, src / "tools" / "ci" / "baseline.py", "--manylinux-flang",
            "--cache-volume", CONTAINER_CACHE, "--stage-cpus", CPUS]
    key = json.loads(run(tool + ["--print-key"], quiet=True))["key"]
    run(tool)  # builds the stage output into the docker volume (or reuses it)
    stage_dir = Path.home() / ".cache" / "blasius" / "manylinux-flang"
    cache_mount = f"{CONTAINER_CACHE}:/root/.cache/blasius:ro"
    base = f"/root/.cache/blasius/baseline/{key}"
    image = f"quay.io/pypa/manylinux_2_28_{ARCH}:latest"
    run(["docker", "pull", "--quiet", image])  # else the first `docker run` mixes its progress into the output
    record = json.loads(run(["docker", "run", "--rm", "--name", "blasius-wheels-record", "-v", cache_mount, image,
                             "cat", f"{base}/lib/blasius/baseline-build.json"], quiet=True))
    assert record["lapack_flavour"] == "Fortran" and record["fortran_compiler"] == "flang", (
        f"baseline-build.json is not Fortran + Flang: {record}")
    assert f"version {pins.version}" in record["fortran_compiler_version"], (
        f"baseline-build.json names {record['fortran_compiler_version']}, not LLVM {pins.version}")
    print(f"baseline-build.json: {record['lapack_flavour']}, {record['fortran_compiler']} "
          f"({record['fortran_compiler_version']}), widths {record['widths']}, threading {record['threading']}")
    # The floor check on the stage output, run from the stock manylinux_2_28 container the wheel build uses.
    out = run(["docker", "run", "--rm", "--name", "blasius-wheels-floor", "-v", cache_mount, "-v", f"{src}:/src:ro", image,
               "/opt/python/cp312-cp312/bin/python", "/src/tools/ci/check_glibc_floor.py", "--floor", pins.glibc_floor,
               f"{base}/lib/blasius"])
    assert out.count("ok   ") >= 2 and "FAIL" not in out, f"glibc floor check output: {out}"
    # Every kernel table, the AVX-512 ones too: OpenBLAS leaves out what its compiler check rejects.
    for wd in ("lp64", "ilp64"):
        lib = f"{base}/lib/blasius/libblasius_openblas_{wd}.so"
        symbols = run(["docker", "run", "--rm", "--name", "blasius-wheels-cores", "-v", cache_mount, image, "nm", lib], quiet=True)
        missing = mod.missing_cores(ARCH, symbols)
        assert not missing, f"the {wd} baseline has no kernels for {missing}"
    print("both baselines have every kernel table of ext/baseline/openblas_cores.txt")
    # The deliberate host-header build, with the release clang in the stage image.
    (work / "host.c").write_text(THREAD_C)
    flags = f"--sysroot={pins.sysroot} --gcc-install-dir={pins.sysroot}/usr/lib/gcc/{pins.triple}/{pins.gcc_version}"
    (work / "probe.sh").write_text(STAGE_PROBE % {"llvm": pins.llvm, "flags": flags, "floor": pins.glibc_floor})
    out = run(["docker", "run", "--rm", "--name", "blasius-wheels-probe", "--network=host", f"--cpuset-cpus={CPUS}",
               "-v", f"{stage_dir}:{mod.STAGE_MOUNT}:ro", "-v", f"{src}:/src:ro", "-v", f"{work}:/w", pins.stage_image,
               "sh", "/w/probe.sh"])
    assert "HOST_HEADER_BUILD_REJECTED" in out, "the host-header build was not rejected"
    print("the release clang against the container's own glibc headers fails the floor check; "
          "through the stage's sysroot flags it passes")
    save_state(Path(a.work), "stage", {"key": key, "record": record})


# ---- sdist ------------------------------------------------------------------

def test_sdist(a) -> None:
    work = Path(a.work)
    work.mkdir(parents=True, exist_ok=True)
    dist = fresh(work / "dist")
    run([sys.executable, "-m", "build", "--sdist", "--no-isolation", "--outdir", dist, a.src],
        env=child_env(), cwd=work)
    sdists = sorted(dist.glob("blasius-*.tar.gz"))
    assert len(sdists) == 1, f"expected one sdist, found {sdists}"
    sdist = sdists[0]
    assert sdist.name == f"blasius-{pip_version(a.version)}.tar.gz", f"sdist {sdist.name}"
    top = f"blasius-{pip_version(a.version)}"
    with tarfile.open(sdist) as tf:
        names = tf.getnames()
        pkg_info = tf.extractfile(f"{top}/PKG-INFO").read().decode()
    rel = [n[len(top) + 1:] for n in names if n.startswith(top + "/")]
    bundled = [n for n in rel if re.search(r"(^|/)(OpenBLAS[^/]*|blasius_openblas-src|openblas-src|lapack-netlib|kernel|driver|LAPACKE|CBLAS)/", n)
               or n.endswith((".a", ".so")) or "GotoBLAS" in n]
    assert not bundled, f"the sdist bundles OpenBLAS or Reference-LAPACK (or binaries): {bundled[:10]}"
    for f in ("ext/baseline/openblas.pin", "ext/baseline/openblas_fixes.cmake", "ext/ref-lapack.pin", "ext/ref-lapack.arguments",
              "ext/baseline/CMakeLists.txt", "tools/ci/baseline.py",
              "tests/wheels/smoke.py", "pyproject.toml", "CMakeLists.txt", "LICENSE", "NOTICE"):
        assert f in rel, f"the sdist lacks {f}"
    check_license_metadata(pkg_info, "sdist PKG-INFO")
    size = sdist.stat().st_size
    assert size < PYPI_LIMIT, f"sdist is {mb(size)}, over PyPI's 100 MB limit"
    print(f"sdist {sdist.name}: {len(rel)} files, {mb(size)}; no OpenBLAS or Reference-LAPACK source inside; pins and baseline script included")
    save_state(work, "sdist", {"sdist": str(sdist), "size": size})


# ---- openblas-source --------------------------------------------------------

def read_pin(src: Path) -> dict:
    pin = {}
    for line in (src / "ext" / "baseline" / "openblas.pin").read_text().splitlines():
        m = re.match(r"^([a-z0-9]+)=(.*)$", line)
        if m:
            pin[m.group(1)] = m.group(2)
    return pin


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def test_openblas_source(a) -> None:
    work = Path(a.work)
    pin = read_pin(Path(a.src))
    d = work / "openblas"
    d.mkdir(parents=True, exist_ok=True)
    tarball = d / pin["url"].rsplit("/", 1)[1]
    if not tarball.exists() or sha256(tarball) != pin["sha256"]:
        print(f"downloading {pin['url']}")
        tmp = tarball.with_suffix(".part")
        with urllib.request.urlopen(pin["url"], timeout=120) as r, open(tmp, "wb") as f:
            shutil.copyfileobj(r, f)
        tmp.rename(tarball)
    assert sha256(tarball) == pin["sha256"], f"{tarball} does not match the pinned SHA-256"
    print(f"OpenBLAS {pin['version']}: {tarball} (SHA-256 matches the pin)")
    save_state(work, "openblas", {"tarball": str(tarball), "sha256": pin["sha256"]})


# ---- cibuildwheel -----------------------------------------------------------

def test_cibuildwheel(a) -> None:
    need_docker()
    work = Path(a.work)
    sd = state(work, "sdist")
    out = fresh(work / "wheelhouse")
    configured = load_toml(Path(a.src) / "pyproject.toml")["tool"]["cibuildwheel"]["linux"]["repair-wheel-command"]
    # The configured repair, run as configured; the unrepaired wheel is kept
    # beside it (cibuildwheel copies /output back) so `audit` can compare them.
    repair = f"mkdir -p /output/unrepaired && cp {{wheel}} /output/unrepaired/ && {configured}"
    # The smoke test's pytest, at the pinned version, installed offline from
    # the wheelhouse mounted read-only into the container.
    pin, house = pytest_wheels(Path(a.src), work)
    volumes, extra = [f"--volume={CONTAINER_CACHE}:/root/.cache/blasius", f"--volume={house}:/pytest-wheels:ro"], {}
    # The Reference-LAPACK this build fetched, so the container downloads none.
    if a.ref_lapack:
        volumes.append(f"--volume={a.ref_lapack}:/ref-lapack:ro")
        # Quoted: cibuildwheel parses this as bash and refuses a bare second "=".
        extra["CIBW_ENVIRONMENT_LINUX"] = 'SKBUILD_CMAKE_DEFINE="BLASIUS_LAPACK_SRC=/ref-lapack"'
    env = cibuildwheel_env(volumes,
                           CIBW_BUILD=f"cp312-{PLATFORM} cp314t-{PLATFORM}",
                           CIBW_REPAIR_WHEEL_COMMAND_LINUX=repair,
                           CIBW_TEST_REQUIRES=pin,
                           CIBW_TEST_ENVIRONMENT="PIP_NO_INDEX=1 PIP_FIND_LINKS=/pytest-wheels", **extra)
    log = run([Path(sys.executable).parent / "cibuildwheel", "--output-dir", out, sd["sdist"]], env=env, cwd=work)
    highlights(log)
    wheels = sorted(str(p) for p in out.glob("blasius-*.whl"))
    unrepaired = sorted(str(p) for p in (out / "unrepaired").glob("blasius-*.whl"))
    assert len(wheels) == 2 and len(unrepaired) == 2, f"wheels {wheels}, unrepaired {unrepaired}"
    save_state(work, "wheels", {"wheels": wheels, "unrepaired": unrepaired})


# ---- audit ------------------------------------------------------------------

def elf_needed(readelf: str, data: bytes, scratch: Path) -> list[str]:
    scratch.write_bytes(data)
    out = run([readelf, "-d", scratch], quiet=True)
    return re.findall(r"\(NEEDED\)\s+Shared library: \[([^]]+)\]", out)


def test_audit(a) -> None:
    work = Path(a.work)
    st = state(work, "wheels")
    sd = state(work, "sdist")
    sov = soversion_of(a.version)
    real = f"libblasius.so.{sov}"
    auditwheel = Path(sys.executable).parent / "auditwheel"
    unrepaired = {Path(p).name.split("-")[2]: Path(p) for p in st["unrepaired"]}  # by python tag
    sizes = [(Path(sd["sdist"]).name, sd["size"])]
    scratch = work / "audit.elf"
    for w in map(Path, st["wheels"]):
        print(f"== {w.name}")
        size = w.stat().st_size
        sizes.append((w.name, size))
        assert size < PYPI_LIMIT, f"{w.name} is {mb(size)}, over PyPI's 100 MB per-file limit"

        out = run([auditwheel, "show", w], env=child_env())
        assert POLICY in out, f"auditwheel show does not place {w.name} in {POLICY}"
        with zipfile.ZipFile(w) as zf:
            names = zf.namelist()
            di = dist_info_of(zf)
            tags = wheel_tags(zf, di)
            assert any(t.endswith(f"-{POLICY}") for t in tags), f"{w.name}: tags {tags}"
            assert all(t.split("-")[1] in ("abi3", "cp314t") for t in tags), f"{w.name}: tags {tags}"

            grafted = [n for n in names if re.match(r"[^/]+\.libs/", n)]
            assert not grafted, f"{w.name}: repair grafted {grafted}"
            links = [i.filename for i in zf.infolist() if stat.S_ISLNK(i.external_attr >> 16)]
            assert not links, f"{w.name}: symlinks {links}"

            pytag = w.name.split("-")[2]
            assert pytag in unrepaired, f"no unrepaired wheel for {pytag}"
            with zipfile.ZipFile(unrepaired[pytag]) as uz:
                for shim in ("libblasius.so", "libblasius_override.so"):
                    f = f"blasius/lib/{shim}"
                    assert zf.read(f) == uz.read(f), f"{w.name}: repair changed {f}"
                    assert zf.read(f)[:4] != b"\x7fELF", f"{f} is not a text shim"
            assert f"INPUT({real})" in zf.read("blasius/lib/libblasius.so").decode(), "libblasius.so shim text"
            print("repair: -lblasius shims byte-identical to the unrepaired wheel; nothing grafted")

            elves = [n for n in names if zf.read(n)[:4] == b"\x7fELF"]
            reals = [n for n in elves if LIBBLASIUS_MAP.match(n.rsplit("/", 1)[-1])]
            assert reals == [f"blasius/lib/{real}"], f"{w.name}: real libblasius files {reals}"
            for wd in ("lp64", "ilp64"):
                assert f"blasius/lib/blasius/libblasius_openblas_{wd}.so" in elves, f"{w.name}: no {wd} baseline"
                assert f"blasius/lib/libblasius_scipy_{wd}.so.{sov}" in elves, f"{w.name}: no {wd} drop-in library"
            for part in ("blas", "cblas", "lapack", "lapacke"):
                for family in ("", "64", "64_"):
                    f = f"blasius/lib/blasius/dropin/lib{part}{family}.so.3"
                    assert f in elves, f"{w.name}: no {f}"
            bad = [n for n in names if FORBIDDEN_LIBS.search(n)]
            assert not bad, f"{w.name}: carries {bad}"
            for n in elves:
                needed = elf_needed(a.readelf, zf.read(n), scratch)
                odd = [x for x in needed if not SYSTEM_NEEDED.match(x)
                       and x not in (real, f"libblasius_override.so.{sov}")
                       and not ("/dropin/" in n and x in [Path(e).name for e in elves if "/dropin/" in e])]
                assert not odd, f"{w.name}: {n} needs {odd}"
                # manylinux_2_28's glibc keeps pthread_once in libpthread.so.0: a C program
                # that links libblasius without -pthread aborts unless libblasius needs it.
                assert n != reals[0] or "libpthread.so.0" in needed, f"{w.name}: {n} does not need libpthread.so.0"
            print(f"one real libblasius ({real}), both Shipped baselines and drop-in libraries; {len(elves)} ELF files need only "
                  "system libraries and libblasius; no libquadmath, libgfortran or OpenMP runtime")
            rec = json.loads(zf.read("blasius/lib/blasius/baseline-build.json"))
            llvm = read_llvm_pin(Path(a.src))["version"]
            assert (rec["lapack_flavour"] == "Fortran" and rec["fortran_compiler"] == "flang"
                  and f"version {llvm}" in rec["fortran_compiler_version"]), (
                f"{w.name}: baseline-build.json is not Fortran + LLVM Flang {llvm}: {rec}")
            print(f"baseline-build.json: Fortran, {rec['fortran_compiler']} ({rec['fortran_compiler_version']})")
            for name in PC_NAMES:
                pc = zf.read(f"blasius/lib/pkgconfig/{name}.pc").decode()
                assert "prefix=${pcfiledir}/../..\n" in pc, f"{w.name}: {name}.pc prefix is not ${{pcfiledir}}/../.."
                assert f"Version: {a.version}\n" in pc, f"{w.name}: {name}.pc version"
            print(f"blasius/lib/pkgconfig: {', '.join(n + '.pc' for n in PC_NAMES)}, prefix ${{pcfiledir}}/../..")
            check_license_metadata(zf.read(f"{di}/METADATA").decode(), f"{w.name} METADATA")
            for f in LICENSE_FILES:
                assert f"{di}/licenses/{f}" in names, f"{w.name}: {di}/licenses/{f} is missing"
            for f in ("OpenBLAS-LICENSE", "LAPACK-LICENSE", "GotoBLAS_00License.txt"):
                assert f"blasius/lib/blasius/licenses/{f}" in names, f"{w.name}: upstream notice {f} is missing"
            print("licence files in the .dist-info and the upstream notices beside the baseline")
    scratch.unlink(missing_ok=True)
    print("\nFile sizes (PyPI default per-file limit 100 MB):")
    for name, size in sizes:
        print(f"  {name}: {size} bytes ({mb(size)})")


# ---- free-threaded ----------------------------------------------------------

def test_free_threaded(a) -> None:
    st = state(Path(a.work), "wheels")
    ft = [Path(p) for p in st["wheels"] if "-cp314t-" in Path(p).name]
    assert len(ft) == 1, f"no single cp314t wheel among {st['wheels']}"
    w = ft[0]
    assert w.name.startswith(f"blasius-{pip_version(a.version)}-cp314-cp314t-") and POLICY in w.name, f"free-threaded wheel {w.name}"
    with zipfile.ZipFile(w) as zf:
        ext = [n for n in zf.namelist() if re.fullmatch(r"blasius/_blasius\.[^/]+\.so", n)]
    assert ext == [f"blasius/_blasius.cpython-314t-{ARCH}-linux-gnu.so"], f"free-threaded extension {ext}"
    print(f"{w.name}: {ext[0]}; cibuildwheel's smoke test imported it with the GIL disabled")


# ---- consumer-build ---------------------------------------------------------

def test_consumer_build(a) -> None:
    need_docker()
    work = Path(a.work)
    st = state(work, "wheels")
    abi3 = [Path(p) for p in st["wheels"] if "-abi3-" in Path(p).name]
    assert len(abi3) == 1, f"no abi3 wheel among {st['wheels']}"
    # cibuildwheel copies its working directory into the container: a copy of
    # the fake Consumer with the blasius wheel beside it for pip --find-links.
    proj = fresh(work / "fake_consumer")
    shutil.copytree(Path(a.src) / "tests" / "wheels" / "fake_consumer", proj, dirs_exist_ok=True)
    (proj / "wheels").mkdir()
    shutil.copy2(abi3[0], proj / "wheels")
    out = fresh(work / "consumer-wheelhouse")
    configured = load_toml(proj / "pyproject.toml")["tool"]["cibuildwheel"]["linux"]["repair-wheel-command"]
    # The configured repair (--exclude), then the same wheel repaired without
    # --exclude for `duplicate`: auditwheel finds libblasius through
    # LD_LIBRARY_PATH (the unpacked blasius wheel) and vendors a renamed copy.
    vendored = ("rm -rf /tmp/bw && python -m zipfile -e /project/wheels/" + abi3[0].name + " /tmp/bw && "
                "mkdir -p /output/vendored && LD_LIBRARY_PATH=/tmp/bw/blasius/lib "
                "auditwheel repair -w /output/vendored {wheel}")
    env = cibuildwheel_env([], CIBW_BUILD=f"cp312-{PLATFORM}",
                           CIBW_ENVIRONMENT_LINUX="PIP_FIND_LINKS=/project/wheels",
                           CIBW_REPAIR_WHEEL_COMMAND_LINUX=f"{configured} && {vendored}")
    highlights(run([Path(sys.executable).parent / "cibuildwheel", "--output-dir", out, "."], env=env, cwd=proj))
    excluded = sorted(str(p) for p in out.glob("blasius_fake_consumer-*.whl"))
    vend = sorted(str(p) for p in (out / "vendored").glob("blasius_fake_consumer-*.whl"))
    assert len(excluded) == 1 and len(vend) == 1, f"consumer wheels {excluded}, vendored {vend}"
    shutil.rmtree(proj)
    save_state(work, "consumer", {"excluded": excluded[0], "vendored": vend[0], "blasius": str(abi3[0])})


# ---- consumer / duplicate ---------------------------------------------------

PROBE = r"""
import importlib, json, sys
import blasius
c = importlib.import_module(sys.argv[1])
maps = set()
with open("/proc/self/maps") as f:
    for line in f:
        i = line.find("/")
        if i >= 0:
            maps.add(line[i:].strip())
print(json.dumps({"blasius": blasius.__version__, "library": blasius.get_library(), "version": c.version(),
                  "ddot": c.ddot() if "--call" in sys.argv else None, "bound": c.library(), "maps": sorted(maps)}))
"""


def install_pair(work: Path, name: str, blasius_whl: Path, consumer_whl: Path,
                 dist: str = "blasius-fake-consumer") -> tuple[Path, Path]:
    """A fresh venv with the blasius wheel and a Consumer wheel (distribution
    `dist`), resolved by pip from just those two files (so the Consumer's pin
    must accept the wheel)."""
    links = fresh(work / f"{name}-links")
    for w in (blasius_whl, consumer_whl):
        shutil.copy2(w, links)
    venv = work / f"{name}-venv"
    if venv.exists():
        shutil.rmtree(venv)
    run([sys.executable, "-m", "venv", venv], env=child_env())
    py = venv / "bin" / "python"
    run([py, "-m", "pip", "install", "--no-index", "--find-links", links, dist], env=child_env())
    site = Path(run([py, "-c", "import sysconfig; print(sysconfig.get_paths()['platlib'])"],
                    env=child_env(), quiet=True).strip().splitlines()[-1])
    return py, site


def probe(py: Path, work: Path, module: str = "blasius_fake_consumer", call: bool = True) -> tuple[dict, str]:
    p = subprocess.run([py, "-c", PROBE, module] + (["--call"] if call else []), env=child_env(),
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       text=True, cwd=work)
    print(p.stderr, file=sys.stderr)
    assert p.returncode == 0, f"the probe failed:\n{p.stdout}\n{p.stderr}"
    return json.loads(p.stdout.strip().splitlines()[-1]), p.stderr


def blasius_maps(r: dict) -> list[str]:
    return sorted({os.path.realpath(m) for m in r["maps"] if LIBBLASIUS_MAP.match(Path(m).name)})


def check_excluded_wheel(a, w: Path, package: str, how: str, build_rpath: bool = False) -> None:
    """A Consumer wheel repaired with --exclude: no libblasius inside, nothing
    grafted, the abi3 manylinux tag, the blasius pin in Requires-Dist, and an
    extension that NEEDs libblasius.so.0.N with the rpath $ORIGIN/../blasius/lib.

    With build_rpath, absolute entries may follow it: meson-python keeps meson's
    rpath to an external dependency's lib dir (the build environment's blasius),
    which an installed extension never reaches while the $ORIGIN entry finds
    libblasius."""
    sov = soversion_of(a.version)
    with zipfile.ZipFile(w) as zf:
        names = zf.namelist()
        copies = [n for n in names if "libblasius" in n.rsplit("/", 1)[-1]]
        assert not copies, f"{w.name} contains libblasius: {copies}"
        assert not [n for n in names if re.match(r"[^/]+\.libs/", n)], f"{w.name} grafted libraries"
        meta = zf.read(f"{dist_info_of(zf)}/METADATA").decode()
        tags = wheel_tags(zf, dist_info_of(zf))
        ext = [n for n in names if re.fullmatch(rf"{package}/_core\.[^/]+\.so", n)]
        assert len(ext) == 1, f"extension {ext}"
        scratch = Path(a.work) / f"{package}.elf"
        scratch.write_bytes(zf.read(ext[0]))
    assert any(t.endswith(f"-{POLICY}") for t in tags) and all(t.split("-")[1] == "abi3" for t in tags), (
        f"{w.name}: tags {tags}")
    reqs = re.findall(r"^Requires-Dist: (.*)$", meta, re.M)
    assert any(re.fullmatch(r"blasius(<0\.\d+,>=0\.\d+\.\d+|>=0\.\d+\.\d+,<0\.\d+)", r.replace(" ", "")) for r in reqs), (
        f"Requires-Dist {reqs}")
    d = run([a.readelf, "-d", scratch], quiet=True)
    scratch.unlink()
    assert f"Shared library: [libblasius.so.{sov}]" in d, f"the extension does not NEED libblasius.so.{sov}:\n{d}"
    rp = re.findall(r"\((?:RUNPATH|RPATH)\)\s+Library r(?:un)?path: \[([^]]+)\]", d)
    entries = rp[0].split(":") if len(rp) == 1 else rp
    extra = entries[1:] if build_rpath else []
    ok = entries[:1] == ["$ORIGIN/../blasius/lib"] and entries[1:] == extra
    assert ok and all(e.startswith("/") for e in extra), (
        f"extension rpath {rp}, expected ['$ORIGIN/../blasius/lib']" + (" then absolute build paths" if build_rpath else ""))
    print(f"{w.name}: no libblasius inside, nothing grafted; {ext[0]} NEEDs libblasius.so.{sov}, rpath {entries[0]} "
          f"({how})" + (f", then the build environment's {extra}" if extra else "") + f"; Requires-Dist {reqs}")


def check_one_instance(a, py: Path, site: Path, work: Path, module: str) -> None:
    """In the venv of `py`: the Consumer imports, calls through BLASius, and the
    process holds the blasius wheel's libblasius only."""
    sov = soversion_of(a.version)
    r, err = probe(py, work, module)
    want = os.path.realpath(site / "blasius" / "lib" / f"libblasius.so.{sov}")
    assert r["version"] == r["blasius"] == a.version, f"versions: Consumer {r['version']}, blasius {r['blasius']}"
    assert r["ddot"] == 32.0, f"ddot through BLASius gave {r['ddot']}"
    assert os.path.realpath(r["bound"]) == want == os.path.realpath(r["library"]), (
        f"the Consumer is bound to {r['bound']}, blasius.get_library() is {r['library']}")
    libs = blasius_maps(r)
    assert libs == [want], f"/proc/self/maps libblasius mappings {libs}, expected [{want}]"
    assert DUPLICATE_WARNING not in err, f"duplicate-instance Warning:\n{err}"
    print(f"installed beside the blasius wheel: {module} imports, ddot through BLASius = 32, bound to {want}; "
          "/proc/self/maps shows one libblasius; no duplicate-instance Warning")


def test_consumer(a) -> None:
    if not sys.platform.startswith("linux"):
        skip("ELF and /proc/self/maps checks; the macOS run (delocate) is a release check on real hardware")
    work = Path(a.work)
    st = state(work, "consumer")
    w = Path(st["excluded"])
    check_excluded_wheel(a, w, "blasius_fake_consumer", "blasius_wheel_rpath")
    py, site = install_pair(work, "consumer", Path(st["blasius"]), w)
    check_one_instance(a, py, site, work, "blasius_fake_consumer")


def test_duplicate(a) -> None:
    if not sys.platform.startswith("linux"):
        skip("ELF and /proc/self/maps checks; Linux only")
    work = Path(a.work)
    st = state(work, "consumer")
    sov = soversion_of(a.version)
    w = Path(st["vendored"])
    with zipfile.ZipFile(w) as zf:
        copies = [n for n in zf.namelist() if re.fullmatch(rf"blasius_fake_consumer\.libs/libblasius-[0-9a-f]+\.so\.{re.escape(sov)}", n)]
    assert len(copies) == 1, f"{w.name}: expected one renamed libblasius copy, found {copies}"
    print(f"{w.name} (repaired without --exclude) vendors {copies[0]}")

    py, site = install_pair(work, "duplicate", Path(st["blasius"]), w)
    # No BLAS call: the vendored copy has no Shipped baseline beside it, so a call
    # through it finds no provider (one more cost of vendoring). The guard is the point.
    r, err = probe(py, work, call=False)
    ours = os.path.realpath(site / "blasius" / "lib" / f"libblasius.so.{sov}")
    theirs = os.path.realpath(site / copies[0])
    libs = blasius_maps(r)
    assert libs == sorted([ours, theirs]), f"libblasius mappings {libs}, expected {sorted([ours, theirs])}"
    assert os.path.realpath(r["bound"]) == theirs, f"the Consumer is bound to {r['bound']}, not its copy"
    warnings = [ln for ln in err.splitlines() if DUPLICATE_WARNING in ln]
    assert len(warnings) == 1, f"expected exactly one duplicate-instance Warning, got {len(warnings)}:\n{err}"
    line = warnings[0]
    m = re.search(rf"{DUPLICATE_WARNING} in this process: (.+?) and (.+?)\. Each instance", line)
    named = sorted(os.path.realpath(p) for p in m.groups()) if m else []
    assert named == sorted([ours, theirs]), f"the Warning names {named}, not both {ours} and {theirs}:\n{line}"
    print(f"two instances mapped; exactly one Warning, naming both paths:\n  {line}")


# ---- meson-consumer-build / meson-consumer ----------------------------------



def tool_wheels(src: Path, house: Path, names: tuple[str, ...]) -> list[str]:
    """The pins of `names` and a wheelhouse holding them with their dependencies.

    tools/ci/bootstrap.py reads each pin from requirements-dev.txt and fetches it
    into `house` once per build directory, as for pytest (pytest_wheels); the
    builds that need them then install from there with the network cut.
    """
    import importlib.util
    spec = importlib.util.spec_from_file_location("blasius_bootstrap_tool", src / "tools" / "ci" / "bootstrap.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    try:
        return [mod.wheelhouse(house, name) for name in names]
    except subprocess.CalledProcessError:
        skip(f"could not fetch the pinned {', '.join(names)} into {house} (offline, with nothing in pip's cache?)")


def manylinux_image() -> str:
    """The manylinux_2_28 image cibuildwheel builds the blasius wheel in, by digest."""
    import cibuildwheel
    cfg = Path(cibuildwheel.__file__).parent / "resources" / "pinned_docker_images.cfg"
    section = None
    for line in cfg.read_text().splitlines():
        m = re.match(r"^\[(\w+)\]$", line.strip())
        if m:
            section = m.group(1)
            continue
        m = re.match(r"^manylinux_2_28\s*=\s*(\S+)", line.strip())
        if m and section == ARCH:
            return m.group(1)
    pytest.fail(f"no manylinux_2_28 image for {ARCH} in {cfg}")


def test_meson_consumer_build(a) -> None:
    need_docker()
    src, work = Path(a.src), Path(a.work)
    st = state(work, "wheels")
    abi3 = [Path(p) for p in st["wheels"] if "-abi3-" in Path(p).name]
    assert len(abi3) == 1, f"no abi3 wheel among {st['wheels']}"
    # Everything the build installs comes from one directory: the pinned
    # meson-python, meson and ninja (with their dependencies) and the blasius wheel.
    house = work / "meson-wheels"
    pins = tool_wheels(src, house, MESON_TOOLS)
    links = fresh(work / "meson-consumer-links")
    for w in [*house.glob("*.whl"), abi3[0]]:
        shutil.copy2(w, links)
    proj = fresh(work / "meson_consumer")
    shutil.copytree(src / "tests" / "wheels" / "meson_consumer", proj, dirs_exist_ok=True)
    out = fresh(work / "meson-consumer-wheelhouse")
    # build-wheel.sh in the manylinux_2_28 image, as root with the cp312 Python
    # first on PATH, with no network at all; the files it writes are handed back
    # to this user.
    script = ("export PATH=/opt/python/cp312-cp312/bin:$PATH; rc=0; "
              "sh /project/build-wheel.sh /project /output || rc=$?; "
              f"chown -R {os.getuid()}:{os.getgid()} /project /output; exit $rc")
    log = run(["docker", "run", "--rm", "--network=none", f"--cpuset-cpus={CPUS}",
               f"--volume={proj}:/project", f"--volume={links}:/wheels:ro", f"--volume={out}:/output",
               "--env=PIP_NO_INDEX=1", "--env=PIP_FIND_LINKS=/wheels", "--env=PIP_DISABLE_PIP_VERSION_CHECK=1",
               "--env=PIP_ROOT_USER_ACTION=ignore", manylinux_image(), "sh", "-c", script],
              env=child_env(), quiet=True)
    keys = re.compile(r"^PKG_CONFIG_PATH=|^-I|Successfully installed|Run-time dependency blasius|"
                      r"BLASIUS_PKGCONFIG_LIBDIR|Excluding|Grafting|Fixed-up wheel written|Repairing|"
                      r"Created wheel for|Program ninja found|Build type:")
    print("build-wheel.sh highlights:")
    for ln in log.splitlines():
        if keys.search(ln.strip()):
            print("  " + ln.strip())

    installed = " ".join(ln for ln in log.splitlines() if "Successfully installed" in ln).replace("_", "-")
    for pin in pins:
        name, version = pin.split("==")
        assert f"{name}-{version}" in installed, f"the build did not install the pinned {pin}: {installed}"
    assert f"blasius-{pip_version(a.version)}" in installed, f"the build did not install blasius {a.version}: {installed}"
    assert re.search(rf"Run-time dependency blasius found: YES {re.escape(a.version)}", log), (
        "meson did not find blasius through pkg-config")
    m = re.search(r"BLASIUS_PKGCONFIG_LIBDIR=\[([^]]*)\]", log)
    assert m and "site-packages/blasius/lib" in m.group(1), f"blasius.pc libdir {m and m.group(1)}"
    wheels = sorted(str(p) for p in out.glob("blasius_meson_consumer-*.whl"))
    unrepaired = sorted(str(p) for p in (out / "unrepaired").glob("blasius_meson_consumer-*.whl"))
    assert len(wheels) == 1 and len(unrepaired) == 1, f"consumer wheels {wheels}, unrepaired {unrepaired}"
    print(f"built offline (docker --network=none, pip --no-index) from {', '.join(pins)} and {abi3[0].name}; "
          f"meson found blasius {a.version} through pkg-config at {m.group(1)}")
    shutil.rmtree(proj)
    save_state(work, "meson_consumer", {"wheel": wheels[0], "unrepaired": unrepaired[0], "blasius": str(abi3[0])})


def check_pkgconfig(a, py: Path, site: Path) -> None:
    """pkg-config, with PKG_CONFIG_PATH from blasius.get_pkgconfig_dir() of the
    installed wheel and no other directory searched, gives that wheel's paths."""
    pkgconf = shutil.which("pkg-config")
    if not pkgconf:
        skip("no pkg-config on PATH (the system pkgconf)")
    pcdir = run([py, "-c", "import blasius; print(blasius.get_pkgconfig_dir())"], env=child_env(),
                quiet=True).strip().splitlines()[-1]
    root = site / "blasius"
    assert os.path.realpath(pcdir) == os.path.realpath(root / "lib" / "pkgconfig"), f"get_pkgconfig_dir() {pcdir}"
    env = child_env(PKG_CONFIG_PATH=pcdir, PKG_CONFIG_LIBDIR="")

    def flags(*args: str) -> list[str]:
        out = run([pkgconf, *args], env=env, quiet=True).split()
        print(f"  pkg-config {' '.join(args)}: {' '.join(out)}")
        return out

    print(f"PKG_CONFIG_PATH={pcdir}")
    assert flags("--modversion", "blasius") == [a.version], "blasius.pc version"
    out = flags("--cflags", "--libs", "blasius")
    inc = [os.path.realpath(f[2:]) for f in out if f.startswith("-I")]
    libdirs = [os.path.realpath(f[2:]) for f in out if f.startswith("-L")]
    assert inc == [os.path.realpath(root / "include")], f"-I {inc}, expected [{root / 'include'}]"
    assert libdirs == [os.path.realpath(root / "lib")], f"-L {libdirs}, expected [{root / 'lib'}]"
    assert "-lblasius" in out, f"no -lblasius in {out}"
    for name in PC_NAMES[1:]:
        lib = "-l" + name.replace("-", "_")
        out = flags("--libs", name)
        assert lib in out and "-lblasius" in out, f"{name}: {out}"
        assert [os.path.realpath(f[2:]) for f in out if f.startswith("-L")] == [os.path.realpath(root / "lib")], (
            f"{name}: {out}")
    print(f"pkg-config: -I and -L inside {root} for {', '.join(PC_NAMES)}")


def test_meson_consumer(a) -> None:
    if not sys.platform.startswith("linux"):
        skip("ELF and /proc/self/maps checks; the macOS run (delocate) is a release check on real hardware")
    work = Path(a.work)
    st = state(work, "meson_consumer")
    w = Path(st["wheel"])
    check_excluded_wheel(a, w, "blasius_meson_consumer", "meson install_rpath", build_rpath=True)
    py, site = install_pair(work, "meson-consumer", Path(st["blasius"]), w, dist="blasius-meson-consumer")
    check_pkgconfig(a, py, site)
    check_one_instance(a, py, site, work, "blasius_meson_consumer")


# ---- sdist-offline / sdist-sha / sdist-platform -----------------------------

def pip_wheel(target: Path, out: Path, build_dir: Path, *, extra: list[str] = (), env_extra: dict | None = None,
              offline: bool = True, expect_fail: bool = False) -> str:
    cmd = (offline_prefix() if offline else []) + [
        sys.executable, "-m", "pip", "wheel", target, "--no-build-isolation", "--no-deps", "--no-index",
        "-w", out, "-C", f"build-dir={build_dir}", *extra]
    env = child_env(CMAKE_BUILD_PARALLEL_LEVEL=os.environ.get("BLASIUS_WHEEL_JOBS", "8"), **(env_extra or {}))
    return run(cmd, env=env, cwd=out.parent, expect_fail=expect_fail)


def test_sdist_offline(a, ref_lapack_dir) -> None:
    work = Path(a.work)
    sd, ob = state(work, "sdist"), state(work, "openblas")
    out = fresh(work / "dist-offline")
    bdir = work / "build-offline"
    log = pip_wheel(Path(sd["sdist"]), out, bdir,
                    env_extra={"SKBUILD_CMAKE_DEFINE":
                               f"BLASIUS_LAPACK_SRC={ref_lapack_dir};BLASIUS_OPENBLAS_SRC={ob['tarball']}"})
    wheels = sorted(out.glob("blasius-*.whl"))
    assert len(wheels) == 1, f"offline build produced {wheels}"
    with zipfile.ZipFile(wheels[0]) as zf:
        names = zf.namelist()
    for wd in ("lp64", "ilp64"):
        assert f"blasius/lib/blasius/libblasius_openblas_{wd}.so" in names, f"offline wheel lacks the {wd} baseline"
    cache = (bdir / "CMakeCache.txt").read_text()
    for option, given in (("BLASIUS_LAPACK_SRC", ref_lapack_dir), ("BLASIUS_OPENBLAS_SRC", ob["tarball"])):
        assert re.search(rf"^{option}:\w+={re.escape(str(given))}$", cache, re.M), (
            f"{option} did not reach the CMake cache")
    assert "releases/download" not in log, "the offline build tried to download the pinned tarball"
    print(f"offline (unshare -rn) sdist build with BLASIUS_LAPACK_SRC={ref_lapack_dir} and "
          f"BLASIUS_OPENBLAS_SRC={ob['tarball']}: {wheels[0].name} with both baselines")
    shutil.rmtree(bdir)
    shutil.rmtree(out)


def unpack_sdist(sdist: Path, dest: Path) -> Path:
    fresh(dest)
    with tarfile.open(sdist) as tf:
        tf.extractall(dest, filter="data")
    (root,) = [p for p in dest.iterdir() if p.is_dir()]
    return root


def set_pin(tree: Path, url: str, sha: str) -> None:
    pin = tree / "ext" / "baseline" / "openblas.pin"
    text = re.sub(r"^url=.*$", f"url={url}", pin.read_text(), flags=re.M)
    text = re.sub(r"^sha256=.*$", f"sha256={sha}", text, flags=re.M)
    pin.write_text(text)


def test_sdist_sha(a, ref_lapack_dir) -> None:
    work = Path(a.work)
    sd, ob = state(work, "sdist"), state(work, "openblas")
    root = work / "sha"
    tree = unpack_sdist(Path(sd["sdist"]), root / "src")
    url = Path(ob["tarball"]).as_uri()
    wrong = ob["sha256"][:-8] + ("0" * 8 if not ob["sha256"].endswith("0" * 8) else "1" * 8)
    set_pin(tree, url, wrong)
    out = fresh(root / "dist")
    log = pip_wheel(tree, out, root / "build-wrong", expect_fail=True,
                    env_extra={"SKBUILD_CMAKE_DEFINE": f"BLASIUS_LAPACK_SRC={ref_lapack_dir}"})
    assert re.search(r"HASH mismatch|does not match expected", log, re.I) is not None, (
        f"the build failed, but not on the SHA-256:\n{log[-4000:]}")
    assert not list(out.glob("*.whl")), "a wheel was written despite the wrong SHA-256"
    lines = log.splitlines()
    hit = next(i for i, ln in enumerate(lines) if re.search(r"(?i)hash mismatch|does not match expected", ln))
    evidence = [ln.strip() for ln in lines[max(0, hit - 4):hit + 4] if ln.strip()]
    print("wrong SHA-256 in the sdist's pin: the build fails at configure:\n  " + "\n  ".join(evidence))

    # Control: the same tree and local URL with the right SHA-256 gets past the
    # download and check (configure only; the OpenBLAS build itself is
    # sdist-offline's job).
    set_pin(tree, url, ob["sha256"])
    cfg = root / "configure-right"
    if cfg.exists():
        shutil.rmtree(cfg)
    out = run(offline_prefix() + ["cmake", "-S", tree, "-B", cfg, "-DBLASIUS_TESTS=OFF", "-DBLASIUS_EXAMPLES=OFF",
                                  f"-DBLASIUS_LAPACK_SRC={ref_lapack_dir}",
                                  f"-DFETCHCONTENT_BASE_DIR={root / 'deps'}"], env=child_env(), quiet=True)
    assert "Shipped baseline: OpenBLAS" in out, (
        f"configure with the right SHA-256 did not reach the baseline:\n{out[-3000:]}")
    print("control: the right SHA-256 from the same file:// URL configures")
    shutil.rmtree(root)


def test_sdist_platform(a) -> None:
    work = Path(a.work)
    sd = state(work, "sdist")
    root = fresh(work / "platform")
    sdist = Path(sd["sdist"])
    tc = root / "riscv64.cmake"
    tc.write_text("set(CMAKE_SYSTEM_NAME Linux)\nset(CMAKE_SYSTEM_PROCESSOR riscv64)\n"
                  f"set(CMAKE_C_COMPILER {a.cc})\nset(CMAKE_CXX_COMPILER {a.cxx})\n")
    cases = [
        ("unsupported platform (Linux riscv64)", [f"cmake.define.CMAKE_TOOLCHAIN_FILE={tc}"],
         r"does not support Linux riscv64\. Supported: Linux x86_64 and aarch64, macOS arm64 and x86_64"),
        ("static libblasius", ["cmake.define.BLASIUS_SHARED=OFF"], r"a wheel needs BLASIUS_SHARED=ON"),
        ("embedded baseline", ["cmake.define.BLASIUS_BASELINE_LINK=embedded"], r"a wheel needs BLASIUS_SHARED=ON"),
        ("one baseline width", ["cmake.define.BLASIUS_BASELINE_WIDTHS=lp64"], r"a wheel needs BLASIUS_SHARED=ON"),
    ]
    for i, (label, settings, want) in enumerate(cases):
        extra = [x for s in settings for x in ("-C", s)]
        out = fresh(root / f"dist{i}")
        log = pip_wheel(sdist, out, root / f"build{i}", extra=extra, expect_fail=True)
        flat = " ".join(log.split())  # CMake wraps and double-spaces its messages
        m = re.search(want, flat)
        assert m is not None, f"{label}: the build failed, but not with the expected message:\n{log[-4000:]}"
        assert "Shipped baseline:" not in log, f"{label}: configure got as far as the baseline"
        print(f"{label}: fails at configure, before any download: ...{m.group(0)}...")
    shutil.rmtree(root)
