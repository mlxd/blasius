# SPDX-License-Identifier: Apache-2.0
"""The threadpoolctl controller for libblasius.

Run by wheel_check.py (test_threadpoolctl) with the interpreter of a venv that has the
built wheel installed, one test per pytest process (a provider, once opened, stays
mapped), with the threadpoolctl under test on PYTHONPATH (or none for `absent`).

    python -B -m pytest -s -p no:logging -p no:warnings threadpoolctl_check.py::test_<case> \
        [--fixture name=path ...]

Cases:
    absent       `import blasius` works with threadpoolctl not installed
    lazy         `import blasius` does not import threadpoolctl; the controller registers
                 when threadpoolctl is imported afterwards
    order        threadpoolctl imported before blasius: registered at once
    info         threadpool_info() lists exactly one blasius entry, never raises
    baseline     the same with the Shipped baseline mapped (libblasius_openblas_*.so): the
                 dot in the file-name prefix keeps it out
    no_provider  nothing loaded, nothing requested: a positive count, nothing loaded by asking
    limits       `with threadpool_limits(2)`: 2 on a new thread, restored on exit
    scope        thread_limit_scope is "process" (threadpoolctl 3.7.0 and later)
    mkl          opt-in (`mkl=<libmkl_rt>`): the double listing, both entries the same count
    concurrent   threadpool_limits from several threads (the free-threaded build runs it too)

Fixtures, by name: swap_a (prefix fx_; the tests set its own count directly), mkl. Standard library, pytest, blasius and threadpoolctl.
"""

from __future__ import annotations

import ctypes
import os
import sys
import threading
import traceback
from pathlib import Path

import object_files  # beside this file
import pytest

# The --fixture name=path pairs (conftest.py), filled before each test.
FX: dict[str, str] = {}
# The prefix of a skip reason: the CTest SKIP_REGULAR_EXPRESSION.
SKIP_TAG = "BLASIUS_SKIP"
PROVIDER_OWN_COUNT = 6  # what the tests set on the provider directly, behind BLASius's back


@pytest.fixture(autouse=True)
def fixture_paths(fx):
    FX.update(fx)


def blasius_entries(info: list[dict]) -> list[dict]:
    return [e for e in info if e.get("internal_api") == "blasius"]


def one_entry(tpc) -> dict:
    """The one blasius entry of threadpool_info(); fails on none or several."""
    entries = blasius_entries(tpc.threadpool_info())
    assert len(entries) == 1, f"expected exactly one blasius entry, got {entries!r}"
    return entries[0]


def open_provider():
    """Make swap_a the Active dense LP64 provider, opened by a call through BLASius."""
    import blasius

    r = blasius.set_provider(blasius.dense_lp64, blasius.provider_spec(path=FX["swap_a"], prefix="fx_"))
    assert r is blasius.status.ok, f"set_provider: {r!r}"
    lib = ctypes.CDLL(blasius.get_library(), mode=os.RTLD_NOLOAD | os.RTLD_LOCAL)
    ddot = ctypes.CFUNCTYPE(ctypes.c_double, ctypes.c_int, ctypes.POINTER(ctypes.c_double), ctypes.c_int,
                            ctypes.POINTER(ctypes.c_double), ctypes.c_int)(("blasius_cblas_ddot", lib))
    ones = (ctypes.c_double * 3)(1.0, 1.0, 1.0)
    assert ddot(3, ones, 1, ones, 1) == 3.0  # tag 1: ddot * 1
    assert blasius.get_slot_info(blasius.dense_lp64).active
    # The provider's own count, as an environment variable or the Consumer's own call would set it:
    # A call to its setter directly never reaches BLASius's record.
    set_own = ctypes.CFUNCTYPE(None, ctypes.c_int)(blasius.lookup_raw("fx_openblas_set_num_threads", blasius.width.lp64))
    set_own(PROVIDER_OWN_COUNT)
    return ddot


# ---- cases ---------------------------------------------------------------------------------------

def test_absent() -> None:
    import importlib.util

    assert importlib.util.find_spec("threadpoolctl") is None, "this case needs threadpoolctl absent"
    import blasius

    assert blasius.get_effective_num_threads() >= 1
    try:
        import threadpoolctl  # noqa: F401
    except ModuleNotFoundError:
        pass
    else:
        pytest.fail("threadpoolctl imported")
    assert "blasius._threadpoolctl" not in sys.modules


def test_lazy() -> None:
    import blasius  # noqa: F401

    assert "threadpoolctl" not in sys.modules, "import blasius imported threadpoolctl"
    assert "blasius._threadpoolctl" not in sys.modules
    import threadpoolctl

    assert "blasius._threadpoolctl" in sys.modules, "importing threadpoolctl did not register the controller"
    one_entry(threadpoolctl)
    # The finder removed itself.
    assert not any(type(f).__name__ == "_RegisterAfterImport" for f in sys.meta_path)


