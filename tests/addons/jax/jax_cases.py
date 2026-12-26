# SPDX-License-Identifier: Apache-2.0
"""blasius.dropin with JAX, with the blasius-jax add-on installed.

Run by check_jax.py with the interpreter of an environment that has the two wheels and one version of
JAX, one test per pytest process:

    python -B -m pytest -s -p no:logging -p no:warnings jax_cases.py::test_<case> --provider <library>

Up to jaxlib 0.12.1 the LAPACK calls of JAX arrive through SciPy, on the 32-bit Slot, and the add-on
does nothing. From 0.12.2 on they arrive through the add-on, on the 64-bit Slot. Everything else that
is checked here is the same.

The provider (provider.c) has a dpotrf whose result is 7 times the identity. So a Cholesky factor says
which library made it, also in a process that only runs a program that another one compiled.
"""

from __future__ import annotations

import ctypes
import logging
import os
import subprocess
import sys
from importlib.metadata import version
from pathlib import Path
from types import SimpleNamespace

import pytest

JAXLIB = tuple(int(part) for part in version("jaxlib").split(".")[:3])
OWN_LAPACK = JAXLIB >= (0, 12, 2)
# The LAPACK functions that JAX calls, in four data types each, as jaxlib 0.12.2 registers them.
HANDLERS = 60
# In the same list, but no LAPACK call: JAX's own code.
NOT_LAPACK = {"lapack_tridiagonal_solve_perturbed_ffi", "tridiagonal_solve_perturbed_ffi"}


@pytest.fixture
def provider(request) -> str:
    return request.config.getoption("--provider")


def start():
    """BLASius first, and then JAX, as a program does it."""
    import blasius.dropin  # noqa: F401
    import jax

    jax.config.update("jax_enable_x64", True)
    return jax


def slot():
    import blasius

    return blasius.dense_ilp64 if OWN_LAPACK else blasius.dense_lp64


def swap(provider: str) -> ctypes.CDLL:
    import blasius

    spec = blasius.provider_spec(path=provider, prefix="jxt_", suffix="64_" if OWN_LAPACK else "")
    status = blasius.set_provider(slot(), spec)
    assert status is blasius.status.ok, status
    return ctypes.CDLL(provider)


def positive_definite(n: int = 40):
    import numpy as np

    a = np.random.default_rng(0).standard_normal((n, n))
    return a @ a.T + n * np.eye(n)


# ---- cases ---------------------------------------------------------------------------------------

def test_handlers() -> None:
    """Which of JAX's functions the add-on replaces: all 60, or none."""
    import blasius.dropin  # noqa: F401

    assert not {"jax", "jaxlib", "numpy", "_blasius_jax"} & set(sys.modules), "the import loaded one of them"
    import jaxlib.lapack
    from jaxlib.cpu import _lapack

    name_of, pointer_of = ctypes.pythonapi.PyCapsule_GetName, ctypes.pythonapi.PyCapsule_GetPointer
    name_of.restype, name_of.argtypes = ctypes.c_char_p, [ctypes.py_object]
    pointer_of.restype, pointer_of.argtypes = ctypes.c_void_p, [ctypes.py_object, ctypes.c_char_p]
    jax_has = _lapack.registrations()
    (platform, now), = jaxlib.lapack.registrations().items()
    assert platform == "cpu" and [name for name, _, _ in now] == list(jax_has)
    replaced = {name for name, handler, _ in now if isinstance(handler, type(jax_has[name]))
                and pointer_of(handler, name_of(handler)) != pointer_of(jax_has[name], name_of(jax_has[name]))}
    if OWN_LAPACK:
        assert len(replaced) == HANDLERS, sorted(replaced)
        assert set(jax_has) - replaced <= NOT_LAPACK, sorted(set(jax_has) - replaced)
    else:
        assert not replaced and jaxlib.lapack.registrations.__module__ == "jaxlib.lapack"
    assert ("libblasius_jax.so" in Path("/proc/self/maps").read_text()) == OWN_LAPACK


