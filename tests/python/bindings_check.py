# SPDX-License-Identifier: Apache-2.0
"""The `blasius` Python bindings against the real libblasius.

Run by wheel_check.py (test_bindings) with the interpreter of a venv that has
the built wheel installed, one test per pytest process: configuration resolves
once per process, so never run two of these tests in one session. The cases are those of tests/capi/test_config_c.c,
tests/capi/test_runtime_c.c and their C++ twins in tests/cxx, written through
`import blasius`, on the same fixture providers and with the same expected
results; then the Python-only ones (ConfigError, caller attribution by module,
an import that reads no configuration and the eager load at the first call,
the concurrent stress, scipy-openblas and pip-installed oneMKL discovery) and the log sink (the logging
forwarder, Python sinks, native threads, the LAPACKE info helpers).

    python -B -m pytest -s -p no:logging -p no:warnings bindings_check.py::test_<case> \
        [--fixture name=path ...]

-s and the two -p flags give a test the process a plain script would have: no
output capture, no logging handlers, no warning filters of pytest's.

Fixtures, by name:
    swap_a, swap_b   prefix fx_, ILP64 suffix 64_; cblas_ddot returns the tag
                     (1 or 2) times the dot product; a plain-named
                     openblas_get_num_threads returns 1000 + tag
    coverage         prefix fxc_, LP64: every dense routine but cblas_drotmg
                     and LAPACKE_dgesv; no thread control
    gap_baseline     prefix fxb_: serves cblas_drotmg and LAPACKE_dgesv
    fortran_a        prefix fxf_: Fortran LAPACK only (the adapter case)
    bypass_consumer, bypass_object
                     an override Consumer and the object preloaded ahead of it
    plain            plain names, ILP64 suffix _64; cblas_ddot returns 10 times
                     the dot product (the stand-in for libmkl_rt)
    duration         seconds the stress case runs (default 3)

Standard library, pytest and blasius. `fake_consumer.py`, beside this file, is
the Consumer module the attribution case imports.
"""

from __future__ import annotations

import ctypes
import logging
import os
import re
import sys
import threading
import time
import traceback
from pathlib import Path

import pytest

import blasius
import object_files  # beside this file
from blasius import ConfigError, field, shadow_reason, source, status

# The --fixture name=path pairs (conftest.py), filled before each test.
FX: dict[str, str] = {}
ME = os.path.abspath(__file__)

# The loaded libblasius, for calling dispatch itself (blasius_cblas_ddot) and the C names.
LIB = ctypes.CDLL(blasius.get_library(), mode=os.RTLD_NOLOAD | os.RTLD_LOCAL)
DDOT = ctypes.CFUNCTYPE(ctypes.c_double, ctypes.c_int, ctypes.POINTER(ctypes.c_double), ctypes.c_int,
                        ctypes.POINTER(ctypes.c_double), ctypes.c_int)
DDOT64 = ctypes.CFUNCTYPE(ctypes.c_double, ctypes.c_int64, ctypes.POINTER(ctypes.c_double), ctypes.c_int64,
                          ctypes.POINTER(ctypes.c_double), ctypes.c_int64)
INT_FN = ctypes.CFUNCTYPE(ctypes.c_int)
ONES = (ctypes.c_double * 3)(1.0, 1.0, 1.0)
DISPATCH_DDOT = DDOT(("blasius_cblas_ddot", LIB))
DISPATCH_DDOT64 = DDOT64(("blasius_cblas_ddot_64", LIB))
LIB.blasius_status_string.restype = ctypes.c_char_p
LIB.blasius_status_string.argtypes = [ctypes.c_int]
LIB.blasius_sparse_provider_name.restype = ctypes.c_char_p
LIB.blasius_sparse_provider_name.argtypes = [ctypes.c_int]
LIB.blasius_version.restype = ctypes.c_char_p
LIB.blasius_get_build_info.restype = ctypes.c_int
LIB.blasius_get_build_info.argtypes = [ctypes.c_void_p]

NO_SUCH = "/nonexistent/libblasius_no_such_provider.so"


@pytest.fixture(autouse=True)
def fixture_paths(fx):
    FX.update(fx)


# ---- helpers ------------------------------------------------------------------

def tag_of(r: float) -> int:
    return 1 if r == 3.0 else 2 if r == 6.0 else 0


def lp64_tag() -> int:
    """Which fixture dispatch calls on dense LP64: 1 (A), 2 (B), 0 (neither)."""
    return tag_of(DISPATCH_DDOT(3, ONES, 1, ONES, 1))


def ilp64_tag() -> int:
    return tag_of(DISPATCH_DDOT64(3, ONES, 1, ONES, 1))


def fn_tag(address: int) -> int:
    """The tag of a looked-up cblas_ddot (LP64), called through ctypes."""
    assert isinstance(address, int) and not isinstance(address, status) and address != 0, f"not an address: {address!r}"
    return tag_of(DDOT(address)(3, ONES, 1, ONES, 1))


def fixture(path: str, prefix: str = "fx_", ilp64: bool = False, **extra) -> blasius.provider_spec:
    return blasius.provider_spec(path=path, prefix=prefix, suffix="64_" if ilp64 else "", **extra)


def swap_fixture(tag: int, ilp64: bool = False) -> blasius.provider_spec:
    return fixture(FX["swap_a"] if tag == 1 else FX["swap_b"], "fx_", ilp64)


def ok(r: object, what: str = "") -> None:
    assert r is status.ok, f"{what}: returned {r!r}, expected status.ok"


def returns(r: object, want: status, what: str = "") -> None:
    assert r is want, f"{what}: returned {r!r}, expected {want!r}"


def raises(want: status, fn, *args, **kwargs) -> ConfigError:
    """`fn(*args, **kwargs)` raises ConfigError with `want`."""
    try:
        r = fn(*args, **kwargs)
    except ConfigError as e:
        assert e.status is want, f"{fn.__name__}{args!r}: ConfigError({e.status!r}), expected {want!r}"
        assert isinstance(e, ValueError), "ConfigError is a ValueError"
        return e
    pytest.fail(f"{fn.__name__}{args!r} {kwargs!r} returned {r!r}, expected ConfigError({want!r})")


def type_error(fn, *args, **kwargs) -> None:
    try:
        r = fn(*args, **kwargs)
    except TypeError:
        return
    pytest.fail(f"{fn.__name__}{args!r} returned {r!r}, expected TypeError")


def is_me(c: blasius.caller) -> bool:
    """The caller is this module (pytest imports it as bindings_check) and this file."""
    return c.object == __name__ and c.file is not None and os.path.abspath(c.file) == ME


def programmatic(s: source) -> bool:
    return s in (source.application, source.consumer_default)


def explain(f: field, s: blasius.slot = blasius.dense_lp64) -> blasius.provenance:
    p = blasius.explain(f, s)
    assert isinstance(p, blasius.provenance), f"explain({f}, {s}) returned {p!r}"
    return p


def expect_field(f: field, s: blasius.slot, value: str, src: source) -> None:
    p = explain(f, s)
    assert p.value == value and p.source is src, (
        f"{f} {s}: got {p.value!r} from {p.source}, expected {value!r} from {src}")
    if programmatic(src):
        assert is_me(p.caller), f"{f}: caller {p.caller!r}, expected this script"
        assert p.origin is None, f"{f}: origin {p.origin!r} for code"


def find_shadowed(p: blasius.provenance, src: source, value: str, reason: shadow_reason):
    for s in p.shadowed:
        if s.source is src and s.value == value and s.reason is reason:
            return s
    return None


def expect_shadowed(f: field, s: blasius.slot, src: source, value: str, reason: shadow_reason) -> None:
    p = explain(f, s)
    sh = find_shadowed(p, src, value, reason)
    assert sh is not None, f"{f} {s}: no shadowed {value!r} from {src} ({reason}) among {p.shadowed!r}"
    if programmatic(src):
        assert is_me(sh.caller), f"{f}: shadowed caller {sh.caller!r}"
    assert sh.detail is not None, "shadowed without detail"


def info(s: blasius.slot) -> blasius.slot_info:
    i = blasius.get_slot_info(s)
    assert isinstance(i, blasius.slot_info), f"get_slot_info({s}) returned {i!r}"
    return i


def same_slot(a: blasius.slot_info, b: blasius.slot_info) -> bool:
    names = ("active", "provider_name", "library_path", "prefix", "suffix", "binding", "thread_control", "control_kind",
             "serving_runtime", "backend", "swap_count", "last_failure_status", "last_failure")
    iso = ("primed", "rebound", "initialised", "prepare_ns")
    return (all(getattr(a, n) == getattr(b, n) for n in names)
            and all(getattr(a.isolation, n) == getattr(b.isolation, n) for n in iso))


def base(p: str | None) -> str:
    return Path(p).name if p else ""


def mapped() -> set[str]:
    return {os.path.realpath(p) for p in object_files.mapped()}


# ==================================================== configuration ====

