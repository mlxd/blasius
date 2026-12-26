# SPDX-License-Identifier: Apache-2.0
"""blasius.dropin with the NumPy and SciPy wheels from PyPI.

Run by wheel_check.py (test_dropin) with the interpreter of a venv that has the built wheel
installed, one test per pytest process (a library, once opened, stays mapped), with the packages
of dropin_requirements.txt on PYTHONPATH.

    python -B -m pytest -s -p no:logging -p no:warnings dropin_check.py::test_<case> \
        [--fixture name=path ...]

Cases:
    alone        `import blasius` on its own puts no `scipy_` name in the global scope
    late_numpy   importing it after NumPy raises RuntimeError, and changes nothing
    late_scipy   the same after SciPy
    addon        an installed add-on acts when its trigger is imported, and is not imported before
    late_addon   importing it after an add-on's trigger raises RuntimeError
    absent       a build without the drop-in libraries raises ImportError
    results      linear algebra on the Shipped baseline: right answers, both Slots used
    bindings     every `scipy_` name of every NumPy and SciPy extension binds to BLASius
    swap         a Swap changes which library serves NumPy, and SciPy, in the same process
    bundled      the OpenBLAS files inside the two wheels as providers, and back
    mkl          opt-in (`mkl=<libmkl_rt>`): oneMKL as the provider of both
    threads      threadpool_limits reaches the provider through BLASius
    pools        fork, forkserver and spawn pools give right answers, served by BLASius
    report       half of the NumPy and SciPy extensions bound before the import: the report names
                 those and no other, as the loader's own record has it
    report_plain NumPy built for the plain names: the report says that the import changed nothing

Fixtures, by name: fortran_1 and fortran_2 (src/mgr/test_fortran_names_provider.c, whose ddot
returns its tag times the product), mkl, plain_module (tests/dropin/wheel_module.c with plain names).
"""

from __future__ import annotations

import ctypes
import importlib.util
import json
import os
import re
import subprocess
import sys
from pathlib import Path

import pytest

# The prefix of a skip reason: the CTest SKIP_REGULAR_EXPRESSION.
SKIP_TAG = "BLASIUS_SKIP"


def package_dir(name: str) -> Path:
    """The directory of an installed package, found without importing it."""
    return Path(importlib.util.find_spec(name).submodule_search_locations[0])


def in_global_scope(name: str) -> str:
    """The file whose definition of `name` a module loaded now would get, or ''."""
    class DlInfo(ctypes.Structure):
        _fields_ = [("fname", ctypes.c_char_p), ("fbase", ctypes.c_void_p), ("sname", ctypes.c_char_p),
                    ("saddr", ctypes.c_void_p)]

    dl = ctypes.CDLL(None)
    dl.dlsym.restype = ctypes.c_void_p
    dl.dlsym.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    dl.dladdr.argtypes = [ctypes.c_void_p, ctypes.POINTER(DlInfo)]
    address = dl.dlsym(None, name.encode())
    info = DlInfo()
    if not address or not dl.dladdr(address, ctypes.byref(info)):
        return ""
    return os.path.basename(info.fname.decode())


def check_results() -> None:
    """NumPy and SciPy linear algebra against its definition, REAL and COMPLEX."""
    import numpy as np
    import scipy.linalg as sl
    import scipy.sparse.linalg as ssl

    rng = np.random.default_rng(5)
    n = 120
    a = rng.standard_normal((n, n))
    z = a + 1j * rng.standard_normal((n, n))
    for m in (a, z):
        eye = np.eye(n)
        h = m + m.conj().T
        np.testing.assert_allclose(m @ m, np.einsum("ij,jk->ik", m, m), atol=1e-10)
        np.testing.assert_allclose(np.vdot(m[0], m[1]), (m[0].conj() * m[1]).sum(), atol=1e-12)
        np.testing.assert_allclose(m @ np.linalg.solve(m, eye), eye, atol=1e-9)
        w, v = np.linalg.eigh(h)
        np.testing.assert_allclose(h @ v, v * w, atol=1e-10)
        u, s, vh = np.linalg.svd(m)
        np.testing.assert_allclose((u * s) @ vh, m, atol=1e-10)
        # SciPy: through LAPACK, through the BLAS functions with a COMPLEX result, and with a
        # callback into Python (?gees).
        p, lo, up = sl.lu(m)
        np.testing.assert_allclose(p @ lo @ up, m, atol=1e-10)
        t, q, _ = sl.schur(m, output="complex", sort=lambda x: x.real < 0)
        np.testing.assert_allclose(q @ t @ q.conj().T, m, atol=1e-10)
        np.testing.assert_allclose(ssl.eigsh(h, k=3, v0=np.ones(n), return_eigenvectors=False).real,
                                   sorted(w, key=abs)[-3:], atol=1e-8)
    np.testing.assert_allclose(sl.blas.zdotc(z[0], z[1]), (z[0].conj() * z[1]).sum(), atol=1e-12)
    np.testing.assert_allclose(sl.blas.zdotu(z[0], z[1]), (z[0] * z[1]).sum(), atol=1e-12)