def test_order() -> None:
    import threadpoolctl

    assert "blasius._threadpoolctl" not in sys.modules
    import blasius  # noqa: F401

    assert "blasius._threadpoolctl" in sys.modules, "importing blasius did not register the controller"
    one_entry(threadpoolctl)


def test_info() -> None:
    import blasius
    import threadpoolctl

    e = one_entry(threadpoolctl)
    assert e["user_api"] == "blas" and e["internal_api"] == "blasius", repr(e)
    assert os.path.basename(e["filepath"]).startswith("libblasius."), repr(e)
    assert e["prefix"] == "libblasius.", repr(e)
    assert e["version"] == blasius.__version__, repr(e)
    ddot = open_provider()
    e = one_entry(threadpoolctl)
    assert e["num_threads"] == PROVIDER_OWN_COUNT, f"nothing requested: the provider's own count, got {e!r}"
    assert blasius.get_num_threads() == 0, "asking threadpoolctl must not request a count"
    assert ddot is not None
    # A second ask lists the same single entry.
    assert len(blasius_entries(threadpoolctl.threadpool_info())) == 1


def test_baseline() -> None:
    """The Shipped baseline is mapped (a call with no provider configured opens it)."""
    import blasius
    import threadpoolctl

    lib = ctypes.CDLL(blasius.get_library(), mode=os.RTLD_NOLOAD | os.RTLD_LOCAL)
    ddot = ctypes.CFUNCTYPE(ctypes.c_double, ctypes.c_int, ctypes.POINTER(ctypes.c_double), ctypes.c_int,
                            ctypes.POINTER(ctypes.c_double), ctypes.c_int)(("blasius_cblas_ddot", lib))
    ones = (ctypes.c_double * 3)(1.0, 1.0, 1.0)
    assert ddot(3, ones, 1, ones, 1) == 3.0
    mapped = sorted({Path(p).name for p in object_files.mapped() if "libblasius_" in p})
    print(f"mapped baseline files: {mapped}")
    assert any(n.startswith("libblasius_openblas") for n in mapped), f"the baseline is not mapped: {mapped}"
    info = threadpoolctl.threadpool_info()  # must not raise
    e = one_entry(threadpoolctl)
    assert all("libblasius_" not in os.path.basename(x.get("filepath", "")) or x["internal_api"] != "blasius" for x in info)
    assert e["num_threads"] >= 1, repr(e)
    with threadpoolctl.threadpool_limits(1):  # must not raise either
        assert blasius.get_num_threads() == 1


def test_no_provider() -> None:
    import blasius
    import threadpoolctl

    assert blasius.get_num_threads() == 0
    e = one_entry(threadpoolctl)
    assert e["num_threads"] >= 1, f"never 0: {e!r}"
    assert e["num_threads"] == blasius.get_effective_num_threads()
    for s in (blasius.dense_lp64, blasius.dense_ilp64):
        assert not blasius.get_slot_info(s).active, f"asking threadpoolctl loaded a provider on {s}"
    assert blasius.get_num_threads() == 0, "asking threadpoolctl requested a count"


def test_limits() -> None:
    import blasius
    import threadpoolctl

    open_provider()
    # Nothing requested: the restore turns it into an explicit request of the same number.
    before = one_entry(threadpoolctl)["num_threads"]
    assert before == PROVIDER_OWN_COUNT and blasius.get_num_threads() == 0, f"before: {before}"
    seen: list[int] = []
    with threadpoolctl.threadpool_limits(2):
        assert one_entry(threadpoolctl)["num_threads"] == 2
        t = threading.Thread(target=lambda: seen.append(blasius.get_num_threads()))
        t.start()
        t.join()
        u = threading.Thread(target=lambda: seen.append(one_entry(threadpoolctl)["num_threads"]))
        u.start()
        u.join()
    assert seen == [2, 2], f"a new thread inside the block saw {seen}"
    after = one_entry(threadpoolctl)["num_threads"]
    assert after == before, f"after the block {after}, before {before}"
    assert blasius.get_num_threads() == before, "the restore is an explicit request of the same number"
    # With a count requested: the block restores it.
    assert blasius.set_num_threads(3) is blasius.status.ok
    with threadpoolctl.threadpool_limits(2):
        assert blasius.get_num_threads() == 2
    assert blasius.get_num_threads() == 3 and one_entry(threadpoolctl)["num_threads"] == 3
    # The function form (no with) applies and stays.
    lim = threadpoolctl.threadpool_limits(limits={"blas": 4})
    assert blasius.get_num_threads() == 4
    lim.restore_original_limits()
    assert blasius.get_num_threads() == 3