def test_fields() -> None:
    for s in (blasius.dense_lp64, blasius.dense_ilp64, blasius.sparse_lp64, blasius.sparse_ilp64):
        sparse = s in (blasius.sparse_lp64, blasius.sparse_ilp64)
        expect_field(field.baseline, s, "reference" if sparse else "shipped-baseline", source.default_search)
        ok(blasius.default_provider(s, name="openblas"), "default_provider")
        expect_field(field.provider, s, "openblas", source.consumer_default)
        ok(blasius.set_provider(s, blasius.provider_spec(name="mkl")), "set_provider")
        expect_field(field.provider, s, "mkl", source.application)
        expect_shadowed(field.provider, s, source.consumer_default, "openblas", shadow_reason.lower_tier)

        ok(blasius.default_baseline(s, name="openblas", threading=blasius.threading.serial), "default_baseline")
        expect_field(field.baseline, s, "openblas,threading=serial", source.consumer_default)
        ok(blasius.set_baseline(s, fixture("/opt/blas/libmyblas.so")), "set_baseline")
        expect_field(field.baseline, s, "/opt/blas/libmyblas.so,prefix=fx_,suffix=", source.application)
        expect_shadowed(field.baseline, s, source.consumer_default, "openblas,threading=serial", shadow_reason.lower_tier)

        ok(blasius.default_auto_order(s, ["aocl", "mkl"]), "default_auto_order")
        expect_field(field.auto_order, s, "aocl,mkl", source.consumer_default)
        ok(blasius.set_auto_order(s, ("armpl",)), "set_auto_order")
        expect_field(field.auto_order, s, "armpl", source.application)
        expect_shadowed(field.auto_order, s, source.consumer_default, "aocl,mkl", shadow_reason.lower_tier)

    # _all reaches both widths: a word is fine there.
    ok(blasius.default_provider(blasius.dense_all, name="aocl"))
    expect_shadowed(field.provider, blasius.dense_lp64, source.consumer_default, "aocl", shadow_reason.lower_tier)
    expect_shadowed(field.provider, blasius.dense_ilp64, source.consumer_default, "aocl", shadow_reason.lower_tier)

    # Process-wide fields; the slot argument is ignored for them.
    ok(blasius.default_threads(2))
    expect_field(field.threads, blasius.dense_lp64, "2", source.consumer_default)
    ok(blasius.set_threads(4))
    expect_field(field.threads, blasius.sparse_all, "4", source.application)
    expect_shadowed(field.threads, blasius.dense_lp64, source.consumer_default, "2", shadow_reason.lower_tier)

    pairs = [
        (field.on_missing, blasius.default_on_missing, blasius.on_missing.abort, "abort",
         blasius.set_on_missing, blasius.on_missing.baseline, "baseline"),
        (field.sparse_on_missing, blasius.default_sparse_on_missing, blasius.sparse_on_missing.abort, "abort",
         blasius.set_sparse_on_missing, blasius.sparse_on_missing.status, "status"),
        (field.fortran_unserved, blasius.default_fortran_unserved, blasius.fortran_unserved.abort, "abort",
         blasius.set_fortran_unserved, blasius.fortran_unserved.info, "info"),
        (field.nancheck, blasius.default_nancheck, blasius.nancheck.off, "off",
         blasius.set_nancheck, blasius.nancheck.on, "on"),
        (field.row_major, blasius.default_row_major, blasius.row_major.fast, "fast",
         blasius.set_row_major, blasius.row_major.exact, "exact"),
        (field.load, blasius.default_load, blasius.load.eager, "eager", blasius.set_load, blasius.load.lazy, "lazy"),
        (field.log, blasius.default_log, "info", "info", blasius.set_log, "warning", "warning"),
        (field.preload, blasius.default_preload, blasius.preload.named | blasius.preload.global_, "named,global",
         blasius.set_preload, blasius.preload.none, "none"),
    ]
    for f, default, dv, dtext, setter, sv, stext in pairs:
        ok(default(dv), default.__name__)
        expect_field(f, blasius.dense_lp64, dtext, source.consumer_default)
        ok(setter(sv), setter.__name__)
        expect_field(f, blasius.dense_lp64, stext, source.application)
        expect_shadowed(f, blasius.dense_lp64, source.consumer_default, dtext, shadow_reason.lower_tier)

    # adapter_pin_libs is a list of paths: unset reads "(none)".
    expect_field(field.adapter_pin_libs, blasius.dense_lp64, "(none)", source.default_search)
    ok(blasius.default_adapter_pin_libs(["/opt/a/libpins_a.so", "/opt/b/libpins_b.so"]))
    expect_field(field.adapter_pin_libs, blasius.dense_lp64, "/opt/a/libpins_a.so,/opt/b/libpins_b.so", source.consumer_default)
    ok(blasius.set_adapter_pin_libs(["/opt/c/libpins_c.so"]))
    expect_field(field.adapter_pin_libs, blasius.dense_lp64, "/opt/c/libpins_c.so", source.application)
    expect_shadowed(field.adapter_pin_libs, blasius.dense_lp64, source.consumer_default,
                    "/opt/a/libpins_a.so,/opt/b/libpins_b.so", shadow_reason.lower_tier)

    # default_width is text only: no setter, but explain reports it.
    expect_field(field.default_width, blasius.dense_lp64, "lp64", source.default_search)
    assert not hasattr(blasius, "set_default_width") and not hasattr(blasius, "default_default_width")


def test_consumer() -> None:
    ok(blasius.default_threads(2))
    ok(blasius.default_threads(2))  # the same again agrees
    returns(blasius.default_threads(3), status.shadowed, "a conflicting Consumer default")
    expect_field(field.threads, blasius.dense_lp64, "2", source.consumer_default)
    expect_shadowed(field.threads, blasius.dense_lp64, source.consumer_default, "3", shadow_reason.conflict)

    a = fixture(FX["swap_a"])
    b = fixture(FX["swap_b"])
    ok(blasius.default_provider(blasius.dense_lp64, a))
    returns(blasius.default_provider(blasius.dense_lp64, b), status.shadowed)
    p = explain(field.provider)
    assert p.source is source.consumer_default and "swap_provider_a" in p.value
    assert len(p.shadowed) == 1 and p.shadowed[0].reason is shadow_reason.conflict
    assert "swap_provider_b" in p.shadowed[0].value and is_me(p.shadowed[0].caller)

    # First call: dense LP64 resolves to the first Consumer default.
    assert lp64_tag() == 1, "first call"

    # After resolution a Consumer default never Swaps, and is returned, not raised.
    returns(blasius.default_provider(blasius.dense_lp64, b), status.already_resolved)
    assert lp64_tag() == 1
    p = explain(field.provider)
    assert "swap_provider_a" in p.value
    late = [s for s in p.shadowed if s.reason is shadow_reason.late and s.source is source.consumer_default
            and "swap_provider_b" in s.value and is_me(s.caller)]
    assert len(late) == 1, f"late records: {p.shadowed!r}"

    # The process-wide fields resolved with the first Slot.
    returns(blasius.default_nancheck(blasius.nancheck.off), status.already_resolved)
    expect_shadowed(field.nancheck, blasius.dense_lp64, source.consumer_default, "off", shadow_reason.late)
    returns(blasius.default_threads(5), status.already_resolved)
    expect_field(field.threads, blasius.dense_lp64, "2", source.consumer_default)

    # A slot that has not resolved still takes Consumer defaults.
    ok(blasius.default_baseline(blasius.dense_ilp64, b))

    # Any other Application override applies from then on.
    ok(blasius.set_threads(1))
    expect_field(field.threads, blasius.dense_lp64, "1", source.application)
    ok(blasius.set_nancheck(blasius.nancheck.off))
    expect_field(field.nancheck, blasius.dense_lp64, "off", source.application)


def test_swap() -> None:
    a = fixture(FX["swap_a"], omp=blasius.omp.intel)
    b = fixture(FX["swap_b"])

    # Before resolution: configuration.
    ok(blasius.set_provider(blasius.dense_lp64, a))
    assert lp64_tag() == 1

    # After: a Swap.
    ok(blasius.set_provider(blasius.dense_lp64, b))
    assert lp64_tag() == 2
    ok(blasius.set_provider(blasius.dense_lp64, a))
    assert lp64_tag() == 1
    ok(blasius.set_provider(blasius.dense_lp64, b))
    assert lp64_tag() == 2

    # A Swap to an unopenable path fails (returned, not raised); the old provider serves.
    returns(blasius.set_provider(blasius.dense_lp64, fixture(NO_SUCH)), status.library_not_found)
    assert lp64_tag() == 2
    p = explain(field.provider)
    assert "swap_provider_b" in p.value and p.source is source.application

    # A library that opens but does not respond.
    returns(blasius.set_provider(blasius.dense_lp64, fixture(FX["swap_a"], prefix="nope_")), status.symbol_not_found)
    assert lp64_tag() == 2

    # A prepare refusal: two providers each served by its own copy of an LLVM-family OpenMP runtime.
    # The second is refused with its own status, and the old provider serves.
    ok(blasius.set_provider(blasius.dense_ilp64, blasius.provider_spec(path=FX["omp_a"])))
    assert DISPATCH_DDOT64(3, ONES, 1, ONES, 1) == 11003.0
    returns(blasius.set_provider(blasius.dense_ilp64, blasius.provider_spec(path=FX["omp_b"])), status.refused_openmp_family)
    assert DISPATCH_DDOT64(3, ONES, 1, ONES, 1) == 11003.0 and lp64_tag() == 2
    assert "provider_omp_a" in explain(field.provider, blasius.dense_ilp64).value

    # The Fortran return convention is part of the identity, and provenance reports it.
    ok(blasius.set_provider(blasius.dense_lp64, fixture(FX["swap_b"], fortran_returns=blasius.fortran_returns.f2c)))
    assert lp64_tag() == 2
    p = explain(field.provider)
    assert "swap_provider_b" in p.value and ",fortran_returns=f2c" in p.value, p.value

    # provider = auto after resolution is a Swap to the best available
    # provider. With an empty auto_order (whatever this machine has
    # installed), the search finds no word and lands on the Baseline provider.
    ok(blasius.set_auto_order(blasius.dense_lp64, ()))
    ok(blasius.set_provider(blasius.dense_lp64, name="auto"))
    assert explain(field.provider, blasius.dense_lp64).value == "auto"
    # A Swap to auto with a name-decoration key raises ConfigError before any
    # search, and the Slot keeps what it had.
    before = info(blasius.dense_lp64)
    e = raises(status.bad_value, blasius.set_provider, blasius.dense_lp64, name="auto", suffix="64_")
    assert isinstance(e, ValueError)
    after = info(blasius.dense_lp64)
    assert after.library_path == before.library_path and after.swap_count == before.swap_count
    assert explain(field.provider, blasius.dense_lp64).value == "auto"


def expect_invalid_provider(want: status, s: blasius.slot, spec: blasius.provider_spec | None = None, **kw) -> None:
    for fn in (blasius.set_provider, blasius.default_provider, blasius.set_baseline, blasius.default_baseline):
        if spec is not None:
            raises(want, fn, s, spec)
        else:
            raises(want, fn, s, **kw)