# The last line of every report: what it cannot know.
UNSEEN = "Not seen here: a BLAS or LAPACK built into a module, as jaxlib has from 0.12.2 on."


def active(slot) -> str:
    """The path of the Slot's Active provider; fails when nothing has called through the Slot."""
    import blasius

    info = blasius.get_slot_info(slot)
    assert info.active, f"{slot} was never used: the calls went elsewhere"
    return info.library_path


def no_bypass() -> None:
    import blasius
    import blasius.dropin

    for slot in (blasius.dense_lp64, blasius.dense_ilp64):
        assert not blasius.get_bypasses(slot), f"{slot}: {blasius.get_bypasses(slot)}"
        assert blasius.scan_bypasses(slot) == [], f"{slot}: {blasius.scan_bypasses(slot)}"
    assert blasius.dropin.report() == ("No loaded module calls another BLAS or LAPACK library than BLASius.\n" + UNSEEN)


# ---- cases ---------------------------------------------------------------------------------------

def test_alone() -> None:
    import blasius

    assert not in_global_scope("scipy_ddot_") and not in_global_scope("scipy_cblas_ddot64_")
    import blasius.dropin  # noqa: F401

    assert in_global_scope("scipy_ddot_").startswith("libblasius_scipy_lp64.so.")
    assert in_global_scope("scipy_cblas_ddot64_").startswith("libblasius_scipy_ilp64.so.")
    assert not blasius.get_slot_info(blasius.dense_ilp64).active, "the import opened a provider"
    assert "numpy" not in sys.modules, "the import imported NumPy"


def late(package: str) -> None:
    import blasius

    with pytest.raises(RuntimeError, match=f"imported after .*{package}"):
        import blasius.dropin
    assert "blasius.dropin" not in sys.modules
    assert not in_global_scope("scipy_ddot_"), "a refused import opened the drop-in libraries"
    import numpy as np

    np.linalg.inv(np.eye(8))
    assert not blasius.get_slot_info(blasius.dense_ilp64).active


def test_late_numpy() -> None:
    import numpy  # noqa: F401

    late("numpy")


def test_late_scipy() -> None:
    import scipy  # noqa: F401

    late("scipy")


def install_addon(tmp_path, monkeypatch) -> None:
    """A made-up add-on, as pip would install it, for the made-up module `fake_target`."""
    (tmp_path / "fake_addon.py").write_text("""
import blasius
def before():
    assert "blasius.dropin" in __import__("sys").modules
    blasius.fake_events = ["before"]
def after(module):
    blasius.fake_events += [module.value]
""")
    (tmp_path / "fake_target.py").write_text("import blasius\nblasius.fake_events += ['trigger']\nvalue = 'after'\n")
    info = tmp_path / "fake_addon-1.0.dist-info"
    info.mkdir()
    (info / "METADATA").write_text("Metadata-Version: 2.1\nName: fake-addon\nVersion: 1.0\n")
    (info / "entry_points.txt").write_text("[blasius.dropin]\nfake_target = fake_addon\n")
    monkeypatch.syspath_prepend(tmp_path)


def test_addon(tmp_path, monkeypatch) -> None:
    import blasius

    install_addon(tmp_path, monkeypatch)
    import blasius.dropin

    assert not {"fake_addon", "fake_target", "numpy"} & set(sys.modules)
    import fake_target  # noqa: F401

    assert blasius.fake_events == ["before", "trigger", "after"]
    check_results()
    no_bypass()