def test_scope() -> None:
    import blasius  # noqa: F401
    import threadpoolctl

    try:
        info = threadpoolctl.threadpool_info(debugging_info=True)
    except TypeError:
        print("this threadpoolctl predates thread_limit_scope; nothing to check")
        return
    entries = blasius_entries(info)
    assert len(entries) == 1, repr(entries)
    assert entries[0].get("thread_limit_scope") == "process", repr(entries[0])


def test_mkl() -> None:
    """MKL opened by BLASius is also listed by threadpoolctl's own MKL controller."""
    import blasius
    import threadpoolctl

    path = FX.get("mkl", "")
    if not path or not Path(path).exists():
        pytest.skip(SKIP_TAG + ": no libmkl_rt (configure -DBLASIUS_TEST_MKL_RT=<libmkl_rt.so.3>)")
    r = blasius.set_provider(blasius.dense_lp64, blasius.provider_spec(path=path))
    assert r is blasius.status.ok, f"set_provider: {r!r}"
    lib = ctypes.CDLL(blasius.get_library(), mode=os.RTLD_NOLOAD | os.RTLD_LOCAL)
    ddot = ctypes.CFUNCTYPE(ctypes.c_double, ctypes.c_int, ctypes.POINTER(ctypes.c_double), ctypes.c_int,
                            ctypes.POINTER(ctypes.c_double), ctypes.c_int)(("blasius_cblas_ddot", lib))
    ones = (ctypes.c_double * 3)(1.0, 1.0, 1.0)
    assert ddot(3, ones, 1, ones, 1) == 3.0
    assert blasius.get_slot_info(blasius.dense_lp64).active

    def both() -> tuple[dict, dict]:
        info = threadpoolctl.threadpool_info()
        mkl = [e for e in info if e["internal_api"] == "mkl"]
        assert len(mkl) == 1 and len(blasius_entries(info)) == 1, f"double listing expected: {info!r}"
        return blasius_entries(info)[0], mkl[0]

    b, m = both()
    print(f"double listing: blasius {b['num_threads']}, mkl {m['num_threads']} ({os.path.basename(m['filepath'])})")
    assert b["num_threads"] == m["num_threads"] >= 1, f"unrequested counts differ: {b!r} {m!r}"
    assert blasius.set_num_threads(2) in (blasius.status.ok,)
    b, m = both()
    assert b["num_threads"] == 2 and m["num_threads"] == 2, f"after set(2): {b!r} {m!r}"
    with threadpoolctl.threadpool_limits(1):
        b, m = both()
        assert b["num_threads"] == 1 and m["num_threads"] == 1, f"inside the block: {b!r} {m!r}"
    b, m = both()
    assert b["num_threads"] == 2 and m["num_threads"] == 2, f"after the block: {b!r} {m!r}"


def test_concurrent() -> None:
    import blasius
    import threadpoolctl

    open_provider()
    gil = sys._is_gil_enabled() if hasattr(sys, "_is_gil_enabled") else True
    print(f"GIL {'enabled' if gil else 'disabled'}")
    workers = 8
    rounds = 200
    start = threading.Barrier(workers)
    errors: list[str] = []

    def apply(k: int) -> None:
        try:
            start.wait()
            for _ in range(rounds):
                threadpoolctl.threadpool_limits(limits=k + 2)
        except BaseException:
            errors.append(traceback.format_exc())

    ts = [threading.Thread(target=apply, args=(k,)) for k in range(workers)]
    [t.start() for t in ts]
    [t.join() for t in ts]
    assert not errors, "\n".join(errors)
    requested = set(range(2, workers + 2))
    final = blasius.get_num_threads()
    assert final in requested, f"final {final} is none of {sorted(requested)}"
    assert one_entry(threadpoolctl)["num_threads"] == final

    # With the context manager: nesting from many threads interleaves restores; the process
    # survives and ends on a count somebody requested or the one it started with.
    start = threading.Barrier(workers)
    base = 5
    assert blasius.set_num_threads(base) is blasius.status.ok

    def nest(k: int) -> None:
        try:
            start.wait()
            for _ in range(rounds):
                with threadpoolctl.threadpool_limits(k + 2):
                    blasius.get_num_threads()
        except BaseException:
            errors.append(traceback.format_exc())

    ts = [threading.Thread(target=nest, args=(k,)) for k in range(workers)]
    [t.start() for t in ts]
    [t.join() for t in ts]
    assert not errors, "\n".join(errors)
    final = blasius.get_num_threads()
    assert final in requested | {base}, f"final {final} is none of {sorted(requested | {base})}"