def invalid_inputs() -> None:
    expect_invalid_provider(status.incomplete_identity, blasius.dense_lp64, blasius.provider_spec())
    expect_invalid_provider(status.incomplete_identity, blasius.dense_lp64)  # no spec, no fields
    expect_invalid_provider(status.incomplete_identity, blasius.dense_all, prefix="fx_")

    # A path or lib= cannot serve both widths.
    path = fixture(FX["swap_a"])
    expect_invalid_provider(status.bad_value, blasius.dense_all, path)
    expect_invalid_provider(status.bad_value, blasius.sparse_all, path)
    expect_invalid_provider(status.bad_value, blasius.dense_all, lib="libopenblas.so.0")

    expect_invalid_provider(status.bad_value, blasius.dense_lp64, name="mkl", path="/opt/lib/libmkl_rt.so")
    expect_invalid_provider(status.bad_value, blasius.dense_lp64, name="mkl,threading=serial")
    expect_invalid_provider(status.bad_value, blasius.dense_lp64, name="mkl\0x")  # the wrapper's own refusal
    raises(status.bad_value, blasius.set_baseline, blasius.dense_lp64, name="auto")
    # path= on auto, and each name-decoration key on auto: the same refusal.
    expect_invalid_provider(status.bad_value, blasius.dense_lp64, name="auto", path="/opt/lib/libfoo.so")
    for key in ("prefix", "suffix", "fortran_prefix", "fortran_suffix"):
        for s in (blasius.dense_lp64, blasius.dense_all, blasius.sparse_ilp64):
            expect_invalid_provider(status.bad_value, s, name="auto", **{key: "64_"})
            expect_invalid_provider(status.bad_value, s, blasius.provider_spec.parse(f"auto,{key}=64_"))

    # Out-of-range enums can't be spelled in Python: the type check refuses them.
    type_error(blasius.set_provider, 6, name="mkl")
    type_error(blasius.set_provider, blasius.dense_lp64, name="mkl", binding=99)
    type_error(blasius.set_provider, blasius.dense_lp64, name="mkl", fortran_returns="f2c")
    type_error(blasius.set_on_missing, 7)
    type_error(blasius.set_on_missing, blasius.sparse_on_missing.status)  # a value for sparse alone
    type_error(blasius.set_fortran_unserved, blasius.on_missing.abort)
    type_error(blasius.explain, 42, blasius.dense_lp64)
    type_error(blasius.set_preload, 4)
    type_error(blasius.provider_spec, colour="blue")
    type_error(blasius.set_provider, blasius.dense_lp64, blasius.provider_spec(name="mkl"), name="aocl")
    type_error(blasius.set_provider, blasius.dense_lp64, "mkl")  # spec text is parse()'s

    raises(status.bad_value, blasius.set_auto_order, blasius.dense_lp64, ["mkl", "auto"])
    raises(status.bad_value, blasius.default_auto_order, blasius.dense_lp64, ["mkl,threading=serial"])
    raises(status.bad_value, blasius.set_auto_order, blasius.dense_lp64, ["mkl", "ao\0cl"])
    raises(status.bad_value, blasius.set_auto_order, blasius.dense_lp64, ["/opt/lib/libmkl_rt.so"])

    raises(status.bad_value, blasius.set_threads, -1)
    raises(status.bad_value, blasius.default_threads, -8)
    raises(status.bad_value, blasius.set_log, "")
    raises(status.bad_value, blasius.default_log, "")
    raises(status.bad_value, blasius.set_log, "warn\ning")
    raises(status.bad_value, blasius.set_log, "info\0")

    raises(status.bad_value, blasius.explain, field.provider, blasius.dense_all)
    raises(status.bad_value, blasius.explain, field.baseline, blasius.sparse_all)

    # Nothing above was recorded.
    expect_field(field.threads, blasius.dense_lp64, "(unset)", source.default_search)


def test_invalid() -> None:
    raises(status.bad_value, blasius.set_config_file, "/etc/a\0b")
    raises(status.bad_value, blasius.set_config_text, "threads = 2\0")
    invalid_inputs()
    # The same after resolution, where set_provider would Swap: still refused
    # before anything is opened.
    ok(blasius.set_provider(blasius.dense_lp64, fixture(FX["swap_a"])))
    ok(blasius.set_provider(blasius.dense_ilp64, fixture(FX["swap_a"], ilp64=True)))
    assert lp64_tag() == 1 and ilp64_tag() == 1
    invalid_inputs()
    assert lp64_tag() == 1 and ilp64_tag() == 1


INJECTED = "# injected\nthreads = 2\nnancheck = \"off\"\n"


def injected_config(origin_prefix: str) -> None:
    """The rest of the C and C++ config_text case, after the injection: the
    injected contents keep file rank (BLASIUS_THREADS=4 is set by wheel_check.py)."""
    ok(blasius.default_nancheck(blasius.nancheck.on))
    ok(blasius.default_row_major(blasius.row_major.fast))

    # File rank: above the Consumer default ...
    p = explain(field.nancheck)
    assert p.value == "off" and p.source is source.file, f"nancheck {p!r}"
    assert p.origin is not None and p.origin.startswith(origin_prefix), f"origin {p.origin!r}"
    assert find_shadowed(p, source.consumer_default, "on", shadow_reason.lower_tier) is not None
    expect_field(field.row_major, blasius.dense_lp64, "fast", source.consumer_default)

    # ... and below the environment.
    p = explain(field.threads)
    assert p.value == "4" and p.source is source.env and p.origin == "BLASIUS_THREADS", f"threads {p!r}"
    s = find_shadowed(p, source.file, "2", shadow_reason.lower_tier)
    assert s is not None and s.origin is not None and s.origin.startswith(origin_prefix)

    # An Application override still beats the environment.
    ok(blasius.set_threads(6))
    expect_field(field.threads, blasius.dense_lp64, "6", source.application)

    # After first use (the explain above read the sources) injection is refused.
    returns(blasius.set_config_text("threads = 9\n"), status.already_resolved)
    returns(blasius.set_config_file("/nonexistent/blasius.toml"), status.already_resolved)
    expect_field(field.threads, blasius.dense_lp64, "6", source.application)


def test_config_text() -> None:
    """The C and C++ config_text case: `import blasius` read no configuration,
    so injected text takes effect."""
    ok(blasius.set_config_text(INJECTED), "set_config_text after import")
    injected_config("<injected>")


def test_config_file() -> None:
    """The same through set_config_file. The import handed in discovery dirs
    (here one by hand, as for scipy-openblas): that reads no configuration either."""
    returns(blasius._blasius._set_discovery_dir("scipy-openblas", blasius.width.lp64, "/nonexistent/scipy/lib"),
            status.ok, "_set_discovery_dir")
    conf = os.path.abspath("injected.toml")
    with open(conf, "w") as f:
        f.write(INJECTED)
    ok(blasius.set_config_file(conf), "set_config_file after import")
    injected_config(conf + ":")


def test_config_after_call() -> None:
    ok(blasius.set_provider(blasius.dense_lp64, fixture(FX["swap_a"])))
    assert lp64_tag() == 1
    returns(blasius.set_config_text("threads = 9\n"), status.already_resolved)
    returns(blasius.set_config_file("/nonexistent/blasius.toml"), status.already_resolved)
    expect_field(field.threads, blasius.dense_lp64, "(unset)", source.default_search)


def test_buffer() -> None:
    long_level = "x" * 3000
    ok(blasius.default_log("info"))
    returns(blasius.default_log("debug"), status.shadowed)
    ok(blasius.set_log(long_level))
    p = explain(field.log)
    assert p.value == long_level and p.source is source.application and is_me(p.caller)
    assert len(p.shadowed) == 2
    assert p.shadowed[0].value == "info" and p.shadowed[0].reason is shadow_reason.lower_tier
    assert p.shadowed[1].value == "debug" and p.shadowed[1].reason is shadow_reason.conflict
    assert is_me(p.shadowed[0].caller) and is_me(p.shadowed[1].caller)
    # The result owns its strings: it outlives every later call.
    ok(blasius.set_log("error"))
    assert p.value == long_level
    expect_field(field.log, blasius.dense_lp64, "error", source.application)


def test_attribution() -> None:
    # A request from this script names it.
    ok(blasius.default_threads(2))
    p = explain(field.threads)
    assert p.caller.object == __name__ and os.path.abspath(p.caller.file) == ME, f"caller {p.caller!r}"

    # A Consumer default made at import by the module fake_consumer names it and its file.
    import fake_consumer
    fc_file = os.path.abspath(fake_consumer.__file__)
    every = blasius.explain()
    p = every["dense.lp64.provider"]
    print(f"explain()['dense.lp64.provider'] = {p!r}")
    assert p.source is source.consumer_default and p.value == "openblas", f"{p!r}"
    assert p.caller.object == "fake_consumer" and os.path.abspath(p.caller.file) == fc_file, f"caller {p.caller!r}"
    assert every["nancheck"].caller.object == "fake_consumer"

    # A function defined in fake_consumer, called from here: the module whose code makes the request.
    ok(fake_consumer.prefer_fast_row_major())
    p = explain(field.row_major)
    assert p.caller.object == "fake_consumer" and os.path.abspath(p.caller.file) == fc_file, f"caller {p.caller!r}"

    # Per thread: each thread's request names its own calling module.
    results: dict[str, object] = {}

    def from_main() -> None:
        results["main"] = blasius.default_load(blasius.load.lazy)

    t1 = threading.Thread(target=from_main)
    t2 = threading.Thread(target=lambda: results.__setitem__("fc", fake_consumer.set_log_level("info")))
    t1.start(), t2.start(), t1.join(), t2.join()
    ok(results["main"])
    ok(results["fc"])
    expect_field(field.load, blasius.dense_lp64, "lazy", source.consumer_default)
    assert explain(field.log).caller.object == "fake_consumer"

    # A request the wrapper refuses before reaching C leaves no attribution
    # behind: the next C request on this thread (through ctypes) is not this
    # module's.
    raises(status.bad_value, blasius.set_log, "info\0")
    assert LIB.blasius_default_on_missing(1) == 0  # BLASIUS_ON_MISSING_ABORT, BLASIUS_STATUS_OK
    p = explain(field.on_missing)
    assert p.value == "abort" and p.caller.object != __name__ and p.caller.file is None, f"C caller {p.caller!r}"


def test_status_names() -> None:
    members = list(blasius.status)
    assert len(members) == 18, f"{len(members)} statuses"
    seen = set()
    for i, s in enumerate(members):
        name = blasius.status_string(s)
        assert name == s.name, f"status_string({s}) = {name!r}"
        assert name == LIB.blasius_status_string(i).decode(), f"C name of {i}"
        assert name not in seen and name != "unknown"
        seen.add(name)
    assert LIB.blasius_status_string(len(members)).decode() == "unknown", "the C layer knows a status Python lacks"
    assert blasius.status_string(status.already_resolved) == "already_resolved"