def test_late_addon(tmp_path, monkeypatch) -> None:
    import blasius

    install_addon(tmp_path, monkeypatch)
    blasius.fake_events = []
    import fake_target  # noqa: F401

    with pytest.raises(RuntimeError, match="imported after fake_target.*Import it first"):
        import blasius.dropin
    assert not in_global_scope("scipy_ddot_"), "a refused import opened the drop-in libraries"
    assert blasius.fake_events == ["trigger"] and "fake_addon" not in sys.modules


def test_absent() -> None:
    import blasius._layout

    blasius._layout.DROPIN_LIBRARIES = ()
    with pytest.raises(ImportError, match="no drop-in libraries"):
        import blasius.dropin  # noqa: F401


def test_results() -> None:
    import blasius
    import blasius.dropin  # noqa: F401

    check_results()
    for slot, width in ((blasius.dense_lp64, "lp64"), (blasius.dense_ilp64, "ilp64")):
        path = active(slot)
        assert Path(path).name.startswith(f"libblasius_openblas_{width}"), f"{slot} is served by {path}"
    no_bypass()


BIND_ALL = """
import ctypes, os, sys
import blasius.dropin
for path in sys.argv[1:]:
    ctypes.CDLL(path, mode=os.RTLD_NOW | os.RTLD_LOCAL)
"""


def extension_modules() -> list[str]:
    """The files of every NumPy and SciPy extension module."""
    modules = [str(so) for p in ("numpy", "scipy") for so in sorted(package_dir(p).rglob("*.so"))]
    assert len(modules) > 100, f"only {len(modules)} extension modules found"
    return modules


def loader_record(code: str, modules: list[str], tmp_path: Path) -> tuple[dict[str, set[str]], set[tuple[str, str, str]], str]:
    """Run `code` with the modules as its arguments, and read from the loader's own record where
    their `scipy_` names went: the names served by BLASius, by width; (module, library, name) for
    each of the others; and what `code` printed."""
    env = dict(os.environ, LD_DEBUG="bindings", LD_DEBUG_OUTPUT=str(tmp_path / "ld"))
    out = subprocess.run([sys.executable, "-B", "-c", code, *modules], env=env, check=True, stdout=subprocess.PIPE, text=True).stdout
    binding = re.compile(r"binding file (\S+) \[\d+\] to (\S+) \[\d+\]: normal symbol `(scipy_\w+)'")
    served: dict[str, set[str]] = {"lp64": set(), "ilp64": set()}
    elsewhere = set()
    # The files are large: read them line by line.
    for log in tmp_path.glob("ld.*"):
        with log.open(errors="replace") as lines:
            for m in filter(None, map(binding.search, lines)):
                source, target, name = m.groups()
                if source not in modules:
                    continue  # the bundled OpenBLAS, which nothing calls any more
                library = re.fullmatch(r"libblasius_scipy_(i?lp64)\.so\.[\d.]+", os.path.basename(target))
                if library:
                    served[library[1]].add(name)
                elif source != target:
                    elsewhere.add((source, target, name))
    return served, elsewhere, out


def test_bindings(tmp_path) -> None:
    """The loader's own record of what each extension module is bound to."""
    served, elsewhere, _ = loader_record(BIND_ALL, extension_modules(), tmp_path)
    print(f"bound to BLASius: {len(served['ilp64'])} names with 64-bit integers, {len(served['lp64'])} with 32-bit ones")
    assert not elsewhere, f"names bound to another library: {sorted(elsewhere)[:10]}"
    assert len(served["ilp64"]) > 40 and len(served["lp64"]) > 1000, "too few names: the test looks in the wrong place"