def results(jax, dtype: str) -> dict[str, float]:
    """The relative error of each operation, compiled, against its definition."""
    import jax.numpy as jnp
    import jax.scipy.linalg as jsl
    import numpy as np

    rng = np.random.default_rng(0)
    n = 48
    a = rng.standard_normal((n, n))
    if dtype in "FD":
        a = a + 1j * rng.standard_normal((n, n))
    a = a.astype(dtype)
    eye = np.eye(n)
    s = (a @ a.conj().T + n * eye).astype(dtype)
    b = a[:, :3]
    norm = np.linalg.norm

    def h(x):
        return np.conj(np.swapaxes(x, -1, -2))

    def run(f, *args):
        return jax.tree.map(np.asarray, jax.jit(f)(*args))

    def off(got, want) -> float:
        return float(norm(got - want) / norm(want))

    error = {}
    low = run(jnp.linalg.cholesky, s)
    error["cholesky"] = off(low @ h(low), s)
    p, lo, up = run(jsl.lu, a)
    error["lu"] = off(p @ lo @ up, a)
    q, r = run(jnp.linalg.qr, a)
    error["qr"] = max(off(q @ r, a), off(h(q) @ q, eye))
    q, r, order = run(lambda x: jsl.qr(x, pivoting=True), a)
    error["qr with pivoting"] = off(q @ r, a[:, order])
    w, v = run(jnp.linalg.eigh, s)
    error["eigh"] = off(v * w, s @ v)
    u, sv, vh = run(lambda x: jnp.linalg.svd(x, full_matrices=False), a)
    error["svd"] = off((u * sv) @ vh, a)
    w, v = run(jnp.linalg.eig, a)
    error["eig"] = off(v * w, a @ v)
    t, z = run(jsl.schur, a)
    error["schur"] = off(z @ t @ h(z), a)
    hess, q = run(lambda x: jsl.hessenberg(x, calc_q=True), a)
    error["hessenberg"] = off(q @ hess @ h(q), a)
    error["solve"] = off(s @ run(jnp.linalg.solve, s, b), b)
    error["triangular solve"] = off(low @ run(lambda m, y: jsl.solve_triangular(m, y, lower=True), low, b), b)
    d, below, above = np.diag(s), np.ones(n, dtype), np.ones(n, dtype)
    below[0] = above[-1] = 0
    full = np.diag(d) + np.diag(below[1:], -1) + np.diag(above[:-1], 1)
    error["tridiagonal solve"] = off(full @ run(jax.lax.linalg.tridiagonal_solve, below, d, above, b), b)
    # 64 matrices: JAX spreads them over its threads.
    batch = np.stack([s + i * eye for i in range(64)]).astype(dtype)
    low = run(jax.vmap(jnp.linalg.cholesky), batch)
    error["vmap of cholesky"] = off(low @ h(low), batch)
    if dtype in "fd":
        error["grad of slogdet"] = off(run(jax.grad(lambda x: jnp.linalg.slogdet(x)[1]), s), np.linalg.inv(s).T)
    return error


def test_results() -> None:
    import blasius

    jax = start()
    import numpy as np

    count = 0
    for dtype in "fdFD":
        error = results(jax, dtype)
        print(dtype, {name: f"{e:.1e}" for name, e in error.items()})
        wrong = {name: e for name, e in error.items() if not e < 2000 * np.finfo(dtype).eps}
        assert not wrong, f"{dtype}: {wrong}"
        count += len(error)
    assert count == 54
    assert Path(blasius.get_slot_info(slot()).library_path).name.startswith("libblasius_openblas_")


def test_not_positive_definite() -> None:
    """INFO arrives: JAX answers with NaN."""
    jax = start()
    import numpy as np

    assert np.isnan(np.asarray(jax.jit(jax.numpy.linalg.cholesky)(-np.eye(4)))).any()


def test_swap(provider) -> None:
    """A compiled function follows a change of the provider, with no new compilation."""
    import blasius

    jax = start()
    import numpy as np

    compiled = []
    jax.monitoring.register_event_duration_secs_listener(
        lambda key, _, **kw: compiled.append(key) if key.endswith("backend_compile_duration") else None)
    s = jax.numpy.asarray(positive_definite())
    batch = jax.numpy.stack([s] * 64)
    one, many = jax.jit(jax.numpy.linalg.cholesky), jax.jit(jax.vmap(jax.numpy.linalg.cholesky))
    low = np.asarray(one(s))
    np.testing.assert_allclose(low @ low.T, s)
    np.testing.assert_allclose(np.asarray(many(batch))[63], low)
    before = len(compiled)
    assert before

    library = swap(provider)
    np.testing.assert_array_equal(one(s), 7 * np.eye(len(low)))
    assert library.jxt_calls() == 1
    np.testing.assert_array_equal(many(batch), np.stack([7 * np.eye(len(low))] * 64))
    assert library.jxt_calls() == 65
    assert blasius.set_provider(slot(), blasius.provider_spec.parse("shipped-baseline")) is blasius.status.ok
    np.testing.assert_array_equal(one(s), low)
    assert library.jxt_calls() == 65 and len(compiled) == before