def test_status_split() -> None:
    """Which statuses raise: exactly the three invalid-input ones (docs/API_PYTHON.md).
    Every other status, success or failure, is returned."""
    raising = {status.incomplete_identity, status.unknown_key, status.bad_value}
    # Through the calls: each kind of outcome, success and failure.
    ok(blasius.default_threads(2))
    returns(blasius.default_threads(3), status.shadowed)
    raises(status.bad_value, blasius.default_threads, -1)
    raises(status.unknown_key, blasius.provider_spec.parse, "mkl,colour=blue")
    raises(status.incomplete_identity, blasius.set_provider, blasius.dense_lp64)
    returns(blasius.set_provider(blasius.dense_lp64, fixture(NO_SUCH)), status.ok)  # configuration before resolution
    r = blasius.lookup("cblas_ddot", blasius.width.lp64)  # resolves; the fixture is missing, so the Shipped baseline serves
    assert isinstance(r, int) and not isinstance(r, status), f"lookup {r!r}"
    returns(blasius.set_provider(blasius.dense_lp64, fixture(NO_SUCH)), status.library_not_found)
    returns(blasius.default_threads(4), status.already_resolved)
    raises(status.bad_value, blasius.lookup, "no_such_routine", blasius.width.lp64)
    for s in blasius.status:
        print(f"  {s.name:32} -> {'raises ConfigError' if s in raising else 'returned'}")


def test_spec_text() -> None:
    s = blasius.provider_spec.parse("/opt/lib/libopenblas64_.so,suffix=64_,threading=serial")
    assert s.path == "/opt/lib/libopenblas64_.so" and s.suffix == "64_" and s.threading is blasius.threading.serial
    assert s.name is None and s.prefix is None and s.binding is None and s.omp is None
    e = blasius.provider_spec.parse("mkl,prefix=")
    assert e.name == "mkl" and e.prefix == "" and e.suffix is None, "stated empty vs not stated"
    raises(status.unknown_key, blasius.provider_spec.parse, "mkl,colour=blue")
    raises(status.bad_value, blasius.provider_spec.parse, "mkl\0")

    assert s.to_string() == "/opt/lib/libopenblas64_.so,suffix=64_,threading=serial"
    comma = blasius.provider_spec(path="/opt/a,b/libx.so", prefix="")
    back = blasius.provider_spec.parse(comma.to_string())
    assert back.path == "/opt/a,b/libx.so" and back.prefix == "" and back.suffix is None
    assert back == comma and back != s
    long_path = "/opt/" + "p" * 200 + "/libx.so"
    assert blasius.provider_spec(path=long_path).to_string() == long_path
    raises(status.incomplete_identity, blasius.provider_spec().to_string)

    en = blasius.provider_spec.parse("mkl,binding=runtime_load,omp=gnu")
    assert en.binding is blasius.binding.runtime_load and en.omp is blasius.omp.gnu
    assert en.lapacke is None and en.threading is None and en.backend is None
    t = blasius.provider_spec(name="mkl", lapacke=blasius.lapacke.auto_, backend=blasius.backend.cpu).to_string()
    assert t == "mkl,lapacke=auto,backend=cpu", t
    raises(status.bad_value, blasius.provider_spec(name="mkl", lib="libmkl_rt.so").to_string)

    # The Fortran return convention round-trips; a bad value is refused.
    assert en.fortran_returns is None
    f2c = blasius.provider_spec.parse("/opt/lib/libg77lapack.so,fortran_returns=f2c")
    assert f2c.fortran_returns is blasius.fortran_returns.f2c
    assert f2c.to_string() == "/opt/lib/libg77lapack.so,fortran_returns=f2c"
    t = blasius.provider_spec(name="mkl", fortran_returns=blasius.fortran_returns.intel).to_string()
    assert t == "mkl,fortran_returns=intel", t
    assert blasius.provider_spec.parse(t) == blasius.provider_spec(name="mkl", fortran_returns=blasius.fortran_returns.intel)
    assert [v.name for v in blasius.fortran_returns] == ["gnu", "intel", "f2c"]
    raises(status.bad_value, blasius.provider_spec.parse, "mkl,fortran_returns=g77")

    # The CBLAS source round-trips like the LAPACKE one; a bad value is refused.
    assert en.cblas is None
    t = blasius.provider_spec(name="mkl", lapacke=blasius.lapacke.native, cblas=blasius.cblas.adapter).to_string()
    assert t == "mkl,lapacke=native,cblas=adapter", t
    back = blasius.provider_spec.parse(t)
    assert back.cblas is blasius.cblas.adapter and back == blasius.provider_spec(name="mkl", lapacke=blasius.lapacke.native, cblas=blasius.cblas.adapter)
    assert [v.name for v in blasius.cblas] == ["auto_", "native", "adapter"]
    raises(status.bad_value, blasius.provider_spec.parse, "mkl,cblas=auto_")

    # Read-only once made: threads can share one.
    try:
        s.name = "mkl"
    except AttributeError:
        pass
    else:
        pytest.fail("provider_spec fields are writable")
    print(repr(en))


def test_errors() -> None:
    """Acceptance: default_provider after resolution returns already_resolved
    without raising; set_provider(dense_all, path=...) raises ConfigError."""
    assert DISPATCH_DDOT(3, ONES, 1, ONES, 1) == 3.0  # first call: dense LP64 resolves (the Shipped baseline)
    assert info(blasius.dense_lp64).active
    r = blasius.default_provider(blasius.dense_lp64, name="openblas")
    assert r is blasius.status.already_resolved, f"default_provider after resolution: {r!r}"
    e = raises(status.bad_value, blasius.set_provider, blasius.dense_all, path=FX["swap_a"])
    print(f"set_provider(dense_all, path=...) raised {type(e).__name__}: {e}")
    assert issubclass(ConfigError, ValueError)


def test_explain_all() -> None:
    ok(blasius.default_threads(3))
    ok(blasius.set_provider(blasius.dense_ilp64, name="mkl"))
    every = blasius.explain()
    keys = [f"{surf}.{w}.{f}" for surf in ("dense", "sparse") for w in ("lp64", "ilp64")
            for f in ("provider", "baseline", "auto_order")]
    keys += ["threads", "on_missing", "sparse.on_missing", "fortran.unserved", "nancheck", "row_major", "load", "log", "preload",
             "default_width", "adapter_pin_libs"]
    assert sorted(every) == sorted(keys), f"explain() keys {sorted(every)}"
    assert all(isinstance(v, blasius.provenance) for v in every.values())
    # Every field of every Slot: the same as the per-field form.
    for surf, s in (("dense.lp64", blasius.dense_lp64), ("dense.ilp64", blasius.dense_ilp64),
                    ("sparse.lp64", blasius.sparse_lp64), ("sparse.ilp64", blasius.sparse_ilp64)):
        for f in (field.provider, field.baseline, field.auto_order):
            one, all_ = explain(f, s), every[f"{surf}.{f.name}"]
            assert one.value == all_.value and one.source is all_.source, f"{surf}.{f.name}"
    for f in (field.threads, field.on_missing, field.nancheck, field.row_major, field.load, field.log, field.preload,
              field.default_width, field.adapter_pin_libs):
        assert explain(f).value == every[f.name].value, f.name
    assert explain(field.sparse_on_missing).value == every["sparse.on_missing"].value == "(unset)"
    assert explain(field.fortran_unserved).value == every["fortran.unserved"].value == "info"
    assert every["threads"].value == "3" and is_me(every["threads"].caller)
    assert every["dense.ilp64.provider"].value == "mkl" and every["dense.ilp64.provider"].source is source.application
    print(repr(every["threads"]))


# ============================================================ run time ====

def test_introspect() -> None:
    for s in (blasius.dense_lp64, blasius.dense_ilp64, blasius.sparse_lp64, blasius.sparse_ilp64):
        i = info(s)
        assert not i.active and i.swap_count == 0 and i.provider_name is None and i.library_path is None
        assert i.prefix is None and i.binding is None and i.backend is None
        assert i.last_failure_status is status.ok and i.last_failure is None

    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(1)))
    assert lp64_tag() == 1
    i = info(blasius.dense_lp64)
    print(f"dense lp64 after first call: {i!r}")
    assert i.active and i.provider_name == base(FX["swap_a"]) and i.library_path == FX["swap_a"]
    assert i.prefix == "fx_" and i.suffix == ""
    assert i.binding is blasius.binding.runtime_load
    assert i.thread_control is blasius.thread_control.openblas
    assert i.backend is blasius.backend.cpu
    assert i.swap_count == 1 and i.last_failure_status is status.ok and i.last_failure is None
    assert i.isolation.prepare_ns > 0

    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(2)))
    i = info(blasius.dense_lp64)
    assert i.library_path == FX["swap_b"] and i.swap_count == 2

    returns(blasius.set_provider(blasius.dense_lp64, fixture(NO_SUCH)), status.library_not_found)
    failed = info(blasius.dense_lp64)
    print(f"dense lp64 after a failed Swap: {failed!r}")
    assert failed.library_path == FX["swap_b"] and failed.swap_count == 2
    assert failed.last_failure_status is status.library_not_found and "open" in failed.last_failure
    assert lp64_tag() == 2

    ok(blasius.set_provider(blasius.dense_ilp64, swap_fixture(1, True)))
    assert ilp64_tag() == 1
    ok(blasius.set_provider(blasius.dense_ilp64, swap_fixture(2, True)))
    assert ilp64_tag() == 2
    assert same_slot(info(blasius.dense_lp64), failed)
    i = info(blasius.dense_ilp64)
    assert i.library_path == FX["swap_b"] and i.suffix == "64_" and i.swap_count == 2
    assert i.last_failure_status is status.ok

    # Sparse, after the Slot's first use (no sparse calls in Python: through C).
    assert LIB.blasius_sparse_provider_name(0) == b"reference"
    i = info(blasius.sparse_lp64)
    assert i.active and i.provider_name == "reference" and i.library_path is None
    assert i.prefix is None and i.suffix is None and i.binding is None
    assert i.backend is blasius.backend.cpu and i.swap_count == 1

    raises(status.bad_value, blasius.get_slot_info, blasius.dense_all)
    raises(status.bad_value, blasius.get_slot_info, blasius.sparse_all)
    type_error(blasius.get_slot_info, 6)