def test_swap(fx) -> None:
    import blasius
    import blasius.dropin  # noqa: F401
    import numpy as np
    from scipy.linalg.blas import ddot

    x, y = np.arange(1.0, 9.0), np.arange(3.0, 11.0)
    exact = float(sum(p * q for p, q in zip(x.tolist(), y.tolist())))
    assert (np.dot(x, y), ddot(x, y)) == (exact, exact)
    baseline = {s: active(s) for s in (blasius.dense_lp64, blasius.dense_ilp64)}

    def swap(slot, suffix: str, tag: int) -> None:
        spec = blasius.provider_spec(path=fx[f"fortran_{tag}"], prefix="fxn_", suffix=suffix)
        assert blasius.set_provider(slot, spec) is blasius.status.ok
        assert active(slot) == fx[f"fortran_{tag}"]

    # NumPy is on the 64-bit Slot, SciPy on the 32-bit one: each moves with its own.
    swap(blasius.dense_ilp64, "64_", 1)
    assert (np.dot(x, y), ddot(x, y)) == (exact, exact)
    swap(blasius.dense_ilp64, "64_", 2)
    assert (np.dot(x, y), ddot(x, y)) == (2 * exact, exact)
    swap(blasius.dense_lp64, "", 2)
    assert (np.dot(x, y), ddot(x, y)) == (2 * exact, 2 * exact)
    for slot, path in baseline.items():
        assert blasius.set_provider(slot, blasius.provider_spec.parse("shipped-baseline")) is blasius.status.ok
        assert active(slot) == path
    assert (np.dot(x, y), ddot(x, y)) == (exact, exact)
    no_bypass()


def bundled_specs() -> dict:
    """The OpenBLAS inside each wheel, as a provider of the Slot that wheel uses."""
    import blasius

    (ilp64,) = (package_dir("numpy").parent / "numpy.libs").glob("libscipy_openblas64_*.so")
    (lp64,) = (package_dir("scipy").parent / "scipy.libs").glob("libscipy_openblas*.so")
    return {blasius.dense_ilp64: blasius.provider_spec(path=str(ilp64), prefix="scipy_", suffix="64_"),
            blasius.dense_lp64: blasius.provider_spec(path=str(lp64), prefix="scipy_")}


def test_bundled() -> None:
    """Its own calls use the names BLASius has taken over, so this must not go round in circles."""
    import blasius
    import blasius.dropin  # noqa: F401

    check_results()
    for slot, spec in bundled_specs().items():
        assert blasius.set_provider(slot, spec) is blasius.status.ok
        assert active(slot) == spec.path
    check_results()
    assert blasius.set_provider(blasius.dense_all, blasius.provider_spec.parse("shipped-baseline")) is blasius.status.ok
    check_results()
    no_bypass()


def test_mkl(fx) -> None:
    path = fx.get("mkl", "")
    if not path or not Path(path).exists():
        pytest.skip(SKIP_TAG + ": no libmkl_rt (configure -DBLASIUS_TEST_MKL_RT=<libmkl_rt.so.3>)")
    import blasius
    import blasius.dropin  # noqa: F401

    os.environ["MKLROOT"] = str(Path(path).parents[1])  # where the word `mkl` looks first
    assert blasius.set_provider(blasius.dense_all, blasius.provider_spec.parse("mkl")) is blasius.status.ok
    check_results()
    for slot in (blasius.dense_lp64, blasius.dense_ilp64):
        assert Path(active(slot)).samefile(path)
    no_bypass()


def test_threads(fx) -> None:
    import blasius
    import blasius.dropin  # noqa: F401
    import threadpoolctl
    from scipy.linalg.blas import dscal

    import numpy as np

    # This fixture's dscal answers with the provider's own thread count.
    for slot, suffix in ((blasius.dense_lp64, ""), (blasius.dense_ilp64, "64_")):
        spec = blasius.provider_spec(path=fx["fortran_2"], prefix="fxn_", suffix=suffix)
        assert blasius.set_provider(slot, spec) is blasius.status.ok

    def seen_by_provider() -> float:
        return dscal(1.0, np.zeros(1))[0]

    assert blasius.set_num_threads(5) is blasius.status.ok
    assert seen_by_provider() == 5
    entries = [e for e in threadpoolctl.threadpool_info() if e["internal_api"] == "blasius"]
    assert len(entries) == 1 and entries[0]["num_threads"] == 5, repr(entries)
    with threadpoolctl.threadpool_limits(3):
        assert blasius.get_num_threads() == 3 and seen_by_provider() == 3
    assert blasius.get_num_threads() == 5 and seen_by_provider() == 5