def test_threads() -> None:
    """Python threads with a batch each: more work than JAX has threads, and none of it waits for ever."""
    from concurrent.futures import ThreadPoolExecutor

    jax = start()
    import numpy as np

    batch = np.stack([positive_definite() + i * np.eye(40) for i in range(32)])
    many = jax.jit(jax.vmap(jax.numpy.linalg.cholesky))
    want = np.asarray(many(batch))
    np.testing.assert_allclose(want @ np.swapaxes(want, -1, -2), batch)
    # jaxlib 0.10.2 hangs in this program by itself, without BLASius too: no second caller there.
    with ThreadPoolExecutor(1 if JAXLIB == (0, 10, 2) else 8) as pool:
        for low in pool.map(lambda _: np.asarray(many(batch)), range(200)):
            np.testing.assert_allclose(low, want)


# A program of its own: `store` compiles without BLASius, and `load` runs the result with it, or the
# other way round.
STORED = """
import os, sys
mode, served, folder, provider, tests = sys.argv[1:]
sys.path.insert(0, tests)
import jax_cases
if served == "yes":
    import blasius.dropin
import jax, jax.numpy as jnp, numpy as np
from jax import export
jax.config.update("jax_enable_x64", True)
if served == "yes":
    jax_cases.swap(provider)
events = []
jax.monitoring.register_event_listener(lambda event, **kw: events.append(event.rsplit("/", 1)[1]))
s = jax_cases.positive_definite()
one = np.asarray(jax.jit(jnp.linalg.cholesky)(s))
cache = "hit" if "cache_hits" in events else "miss" if "cache_misses" in events else "off"
file = os.path.join(folder, "exported.bin")
if mode == "store":
    with open(file, "wb") as f:
        f.write(export.export(jax.jit(jnp.linalg.cholesky))(s).serialize())
with open(file, "rb") as f:
    two = np.asarray(jax.jit(export.deserialize(f.read()).call)(s))
def who(low):
    return "provider" if np.array_equal(low, 7 * np.eye(len(s))) else "right" if np.allclose(low @ low.T, s) else "wrong"
print(cache, who(one), who(two))
"""


@pytest.mark.parametrize("order", ["store_first", "load_first"])
def test_stored_programs(order, tmp_path, provider) -> None:
    """JAX's compilation cache, and an exported program, each in a new process: a stored program names
    its functions, so it calls the library of the process that runs it."""
    served_store = "no" if order == "store_first" else "yes"
    env = dict(os.environ, JAX_COMPILATION_CACHE_DIR=str(tmp_path / "cache"), JAX_PERSISTENT_CACHE_MIN_COMPILE_TIME_SECS="0",
               JAX_PERSISTENT_CACHE_MIN_ENTRY_SIZE_BYTES="0")

    def program(mode: str, served: str) -> list[str]:
        out = subprocess.run([sys.executable, "-B", "-c", STORED, mode, served, str(tmp_path), provider,
                              str(Path(__file__).parent)], env=env, check=True, stdout=subprocess.PIPE, text=True, timeout=240)
        return out.stdout.split()

    library = {"yes": "provider", "no": "right"}
    other = "no" if served_store == "yes" else "yes"
    assert program("store", served_store) == ["miss", library[served_store], library[served_store]]
    assert program("load", other) == ["hit", library[other], library[other]]
    assert program("load", served_store) == ["hit", library[served_store], library[served_store]]


def test_devices(provider) -> None:
    """Several devices on the host, with pmap and with an array spread over them."""
    os.environ["XLA_FLAGS"] = "--xla_force_host_platform_device_count=4"
    jax = start()
    import numpy as np

    from jax.sharding import Mesh, NamedSharding, PartitionSpec

    assert jax.device_count() == 4
    s = positive_definite()
    batch = np.stack([s + i * np.eye(len(s)) for i in range(8)])
    mesh = Mesh(np.array(jax.devices()), ("batch",))
    spread = jax.device_put(batch, NamedSharding(mesh, PartitionSpec("batch")))
    shared = jax.jit(jax.vmap(jax.numpy.linalg.cholesky))
    mapped = jax.pmap(jax.numpy.linalg.cholesky)
    for low, want in ((np.asarray(mapped(batch[:4])), batch[:4]), (np.asarray(shared(spread)), batch)):
        np.testing.assert_allclose(low @ np.swapaxes(low, -1, -2), want)
    library = swap(provider)
    assert (np.asarray(mapped(batch[:4])) == 7 * np.eye(len(s))).all() and library.jxt_calls() == 4
    result = shared(spread)
    assert len(result.sharding.device_set) == 4
    assert (np.asarray(result) == 7 * np.eye(len(s))).all() and library.jxt_calls() == 12