def test_lookup() -> None:
    # No call made: the Default search starts from the Baseline provider, fixture A.
    ok(blasius.set_baseline(blasius.dense_lp64, swap_fixture(1)))
    assert not info(blasius.dense_lp64).active

    fn = blasius.lookup("cblas_ddot", blasius.width.lp64)
    assert isinstance(fn, int) and fn != 0, f"lookup returned {fn!r}"
    # Acceptance: the int address is callable through ctypes.CFUNCTYPE.
    ddot = ctypes.CFUNCTYPE(ctypes.c_double, ctypes.c_int, ctypes.POINTER(ctypes.c_double), ctypes.c_int,
                            ctypes.POINTER(ctypes.c_double), ctypes.c_int)(fn)
    r = ddot(3, ONES, 1, ONES, 1)
    print(f"lookup('cblas_ddot') = {fn:#x}; through ctypes.CFUNCTYPE: {r}")
    assert r == 3.0
    i = info(blasius.dense_lp64)
    assert i.active and i.library_path == FX["swap_a"] and i.swap_count == 1
    assert explain(field.provider).source is source.default_search

    # The pointer keeps calling A after a Swap to B; dispatch follows B.
    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(2)))
    assert lp64_tag() == 2 and fn_tag(fn) == 1
    after = blasius.lookup("cblas_ddot", blasius.width.lp64)
    assert fn_tag(after) == 2 and fn_tag(fn) == 1

    # A routine neither B nor its Baseline provider (A) serves is Unserved: returned, not raised.
    returns(blasius.lookup("cblas_dnrm2", blasius.width.lp64), status.unserved)

    ok(blasius.set_provider(blasius.dense_ilp64, swap_fixture(1, True)))
    d64 = blasius.lookup("cblas_ddot", blasius.width.ilp64)
    assert DDOT64(d64)(3, ONES, 1, ONES, 1) == 3.0

    nan = blasius.lookup("LAPACKE_get_nancheck", blasius.width.lp64)
    assert INT_FN(nan)() in (0, 1)

    raises(status.bad_value, blasius.lookup, "cblas_ddot_64", blasius.width.lp64)
    raises(status.bad_value, blasius.lookup, "openblas_get_num_threads", blasius.width.lp64)
    raises(status.bad_value, blasius.lookup, "", blasius.width.lp64)
    raises(status.bad_value, blasius.lookup, "cblas_ddot\0", blasius.width.lp64)
    type_error(blasius.lookup, "cblas_ddot", 2)


def test_named() -> None:
    a, b = swap_fixture(1), swap_fixture(2)
    ok(blasius.set_provider(blasius.dense_lp64, a))
    assert lp64_tag() == 1
    before = info(blasius.dense_lp64)

    fn = blasius.lookup_named(b, blasius.width.lp64, "cblas_ddot")
    assert fn_tag(fn) == 2 and lp64_tag() == 1
    i = info(blasius.dense_lp64)
    assert same_slot(i, before) and i.swap_count == 1

    returns(blasius.lookup_named(fixture(NO_SUCH), blasius.width.lp64, "cblas_ddot"), status.library_not_found)
    assert same_slot(info(blasius.dense_lp64), before) and lp64_tag() == 1
    returns(blasius.lookup_named(fixture(FX["swap_b"], prefix="nope_"), blasius.width.lp64, "cblas_ddot"),
            status.symbol_not_found)

    ok(blasius.set_provider(blasius.dense_lp64, b))
    assert lp64_tag() == 2 and info(blasius.dense_lp64).swap_count == 2

    d64 = blasius.lookup_named(swap_fixture(2, True), blasius.width.ilp64, "cblas_ddot")
    assert DDOT64(d64)(3, ONES, 1, ONES, 1) == 6.0

    raises(status.incomplete_identity, blasius.lookup_named, blasius.provider_spec(), blasius.width.lp64, "cblas_ddot")
    returns(blasius.lookup_named(blasius.provider_spec(name="auto"), blasius.width.lp64, "cblas_ddot"), status.unsupported)
    raises(status.bad_value, blasius.lookup_named, b, blasius.width.lp64, "no_such_routine")


def test_raw() -> None:
    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(1)))
    fn = blasius.lookup_raw("openblas_get_num_threads", blasius.width.lp64)
    assert INT_FN(fn)() == 1001  # the plain name, verbatim: 1000 + A's tag
    assert fn_tag(blasius.lookup_raw("fx_cblas_ddot", blasius.width.lp64)) == 1
    returns(blasius.lookup_raw("cblas_ddot", blasius.width.lp64), status.symbol_not_found)
    returns(blasius.lookup_raw("blasius_no_such_symbol_anywhere", blasius.width.lp64), status.symbol_not_found)
    raises(status.bad_value, blasius.lookup_raw, "", blasius.width.lp64)


def test_coverage() -> None:
    ok(blasius.set_provider(blasius.dense_lp64, fixture(FX["coverage"], "fxc_")))
    ok(blasius.set_baseline(blasius.dense_lp64, fixture(FX["gap_baseline"], "fxb_")))

    # Neither query resolves an empty Slot.
    returns(blasius.get_coverage(blasius.dense_lp64), status.no_provider)
    returns(blasius.get_route("cblas_ddot", blasius.width.lp64), status.no_provider)

    assert isinstance(blasius.lookup("cblas_dgemm", blasius.width.lp64), int)  # resolves, calls nothing

    c = blasius.get_coverage(blasius.dense_lp64)
    assert isinstance(c, blasius.coverage), f"{c!r}"
    print(f"coverage: {c.routine_count} routines, {c.native_count} native, {c.adapter_count} adapter, gaps {c.gaps!r}")
    assert c.active_provider == FX["coverage"] and c.baseline_provider == FX["gap_baseline"]
    assert [g.routine for g in c.gaps] == ["cblas_drotmg", "LAPACKE_dgesv"]
    for g in c.gaps:
        assert g.route is blasius.route.gap_baseline and g.provider == FX["gap_baseline"]
    assert c.adapter_count == 0 and c.native_count + 2 == c.routine_count

    for g in c.gaps:
        r = blasius.get_route(g.routine, blasius.width.lp64)
        assert r.routine == g.routine and r.route is blasius.route.gap_baseline and r.provider == FX["gap_baseline"]
    r = blasius.get_route("cblas_ddot", blasius.width.lp64)
    assert r.route is blasius.route.native and r.provider == FX["coverage"]
    assert blasius.get_route("LAPACKE_dgetrf", blasius.width.lp64).route is blasius.route.native

    raises(status.bad_value, blasius.get_coverage, blasius.sparse_lp64)
    raises(status.bad_value, blasius.get_coverage, blasius.dense_all)
    returns(blasius.get_coverage(blasius.dense_ilp64), status.no_provider)
    raises(status.bad_value, blasius.get_route, "LAPACKE_set_nancheck", blasius.width.lp64)
    raises(status.bad_value, blasius.get_route, "no_such_routine", blasius.width.lp64)


def test_bypass() -> None:
    """An override Consumer with the fake provider preloaded (set by wheel_check.py). macOS binds the
    Consumer to the library it was linked with, so a preloaded one bypasses nothing there."""
    returns(blasius.get_bypasses(blasius.dense_lp64), status.no_provider)
    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(1)))
    ctypes.CDLL(FX["bypass_consumer"], mode=os.RTLD_LOCAL)
    assert isinstance(blasius.lookup("cblas_ddot", blasius.width.lp64), int)  # first use: resolves, and scans

    darwin = sys.platform == "darwin"
    returns(blasius.set_provider(blasius.dense_lp64, swap_fixture(2)), status.ok if darwin else status.swapped_with_bypass)  # published
    assert lp64_tag() == 2
    b = blasius.get_bypasses(blasius.dense_lp64)
    print(f"bypasses: {b!r}")
    if darwin:
        assert b == []
    else:
        assert isinstance(b, list) and len(b) == 1
        assert b[0].consumer == FX["bypass_consumer"] and base(b[0].object) == base(FX["bypass_object"]) and b[0].routines == 1
    returns(blasius.get_bypasses(blasius.dense_ilp64), status.no_provider)
    raises(status.bad_value, blasius.get_bypasses, blasius.sparse_lp64)
    raises(status.bad_value, blasius.get_bypasses, blasius.dense_all)

    if sys.platform.startswith("linux"):  # the scan of every module: this Consumer is one
        b = blasius.scan_bypasses(blasius.dense_lp64)
        assert [x.consumer for x in b] == [FX["bypass_consumer"]] and blasius.scan_bypasses(blasius.dense_ilp64) == []
    else:
        returns(blasius.scan_bypasses(blasius.dense_lp64), status.unsupported)
    raises(status.bad_value, blasius.scan_bypasses, blasius.sparse_lp64)


class CBuildInfo(ctypes.Structure):
    """blasius_build_info, read through the C call itself."""

    _fields_ = [
        ("lapacke_adapter", ctypes.c_int),
        ("adapter_pin_slots", ctypes.c_int),
        ("adapter_pin_slots_used", ctypes.c_int * 2),
        ("adapter_pin_cap", ctypes.c_int),
    ]


def c_build_info() -> CBuildInfo:
    b = CBuildInfo()
    st = LIB.blasius_get_build_info(ctypes.byref(b))
    assert st == 0, f"blasius_get_build_info returned {st}"
    return b


def build_info() -> blasius.build_info:
    """get_build_info(), checked field by field against the C call."""
    b = blasius.get_build_info()
    assert isinstance(b, blasius.build_info), f"get_build_info: returned {b!r}"
    c = c_build_info()
    assert b.lapacke_adapter is bool(c.lapacke_adapter), f"lapacke_adapter: {b!r}"
    assert b.adapter_pin_slots == c.adapter_pin_slots, f"adapter_pin_slots: {b!r}"
    assert b.adapter_pin_slots_used == tuple(c.adapter_pin_slots_used), f"adapter_pin_slots_used: {b!r}"
    assert b.adapter_pin_cap == c.adapter_pin_cap, f"adapter_pin_cap: {b!r}"
    return b


def test_build_info() -> None:
    assert LIB.blasius_get_build_info(None) == status.bad_value.value
    b = build_info()
    print(f"build info: {b!r}")
    assert b.adapter_pin_cap == (64 if b.lapacke_adapter else 0)
    assert b.adapter_pin_slots_used == (0, 0)
    assert 0 <= b.adapter_pin_slots <= b.adapter_pin_cap
    for name in ("lapacke_adapter", "adapter_pin_slots", "adapter_pin_slots_used", "adapter_pin_cap"):
        try:
            setattr(b, name, 1)
        except AttributeError:
            continue
        pytest.fail(f"build_info.{name} is writable")
    assert not blasius.get_slot_info(blasius.dense_lp64).active  # it resolved nothing


