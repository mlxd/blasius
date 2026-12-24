# SPDX-License-Identifier: Apache-2.0
"""Pack a wheel from a BLASius wheel-layout library directory, run
`auditwheel show` and `auditwheel repair` on it, and require both linker-name
shims (libblasius.so, libblasius_override.so) to come out byte for byte
unchanged, still regular files and still beside their real libraries.

tests/shims_check.cmake runs it (shims_wheel_layout, when -DAUDITWHEEL is given):

    python -I -B -m pytest audit_wheel.py --auditwheel <path> --libdir <dir> --work <scratch>
"""
import base64
import hashlib
import platform
import shutil
import subprocess
import zipfile
from pathlib import Path

import pytest

SHIMS = ("libblasius.so", "libblasius_override.so")


def record_line(arcname, data):
    digest = base64.urlsafe_b64encode(hashlib.sha256(data).digest()).rstrip(b"=").decode()
    return f"{arcname},sha256={digest},{len(data)}"


def pack(wheel, payload, dist="blasius", version="0.1.0"):
    """payload: {arcname: bytes}. Writes a minimal valid wheel."""
    tag = f"py3-none-linux_{platform.machine()}"
    info = f"{dist}-{version}.dist-info"
    payload = dict(payload)
    payload[f"{info}/METADATA"] = f"Metadata-Version: 2.1\nName: {dist}\nVersion: {version}\n".encode()
    payload[f"{info}/WHEEL"] = (
        f"Wheel-Version: 1.0\nGenerator: blasius-test\nRoot-Is-Purelib: false\nTag: {tag}\n"
    ).encode()
    record = [record_line(name, data) for name, data in payload.items()]
    record.append(f"{info}/RECORD,,")
    payload[f"{info}/RECORD"] = ("\n".join(record) + "\n").encode()
    with zipfile.ZipFile(wheel, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in payload.items():
            entry = zipfile.ZipInfo(name)
            entry.external_attr = (0o755 if ".so" in name and name.rsplit("/", 1)[-1] not in SHIMS else 0o644) << 16
            z.writestr(entry, data)
    return f"{dist}-{version}-{tag}.whl"


def run(cmd):
    result = subprocess.run(cmd, capture_output=True, text=True)
    print(result.stdout + result.stderr)
    return result.returncode


@pytest.fixture(scope="module")
def auditwheel(request):
    return request.config.getoption("--auditwheel")


@pytest.fixture(scope="module")
def work(request):
    work = request.config.getoption("--work")
    shutil.rmtree(work, ignore_errors=True)
    (work / "in").mkdir(parents=True)
    return work


@pytest.fixture(scope="module")
def payload(request):
    """{arcname: bytes} of the wheel: the library directory's libblasius*.so* under blasius/lib/."""
    libdir = request.config.getoption("--libdir")
    payload = {"blasius/__init__.py": b""}
    for f in sorted(libdir.glob("libblasius*.so*")):
        assert not f.is_symlink(), f"{f} is a symlink; the wheel layout has none"
        payload[f"blasius/lib/{f.name}"] = f.read_bytes()
    missing = [s for s in SHIMS if f"blasius/lib/{s}" not in payload]
    assert not missing, f"{missing} missing from {libdir}"
    return payload


@pytest.fixture(scope="module")
def wheel(work, payload):
    name = pack(work / "in" / "blasius.whl", payload)
    wheel = work / "in" / name
    (work / "in" / "blasius.whl").rename(wheel)
    return wheel


@pytest.fixture(scope="module")
def repaired(auditwheel, work, wheel):
    """The members of the one wheel `auditwheel repair` writes, {arcname: bytes}."""
    assert run([auditwheel, "repair", "-w", str(work / "out"), str(wheel)]) == 0, "auditwheel repair failed"
    out = list((work / "out").glob("*.whl"))
    assert len(out) == 1, f"expected one repaired wheel, found {out}"
    with zipfile.ZipFile(out[0]) as z:
        return {n: z.read(n) for n in z.namelist()}


def test_auditwheel_show(auditwheel, wheel):
    assert run([auditwheel, "show", str(wheel)]) == 0, "auditwheel show failed"


@pytest.mark.parametrize("shim", SHIMS)
def test_repair_keeps_shim(repaired, payload, shim):
    arc = f"blasius/lib/{shim}"
    assert arc in repaired, f"{arc} is gone after repair"
    assert repaired[arc] == payload[arc], f"{arc} changed during repair:\n{repaired[arc]!r}"


def test_repair_grafts_nothing(repaired):
    grafted = sorted(n for n in repaired if ".libs/" in n)
    assert not grafted, f"repair grafted libraries: {grafted}"