CHILDREN = """
import blasius.dropin  # first, here and in every spawned child, which imports this file again
import multiprocessing, sys, warnings
sys.path.insert(0, sys.argv[2])
import jax_cases

def work(i):
    import jax, numpy as np
    jax.config.update("jax_enable_x64", True)
    f = jax.jit(jax.numpy.linalg.cholesky)
    s = jax_cases.positive_definite()
    low = np.asarray(f(s))
    library = jax_cases.swap(sys.argv[1])
    return bool(np.allclose(low @ low.T, s) and (np.asarray(f(s)) == 7 * np.eye(len(s))).all() and library.jxt_calls() == 1)

if __name__ == "__main__":
    # JAX can't be used in a child forked after it ran, with or without BLASius: the parent goes last.
    for method in ("fork", "forkserver", "spawn"):
        with multiprocessing.get_context(method).Pool(2, maxtasksperchild=1) as pool:
            print(method, all(pool.map(work, range(2), chunksize=1)), flush=True)
    print("parent", work(0))
"""


def test_children(tmp_path, provider) -> None:
    script = tmp_path / "children.py"
    script.write_text(CHILDREN)
    out = subprocess.run([sys.executable, "-B", str(script), provider, str(Path(__file__).parent)], check=True,
                         stdout=subprocess.PIPE, text=True, timeout=240).stdout
    assert out.split() == ["fork", "True", "forkserver", "True", "spawn", "True", "parent", "True"]


def test_one_process(tmp_path, provider) -> None:
    """NumPy, SciPy and JAX together, and a script that is run unchanged."""
    script = """
import sys, numpy as np, scipy.linalg, jax
sys.path.insert(0, sys.argv[2])
import jax_cases
jax.config.update("jax_enable_x64", True)
s = jax_cases.positive_definite()
f = jax.jit(jax.numpy.linalg.cholesky)
np.testing.assert_allclose(f(s), scipy.linalg.cholesky(s, lower=True))
np.testing.assert_allclose(f(s), np.linalg.cholesky(s))
import blasius
assert all(blasius.get_slot_info(slot).active for slot in (blasius.dense_lp64, blasius.dense_ilp64))
jax_cases.swap(sys.argv[1])
assert (np.asarray(f(s)) == 7 * np.eye(len(s))).all()
print("served")
"""
    path = tmp_path / "app.py"
    path.write_text(script)
    out = subprocess.run([sys.executable, "-B", "-m", "blasius", "run", str(path), provider, str(Path(__file__).parent)],
                         check=True, stdout=subprocess.PIPE, text=True, timeout=240).stdout
    assert out == "served\n"


def test_late() -> None:
    import jax  # noqa: F401

    with pytest.raises(RuntimeError, match="imported after numpy"):
        import blasius.dropin  # noqa: F401


def test_other_versions(monkeypatch) -> None:
    """The add-on by itself: which jaxlib it leaves alone, and when it says so."""
    import _blasius_jax

    def table() -> dict:
        return {"cpu": [("lapack_dpotrf_ffi", None, 1), ("another_ffi", None, 1)]}

    for number, warns in (("0.7.1", False), ("0.12.1", False), ("0.12.3", True), ("0.13.0.dev20270101", True), ("1.0", True)):
        monkeypatch.setitem(sys.modules, "jaxlib", SimpleNamespace(__version__=number))
        lapack = SimpleNamespace(registrations=table)
        messages = []
        handler = logging.Handler()
        handler.emit = lambda record, to=messages: to.append(record.getMessage())
        logging.getLogger("blasius").addHandler(handler)
        try:
            _blasius_jax.after(lapack)
        finally:
            logging.getLogger("blasius").removeHandler(handler)
        assert lapack.registrations is table, number
        assert len(messages) == warns and all(f"this is jaxlib {number}." in m for m in messages), messages