def test_adapter() -> None:
    f = fixture(FX["fortran_a"], "fxf_")
    ok(blasius.set_provider(blasius.dense_lp64, f))
    ok(blasius.set_baseline(blasius.dense_lp64, fixture(FX["gap_baseline"], "fxb_")))
    assert build_info().adapter_pin_slots_used == (0, 0)
    if build_info().adapter_pin_slots == 0:
        # A BLASIUS_ADAPTER_PIN_SLOTS=0 wheel has no pinned entries.
        returns(blasius.lookup("LAPACKE_dgesv", blasius.width.lp64), status.unsupported)
        return
    # An Adapter route returns a pinned entry: a pointer, the same one for
    # a named lookup of the same provider identity (same slot).
    p = blasius.lookup("LAPACKE_dgesv", blasius.width.lp64)
    assert isinstance(p, int) and p != 0, f"lookup: returned {p!r}, expected a pinned entry"
    assert build_info().adapter_pin_slots_used == (1, 0)
    n = blasius.lookup_named(f, blasius.width.lp64, "LAPACKE_dgesv")
    assert n == p, f"lookup_named: returned {n!r}, expected the same pinned entry {p!r}"
    assert build_info().adapter_pin_slots_used == (1, 0)
    r = blasius.get_route("LAPACKE_dgesv", blasius.width.lp64)
    assert r.route is blasius.route.adapter and r.provider == FX["fortran_a"]
    c = blasius.get_coverage(blasius.dense_lp64)
    assert c.adapter_count > 0 and c.native_count + c.adapter_count + len(c.gaps) == c.routine_count

    # A Gap whose Baseline provider has Fortran LAPACK only goes through the
    # Adapter: the Active provider lacks LAPACKE_dgesv, the baseline
    # serves it through a pinned entry. The routes are report-only: no call.
    ok(blasius.set_provider(blasius.dense_lp64, fixture(FX["coverage"], "fxc_")))
    ok(blasius.set_baseline(blasius.dense_lp64, f))
    r = blasius.get_route("LAPACKE_dgesv", blasius.width.lp64)
    assert r.route is blasius.route.baseline_adapter and r.provider == FX["fortran_a"], f"baseline_adapter: {r!r}"
    c = blasius.get_coverage(blasius.dense_lp64)
    assert c.baseline_provider == FX["fortran_a"]
    assert [g.route for g in c.gaps if g.routine == "LAPACKE_dgesv"] == [blasius.route.baseline_adapter]


def expect_inactive(s: blasius.slot) -> None:
    i = info(s)
    assert not i.active and i.swap_count == 0, f"{s} is open: {i!r}"


def test_load_all() -> None:
    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(1)))
    ok(blasius.set_baseline(blasius.dense_lp64, fixture(FX["gap_baseline"], "fxb_")))
    ok(blasius.set_provider(blasius.dense_ilp64, fixture(NO_SUCH, ilp64=True)))
    ok(blasius.set_provider(blasius.sparse_ilp64, name="no_such_sparse_provider"))
    expect_inactive(blasius.dense_lp64)

    st = blasius.load_all()
    print(f"load_all: {st!r}")
    assert ([(e.slot, e.status) for e in st] == [(blasius.dense_lp64, status.ok),
                                               (blasius.dense_ilp64, status.library_not_found),
                                               (blasius.sparse_ilp64, status.library_not_found)])
    i = info(blasius.dense_lp64)
    assert i.active and i.library_path == FX["swap_a"]
    assert info(blasius.dense_ilp64).last_failure_status is status.library_not_found
    i = info(blasius.sparse_ilp64)
    assert i.active and i.provider_name == "reference"
    expect_inactive(blasius.sparse_lp64)
    assert blasius.get_coverage(blasius.dense_lp64).baseline_provider == FX["gap_baseline"]

    again = blasius.load_all()
    assert len(again) == 3 and all(e.status is status.ok for e in again), f"again: {again!r}"
    assert lp64_tag() == 1


def test_load_none() -> None:
    assert blasius.load_all() == []
    for s in (blasius.dense_lp64, blasius.dense_ilp64, blasius.sparse_lp64, blasius.sparse_ilp64):
        expect_inactive(s)


def test_threads() -> None:
    raises(status.bad_value, blasius.set_num_threads, -1)
    assert explain(field.threads).value == "(unset)"
    ok(blasius.set_num_threads(3))
    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(1)))
    assert lp64_tag() == 1 and blasius.get_num_threads() == 3
    ok(blasius.set_num_threads(5))
    assert blasius.get_num_threads() == 5
    p = explain(field.threads)
    assert p.value == "5" and p.source is source.application
    assert info(blasius.dense_lp64).thread_control is blasius.thread_control.openblas
    assert info(blasius.dense_lp64).control_kind is blasius.control_kind.count
    assert info(blasius.dense_lp64).serving_runtime is None
    assert blasius.__version__ == LIB.blasius_version().decode() and "." in blasius.__version__


def test_threads_unsupported() -> None:
    ok(blasius.set_provider(blasius.dense_lp64, fixture(FX["coverage"], "fxc_")))
    assert isinstance(blasius.lookup("cblas_dgemm", blasius.width.lp64), int)
    assert info(blasius.dense_lp64).thread_control is blasius.thread_control.none
    assert info(blasius.dense_lp64).control_kind is blasius.control_kind.none
    returns(blasius.set_num_threads(2), status.unsupported)
    p = explain(field.threads)
    assert p.value == "2" and p.source is source.application
    assert blasius.get_num_threads() == 2


# ============================================================ import time ====

def nothing_open_after_import(what: str) -> None:
    """Right after `import blasius` (nothing in this script calls BLASius
    before): the import opened no provider and resolved no Slot."""
    is_mapped = os.path.realpath(FX["swap_a"]) in mapped()
    print(f"after import under {what}: fixture mapped {is_mapped}; dense lp64 {info(blasius.dense_lp64)!r}")
    assert not is_mapped, "the import opened the configured provider"
    for s in (blasius.dense_lp64, blasius.dense_ilp64, blasius.sparse_lp64, blasius.sparse_ilp64):
        expect_inactive(s)


def both_dense_open() -> None:
    for s, suffix in ((blasius.dense_lp64, ""), (blasius.dense_ilp64, "64_")):
        i = info(s)
        assert i.active and i.library_path == FX["swap_a"] and i.suffix == suffix and i.swap_count == 1, f"{s}: {i!r}"


def test_eager() -> None:
    """BLASIUS_LOAD=eager, dense LP64 and ILP64 configured by env (fixture A):
    the import opens nothing; the first BLAS call (LP64) opens both configured
    Slots, the ILP64 one included."""
    nothing_open_after_import("BLASIUS_LOAD=eager")
    # The import read no configuration: injection and Consumer defaults still count.
    ok(blasius.set_config_text("threads = 2\n"), "set_config_text after import")
    ok(blasius.default_row_major(blasius.row_major.fast))
    assert lp64_tag() == 1, "first call"  # the first BLAS call: the eager load
    both_dense_open()
    assert os.path.realpath(FX["swap_a"]) in mapped()
    expect_inactive(blasius.sparse_lp64)  # not configured: not opened
    expect_inactive(blasius.sparse_ilp64)
    p = explain(field.load)
    assert p.value == "eager" and p.source is source.env
    assert explain(field.threads).value == "2"
    returns(blasius.default_threads(3), status.already_resolved)
    assert ilp64_tag() == 1


def test_eager_load_all() -> None:
    """The same environment, opened by an explicit load_all() instead of a call."""
    nothing_open_after_import("BLASIUS_LOAD=eager")
    st = blasius.load_all()
    print(f"load_all: {st!r}")
    assert [(e.slot, e.status) for e in st] == [(blasius.dense_lp64, status.ok), (blasius.dense_ilp64, status.ok)]
    both_dense_open()
    assert lp64_tag() == 1 and ilp64_tag() == 1
    assert info(blasius.dense_lp64).swap_count == 1


def test_lazy() -> None:
    """The same configuration without BLASIUS_LOAD: the import opens nothing,
    and the first LP64 call opens only dense LP64."""
    nothing_open_after_import("the default load")
    ok(blasius.default_threads(2))  # nothing resolved: Consumer defaults still count
    assert lp64_tag() == 1
    i = info(blasius.dense_lp64)
    assert i.active and i.library_path == FX["swap_a"]
    for s in (blasius.dense_ilp64, blasius.sparse_lp64, blasius.sparse_ilp64):
        expect_inactive(s)
    assert explain(field.load).value == "lazy"


def test_scipy_openblas() -> None:
    """BLASIUS_DENSE_PROVIDER=scipy-openblas: the word resolves to the
    scipy-openblas32 wheel's library, whose lib dir `import blasius` handed in."""
    import importlib.util
    spec = importlib.util.find_spec("scipy_openblas32")
    assert spec is not None and spec.submodule_search_locations
    lib_dir = Path(next(iter(spec.submodule_search_locations))) / "lib"
    assert "scipy_openblas32" not in sys.modules, "import blasius imported scipy_openblas32"
    # Handing in the lib dirs at import read no configuration: injection still counts.
    ok(blasius.set_config_text("threads = 2\n"), "set_config_text after import")
    fn = blasius.lookup("cblas_ddot", blasius.width.lp64)
    assert isinstance(fn, int), f"lookup {fn!r}"
    i = info(blasius.dense_lp64)
    print(f"dense lp64: {i!r}")
    assert i.active and i.library_path is not None
    assert Path(i.library_path).resolve().parent == lib_dir.resolve(), f"{i.library_path} is not in {lib_dir}"
    assert i.prefix == "scipy_"
    p = explain(field.provider)
    assert p.value is not None and p.value.startswith("scipy-openblas") and p.source is source.env, f"{p!r}"
    assert DDOT(fn)(3, ONES, 1, ONES, 1) == 3.0 and DISPATCH_DDOT(3, ONES, 1, ONES, 1) == 3.0
    if importlib.util.find_spec("scipy_openblas64") is not None:
        ok(blasius.set_provider(blasius.dense_ilp64, name="scipy-openblas"))
        assert DISPATCH_DDOT64(3, ONES, 1, ONES, 1) == 3.0
        i = info(blasius.dense_ilp64)
        print(f"dense ilp64: {i!r}")
        assert "scipy_openblas64" in i.library_path


def pip_mkl() -> Path:
    """The libmkl_rt of the installed `mkl` distribution (a stand-in: wheel_check.py). It is
    outside this environment's sys.prefix, as after `pip install --user`."""
    import importlib.metadata
    (lib,) = [f for f in importlib.metadata.files("mkl") if f.name.startswith("libmkl_rt.so")]
    path = Path(lib.locate()).resolve()
    assert path.is_file() and not path.is_relative_to(sys.prefix), path
    return path