POOLS = """
import blasius.dropin  # first, here and in every spawned child, which imports this file again
import multiprocessing
import blasius
import numpy as np
from scipy.linalg import lapack

a = np.random.default_rng(1).standard_normal((200, 200))
product = np.einsum("ij,jk->ik", a, a)


def work(i):
    lu, piv, x, info = lapack.dgesv(a, a[:, i])
    right = np.allclose(a @ a, product) and info == 0 and np.allclose(a @ x, a[:, i])
    return right and all(blasius.get_slot_info(s).active for s in (blasius.dense_lp64, blasius.dense_ilp64))


if __name__ == "__main__":
    assert work(0)
    for method in ("fork", "forkserver", "spawn"):
        with multiprocessing.get_context(method).Pool(4) as pool:
            assert all(pool.map(work, range(32))), method
        assert work(1), f"the parent after {method}"
        print(method, "ok", flush=True)
"""


def test_pools(tmp_path) -> None:
    script = tmp_path / "pools.py"
    script.write_text(POOLS)
    out = subprocess.run([sys.executable, "-B", str(script)], check=True, stdout=subprocess.PIPE, text=True,
                         timeout=240).stdout
    assert out.split() == ["fork", "ok", "forkserver", "ok", "spawn", "ok"]


# Every second module is loaded before the import, so it stays with the bundled OpenBLAS. Python then
# imports them all, which gives the report their names.
BIND_HALF = """
import ctypes, importlib, json, os, sys
early = sys.argv[1::2]
for path in early:
    ctypes.CDLL(path, mode=os.RTLD_NOW | os.RTLD_LOCAL)
import blasius.dropin
names = {}
for path in sys.argv[1:]:
    parts = path.split("/")
    package = max(i for i, p in enumerate(parts) if p in ("numpy", "scipy") and parts[i - 1] not in ("numpy", "scipy"))
    name = ".".join(parts[package:]).partition(".cpython-")[0].partition(".abi3")[0]
    try:
        importlib.import_module(name)
    except ImportError:
        ctypes.CDLL(path, mode=os.RTLD_NOW | os.RTLD_LOCAL)
        continue
    names[path] = name
found = [[b.consumer, b.object, b.routines] for s in (blasius.dense_lp64, blasius.dense_ilp64) for b in blasius.scan_bypasses(s)]
print(json.dumps({"early": early, "names": names, "found": found, "report": blasius.dropin.report()}))
"""


def test_report(tmp_path) -> None:
    modules = extension_modules()
    served, elsewhere, out = loader_record(BIND_HALF, modules, tmp_path)
    result = json.loads(out)
    print(result["report"])

    expected: dict[tuple[str, str], set[str]] = {}
    for module, library, name in elsewhere:
        expected.setdefault((module, library), set()).add(name)
    assert {(m, o): n for m, o, n in result["found"]} == {k: len(v) for k, v in expected.items()}
    reported = {m for m, _ in expected}
    assert reported <= set(result["early"]), "a module loaded after the import is reported"
    assert len(reported) > 5 and len(served["lp64"]) > 1000, "too few on one side: the test looks in the wrong place"

    # By module name, one line each, and none of the others.
    lines = result["report"].splitlines()[1:]
    assert lines.pop() == UNSEEN
    assert len(lines) == len(expected)
    named = {line.strip().partition(": ")[0] for line in lines}
    assert named == {result["names"].get(m, m) for m in reported}
    assert sum(name.startswith("scipy.") for name in named) > 5
    assert "changes nothing" not in result["report"]


def test_report_plain(fx) -> None:
    import importlib.machinery
    import types

    import blasius.dropin

    ctypes.CDLL(fx["plain_module"], mode=os.RTLD_NOW | os.RTLD_LOCAL)
    module = types.ModuleType("numpy.linalg._umath_linalg")
    module.__spec__ = importlib.machinery.ModuleSpec(module.__name__, None, origin=fx["plain_module"])
    sys.modules[module.__name__] = module
    report = blasius.dropin.report()
    print(report)
    assert report.count("\n  numpy.linalg._umath_linalg: 1 routine of ") == 2
    assert "blasius.dropin changes nothing for NumPy here." in report