def dense_ddots() -> tuple[float, float]:
    """One dispatched ddot (3 when correct) per width, which opens both dense Slots."""
    return DISPATCH_DDOT(3, ONES, 1, ONES, 1), DISPATCH_DDOT64(3, ONES, 1, ONES, 1)


def expect_mkl(library: Path) -> None:
    """Both dense Slots are on the stand-in at `library`."""
    assert dense_ddots() == (30.0, 30.0)
    for s, suffix in ((blasius.dense_lp64, ""), (blasius.dense_ilp64, "_64")):
        i = info(s)
        assert i.active and i.provider_name == library.name and i.suffix == suffix, f"{i!r}"
        assert Path(i.library_path).resolve() == library.resolve(), f"{i.library_path} is not {library}"


def test_mkl_from_pip() -> None:
    """BLASIUS_DENSE_ALL_PROVIDER=mkl without MKLROOT: the oneMKL that pip installed serves both widths."""
    expect_mkl(pip_mkl())


def test_mkl_not_named() -> None:
    """The same oneMKL, which nothing names: the Shipped baseline serves, and oneMKL is not opened."""
    library = pip_mkl()
    assert dense_ddots() == (3.0, 3.0)
    for s in (blasius.dense_lp64, blasius.dense_ilp64):
        assert base(info(s).library_path).startswith("libblasius_openblas_"), f"{info(s)!r}"
    assert not [m for m in mapped() if base(m) == library.name]
    # Named while the program runs, it is found too.
    ok(blasius.set_provider(blasius.dense_all, name="mkl"))
    expect_mkl(library)


def test_mkl_root_first() -> None:
    """MKLROOT names another oneMKL, and it wins over the one that pip installed."""
    library = Path(os.environ["MKLROOT"]) / "lib" / "libmkl_rt.so.3"
    assert library.is_file() and library != pip_mkl()
    expect_mkl(library)


# ================================================================ stress ====

def test_stress() -> None:
    """16 threads call set, default, explain, lookups and Swaps for a fixed
    time with no lock; then the state must be consistent. Run on the abi3 and
    the free-threaded build (where the GIL is off)."""
    import fake_consumer
    duration = float(FX.get("duration", "3"))
    gil = sys._is_gil_enabled() if hasattr(sys, "_is_gil_enabled") else True
    print(f"stress: 16 threads for {duration}s; GIL {'enabled' if gil else 'disabled'}")
    if sysconfig_ft() and gil:
        pytest.fail("a free-threaded interpreter re-enabled the GIL for blasius")
    paths = {1: FX["swap_a"], 2: FX["swap_b"]}
    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(1)))
    ok(blasius.set_provider(blasius.dense_ilp64, swap_fixture(1, True)))
    assert lp64_tag() == 1 and ilp64_tag() == 1  # both widths resolved
    ok(blasius.set_log("main"))  # so a thread never reads the log before any thread set it

    errors: list[str] = []
    swaps = [0] * 16
    calls = [0] * 16
    stop = time.monotonic() + duration
    barrier = threading.Barrier(16)

    def worker(k: int) -> None:
        try:
            barrier.wait()
            n = 0
            while time.monotonic() < stop:
                n += 1
                op = (n + k) % 10
                if op == 0:
                    r = blasius.set_provider(blasius.dense_lp64, swap_fixture(1 + (n + k) % 2))
                    assert r is status.ok, f"Swap lp64: {r!r}"
                    swaps[k] += 1
                elif op == 1:
                    r = blasius.set_provider(blasius.dense_ilp64, swap_fixture(1 + (n + k) % 2, True))
                    assert r is status.ok, f"Swap ilp64: {r!r}"
                elif op == 2:
                    fn = blasius.lookup("cblas_ddot", blasius.width.lp64)
                    assert fn_tag(fn) in (1, 2), "lookup"
                    assert lp64_tag() in (1, 2) and ilp64_tag() in (1, 2), "dispatch"
                elif op == 3:
                    fn = blasius.lookup_named(swap_fixture(2), blasius.width.lp64, "cblas_ddot")
                    assert fn_tag(fn) == 2, "lookup_named"
                    assert INT_FN(blasius.lookup_raw("openblas_get_num_threads", blasius.width.lp64))() > 1000, (
                        "lookup_raw")
                elif op == 4:
                    # Each thread's request names its own module: the value says which.
                    if k % 2:
                        r = fake_consumer.set_log_level(f"fc{k}")
                    else:
                        r = blasius.set_log(f"main{k}")
                    assert r is status.ok, f"set_log {r!r}"
                    ok(blasius.set_threads(1 + k))
                elif op == 5:
                    if n < 50:  # each late default is recorded: a few per thread
                        r = blasius.default_nancheck(blasius.nancheck.off)
                        assert r is status.already_resolved, f"late default: {r!r}"
                    p = blasius.explain(field.log, blasius.dense_lp64)
                    assert isinstance(p, blasius.provenance), f"explain {p!r}"
                    want = "fake_consumer" if p.value.startswith("fc") else __name__
                    assert p.caller.object == want, f"log {p.value!r} attributed to {p.caller.object!r}"
                elif op == 6:
                    every = blasius.explain()
                    assert len(every) == 23 and every["dense.lp64.provider"].source is source.application
                elif op == 7:
                    i = blasius.get_slot_info(blasius.dense_lp64 if k % 2 else blasius.dense_ilp64)
                    assert i.active and i.library_path in paths.values(), f"slot_info {i!r}"
                elif op == 8:
                    s = blasius.provider_spec.parse(f"/opt/{k}/lib{n}.so,prefix=p{k}_,threading=serial")
                    assert blasius.provider_spec.parse(s.to_string()) == s, "spec round trip"
                else:
                    r = blasius.set_num_threads(2)
                    assert r is status.ok, f"set_num_threads {r!r}"
                    assert blasius.get_num_threads() >= 1
            calls[k] = n
        except Exception:
            errors.append(f"thread {k}: {traceback.format_exc()}")

    threads = [threading.Thread(target=worker, args=(k,)) for k in range(16)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    if errors:
        pytest.fail("\n".join(errors[:4]))

    # A consistent final state: what explain says is Active, introspection
    # reports and dispatch calls, and every Swap counted.
    for s, w, tag in ((blasius.dense_lp64, blasius.width.lp64, lp64_tag()),
                      (blasius.dense_ilp64, blasius.width.ilp64, ilp64_tag())):
        i = info(s)
        p = explain(field.provider, s)
        assert i.active and tag in (1, 2) and i.library_path == paths[tag], f"{s}: dispatch tag {tag}, {i!r}"
        assert base(paths[tag]) in p.value and p.source is source.application, f"{s}: explain {p.value!r}"
        assert i.last_failure_status is status.ok
    lp = info(blasius.dense_lp64)
    assert lp.swap_count == 1 + sum(swaps), f"swap_count {lp.swap_count}, {sum(swaps)} Swaps + the first publish"
    p = explain(field.log)
    assert p.caller.object == ("fake_consumer" if p.value.startswith("fc") else __name__), f"log {p!r}"
    assert explain(field.threads).value in {str(1 + k) for k in range(16)}
    late = [s for s in explain(field.nancheck).shadowed if s.reason is shadow_reason.late]
    assert late and all(is_me(s.caller) for s in late), "late nancheck defaults"
    print(f"stress: {sum(calls)} calls, {sum(swaps)} LP64 Swaps; swap_count {lp.swap_count}; "
          f"final lp64 {base(lp.library_path)}, log {p.value!r} from {p.caller.object}")


def sysconfig_ft() -> bool:
    import sysconfig
    return bool(sysconfig.get_config_var("Py_GIL_DISABLED"))


# ================================================================ log sink ====
# `import blasius` installs a Consumer default sink that forwards
# to logging.getLogger("blasius"); set_log_sink / default_log_sink take a callable.

_NEXT_THREADS = [2]


def emit_warning() -> None:
    """A Warning on demand: a Consumer default for `threads` that differs from every
    earlier one (the same trick as tests/capi/test_log_sink_c.c)."""
    _NEXT_THREADS[0] += 1
    blasius.default_threads(_NEXT_THREADS[0])


class Collect(logging.Handler):
    """Collects the records the forwarding sink logs."""

    def __init__(self) -> None:
        super().__init__(logging.DEBUG)
        self.records: list[logging.LogRecord] = []
        self.lock_ = threading.Lock()

    def emit(self, record: logging.LogRecord) -> None:
        with self.lock_:
            self.records.append(record)


def collect() -> Collect:
    """Route the "blasius" logger to a Collect handler only (no stderr)."""
    h = Collect()
    log = logging.getLogger("blasius")
    log.addHandler(h)
    log.propagate = False
    log.setLevel(logging.DEBUG)
    return h


def force_substitution() -> None:
    """A named provider that cannot open, with a Baseline provider: the first BLAS call substitutes."""
    ok(blasius.set_provider(blasius.dense_lp64, blasius.provider_spec(path=NO_SUCH)))
    ok(blasius.set_baseline(blasius.dense_lp64, swap_fixture(1)))
    assert lp64_tag() == 1, "fixture A serves the Baseline"  # first use: the Warning


def test_log_handler() -> None:
    """A logging handler sees the substitution Warning, with its fields as `extra`."""
    h = collect()
    force_substitution()
    subs = [r for r in h.records if getattr(r, "blasius_event", None) == "provider_substituted"]
    assert len(subs) == 1, f"expected one provider_substituted record, got {[r.getMessage() for r in h.records]}"
    r = subs[0]
    assert r.name == "blasius" and r.levelno == logging.WARNING, f"{r.name} {r.levelno}"
    assert r.blasius_slot == "dense_lp64", r.blasius_slot
    assert NO_SUCH in r.blasius_provider, r.blasius_provider
    assert r.blasius_baseline == FX["swap_a"], r.blasius_baseline
    assert r.blasius_routine is None, r.blasius_routine
    assert "falling back to the Default search" in r.getMessage(), r.getMessage()
    assert not r.getMessage().startswith("blasius["), "the message carries no stderr prefix"


def test_log_levels() -> None:
    """Error/Warning/Info/Debug map onto the logging levels, through the log field."""
    h = collect()
    ok(blasius.set_log("debug"))
    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(1)))
    assert lp64_tag() == 1  # a provider opens: an Info record
    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(2)))  # a Swap
    levels = {r.levelno for r in h.records}
    assert logging.INFO in levels, f"no INFO record among {[(r.levelno, r.getMessage()) for r in h.records]}"
    for r in h.records:
        assert r.levelno in (logging.ERROR, logging.WARNING, logging.INFO, logging.DEBUG), r.levelno
        assert isinstance(r.blasius_event, str) and r.blasius_event, r.blasius_event
    events = {r.blasius_event for r in h.records}
    assert "provider_opened" in events, events
    # The log field still gates records before the sink: at error, no Info reaches logging.
    n = len(h.records)
    ok(blasius.set_log("error"))
    ok(blasius.set_provider(blasius.dense_lp64, swap_fixture(1)))
    assert len(h.records) == n, "the log level gates records before the sink"


def test_log_sink_set() -> None:
    """set_log_sink(f) replaces the forwarding sink; set_log_sink(None) restores it."""
    h = collect()
    ok(blasius.default_threads(1))
    emit_warning()
    assert len(h.records) == 1, "the forwarding sink"
    assert h.records[0].blasius_event == "consumer_default_conflict" and h.records[0].blasius_slot is None

    got: list[blasius.log_record] = []
    ok(blasius.set_log_sink(got.append))
    p = explain(field.log_sink)
    assert p.value == "callback" and p.source is source.application, f"{p!r}"
    emit_warning()
    assert len(h.records) == 1 and len(got) == 1, f"logging {len(h.records)}, sink {len(got)}"
    rec = got[0]
    assert isinstance(rec, blasius.log_record), type(rec)
    assert rec.level is blasius.log_level.warning and rec.event is blasius.log_event.consumer_default_conflict, (
        repr(rec))
    assert rec.slot is None and rec.routine is None and rec.provider is None and rec.baseline is None, repr(rec)
    assert isinstance(rec.message, str) and "threads" in rec.message, rec.message
    assert "log_record(" in repr(rec)

    ok(blasius.set_log_sink(None))
    p = explain(field.log_sink)
    assert p.value == "callback" and p.source is source.consumer_default, f"{p!r}"
    emit_warning()
    assert len(h.records) == 2 and len(got) == 1, f"logging {len(h.records)}, sink {len(got)}"

    # A Consumer default replaces the forwarding sink too; an override still beats it.
    mine: list[blasius.log_record] = []
    ok(blasius.default_log_sink(mine.append))
    emit_warning()
    assert len(h.records) == 2 and len(mine) == 1, "default_log_sink replaced the forwarding sink"
    ok(blasius.set_log_sink(got.append))
    emit_warning()
    assert len(mine) == 1 and len(got) == 2
    ok(blasius.set_log_sink(None))
    ok(blasius.default_log_sink(None))  # no default: the C stderr
    assert explain(field.log_sink).value == "stderr"

    type_error(blasius.set_log_sink, 42)
    type_error(blasius.default_log_sink, "not callable")


def test_log_raise() -> None:
    """A sink that raises neither crashes the process nor leaks an exception into C."""
    calls = []

    def bad(rec: blasius.log_record) -> None:
        calls.append(rec)
        raise RuntimeError("sink failure")

    def worse(rec: blasius.log_record) -> None:
        calls.append(rec)
        raise KeyboardInterrupt

    ok(blasius.default_threads(1))
    for sink in (bad, worse):
        ok(blasius.set_log_sink(sink))
        n = len(calls)
        emit_warning()  # the record is dropped; the call returns normally
        assert len(calls) == n + 1, "the sink was called"
        assert sys.exc_info() == (None, None, None)
    # From a thread that never touched Python.
    n = len(calls)
    native_emit()
    assert len(calls) == n + 1, "the sink ran on the native thread"

    # The forwarding sink: a handler that fails (logging reports it itself) and a
    # filter that raises (the extension drops the record).
    ok(blasius.set_log_sink(None))

    class Failing(logging.Handler):
        def emit(self, record: logging.LogRecord) -> None:
            raise OSError("handler failure")

    log = logging.getLogger("blasius")
    log.propagate = False
    h = Failing()
    log.addHandler(h)
    saved, logging.raiseExceptions = logging.raiseExceptions, False  # keep the test's stderr quiet
    try:
        emit_warning()
        log.removeHandler(h)

        def boom(record: logging.LogRecord) -> bool:
            raise ValueError("filter failure")

        log.addFilter(boom)
        emit_warning()
        log.removeFilter(boom)
    finally:
        logging.raiseExceptions = saved
    emit_warning()  # still working
    assert explain(field.log_sink).value == "callback"


def native_emit() -> None:
    """Emit one Warning from a C thread that never touched Python.

    pthread_create is handed blasius_default_threads as the thread function: it
    takes one int (read from the first argument register, which the pointer the
    thread starts with fills) and the thread discards its return value, so the
    call logs a conflicting-defaults Warning from a pure native thread."""
    libc = ctypes.CDLL(None)
    libc.pthread_create.argtypes = [ctypes.POINTER(ctypes.c_ulong), ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
    libc.pthread_join.argtypes = [ctypes.c_ulong, ctypes.c_void_p]
    start = ctypes.cast(LIB.blasius_default_threads, ctypes.c_void_p)
    _NEXT_THREADS[0] += 1
    tid = ctypes.c_ulong()
    assert libc.pthread_create(ctypes.byref(tid), None, start, ctypes.c_void_p(_NEXT_THREADS[0])) == 0, "pthread_create"
    assert libc.pthread_join(tid, None) == 0, "pthread_join"  # ctypes drops the GIL for the wait


def test_log_thread() -> None:
    """A record from a C thread that never touched Python reaches the logger and a Python sink."""
    h = collect()
    ok(blasius.default_threads(1))
    seen = {threading.get_ident()}
    before = threading.active_count()
    native_emit()
    assert len(h.records) == 1, f"{len(h.records)} records from the native thread"
    r = h.records[0]
    assert r.levelno == logging.WARNING and r.blasius_event == "consumer_default_conflict", r.getMessage()
    assert r.thread not in seen, "the record was logged on the native thread"
    got: list[blasius.log_record] = []
    ok(blasius.set_log_sink(got.append))
    native_emit()
    assert len(got) == 1 and len(h.records) == 1, f"sink {len(got)}, logging {len(h.records)}"
    assert threading.active_count() == before, "the native thread is gone"
    gil = sys._is_gil_enabled() if hasattr(sys, "_is_gil_enabled") else True
    print(f"log_thread: GIL {'enabled' if gil else 'disabled'}")
    if sysconfig_ft() and gil:
        pytest.fail("a free-threaded interpreter re-enabled the GIL for blasius")


def test_log_stress() -> None:
    """Sinks replaced while eight threads log, and the GIL held by the setter: no deadlock, no loss."""
    duration = float(FX.get("duration", "2"))
    got = [0]
    lock = threading.Lock()

    def count(rec: blasius.log_record) -> None:
        with lock:
            got[0] += 1

    ok(blasius.default_threads(1))
    errors: list[str] = []
    stop = time.monotonic() + duration
    emitted = [0] * 8

    def logger(k: int) -> None:
        try:
            while time.monotonic() < stop:
                emit_warning()
                emitted[k] += 1
                if k == 0:
                    native_emit()
        except BaseException as e:  # noqa: BLE001
            errors.append(repr(e))

    threads = [threading.Thread(target=logger, args=(k,)) for k in range(8)]
    for t in threads:
        t.start()
    n = 0
    while time.monotonic() < stop:
        ok(blasius.set_log_sink(count))
        ok(blasius.set_log_sink(None))
        n += 1
    for t in threads:
        t.join()
    assert not errors, errors
    print(f"log_stress: {sum(emitted)} warnings from 8 threads, {n} sink sets, {got[0]} delivered to the sink")
    assert n > 0 and sum(emitted) > 0


LOG_CHILD_DONE = "LOG_CHILD_DONE"


def test_log_child() -> None:
    """(Run by test_log_stderr in a child with -W error.) Force the substitution with sys.stderr
    replaced by a buffer, and print what logging wrote to it."""
    import io
    import json
    if "error" not in sys.warnoptions:
        pytest.skip("test_log_stderr runs this in a child under -W error")
    assert not logging.getLogger("blasius").handlers and not logging.getLogger().handlers, "logging is unconfigured"
    real, buffer = sys.stderr, io.StringIO()
    sys.stderr = buffer
    try:
        force_substitution()
    finally:
        sys.stderr = real
    print(json.dumps({"python_stderr": buffer.getvalue()}))


def test_log_stderr() -> None:
    """With no logging configuration, the substitution Warning prints on Python's sys.stderr (not
    only the C stderr), and `python -W error` raises nothing."""
    import json
    import subprocess
    argv = [sys.executable, "-W", "error", "-B", "-m", "pytest", "-s", "-p", "no:logging", "-p", "no:warnings",
            f"{ME}::test_log_child"] + [f"--fixture={k}={v}" for k, v in FX.items()]
    p = subprocess.run(argv, capture_output=True, text=True, env=dict(os.environ))
    print(p.stdout)
    print(p.stderr, file=sys.stderr)
    assert p.returncode == 0, f"the child failed under -W error: {p.returncode}"
    # pytest prints the node's file name before the child's output, on the same line.
    line = re.findall(r'\{"python_stderr": .*\}$', p.stdout, re.M)
    assert line, "the child printed no python_stderr record"
    text = json.loads(line[-1])["python_stderr"]
    assert "falling back to the Default search" in text and NO_SUCH in text, f"Python's stderr got: {text!r}"
    assert text.count("\n") == 1, f"one record, one line: {text!r}"
    # The C stderr stayed empty: the Warning went through the sink, once.
    assert "blasius[" not in p.stderr and "falling back" not in p.stderr, f"C stderr: {p.stderr!r}"


def test_info_helpers() -> None:
    """The LAPACKE info helpers."""
    unserved = blasius.LAPACK_INFO_UNSERVED
    assert isinstance(unserved, int) and unserved == -0x42530000 - 1, unserved
    assert blasius.lapack_info_is_blasius(unserved) is True
    assert blasius.lapack_info_status(unserved) is status.unserved
    for info_ in (0, 1, -1, 7, 2**31 - 1, -(2**31), 2**40, -0x42530000, -0x42530000 - 0x10001):
        assert blasius.lapack_info_is_blasius(info_) is False, info_
        assert blasius.lapack_info_status(info_) is status.ok, info_
    assert blasius.lapack_info_is_blasius(-0x42530000 - 0x10000) is True  # the band's low end
    assert blasius.lapack_info_status(-0x42530000 - 2) is status.internal_error  # in the band, not assigned
    type_error(blasius.lapack_info_status, "x")
