# SPDX-License-Identifier: Apache-2.0
"""blasius.dropin with PyTorch and the blasius-torch package.

Run by torch_package.py, one test per process: a library, once opened, stays mapped, and PyTorch binds
its calls once. Two groups:

* test_ask_<case> needs no PyTorch: a made-up module of that name shows when BLASius is asked to serve it.
* the others need PyTorch and run with the interpreter of an environment that has it.

Fixtures, by name: `count_a` and `count_b`, two builds of torch_counting.c.
"""

from __future__ import annotations

import ctypes
import importlib.util
import json
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

import blasius

HERE = Path(__file__).resolve().parent
LP64 = blasius.dense_lp64


# ---- helpers ----------------------------------------------------------------

def is_loaded() -> bool:
    """Whether the library with PyTorch's names is in this process."""
    return "libblasius_torch.so" in Path("/proc/self/maps").read_text()


class Counting:
    """One build of torch_counting.c: which routines the Slot has been asked for."""

    def __init__(self, path: str) -> None:
        self.path = path
        self._lib = ctypes.CDLL(path)
        self._lib.counted_name.restype = ctypes.c_char_p
        self._lib.counted_get.restype = ctypes.c_ulong
        self._names = [self._lib.counted_name(i).decode() for i in range(self._lib.counted_size())]

    def activate(self) -> None:
        assert blasius.set_provider(LP64, blasius.provider_spec(path=self.path, prefix="cnt_")) in (
            blasius.status.ok, blasius.status.swapped_with_bypass)

    def take(self) -> dict[str, int]:
        """The calls since the last take()."""
        calls = {name: self._lib.counted_get(i) for i, name in enumerate(self._names)}
        self._lib.counted_reset()
        return {name: n for name, n in calls.items() if n}


@pytest.fixture
def served(fx) -> tuple[Counting, Counting]:
    """PyTorch through BLASius, as a program asks for it, on the first of two providers."""
    import blasius.dropin  # noqa: F401

    a, b = Counting(fx["count_a"]), Counting(fx["count_b"])
    a.activate()
    import torch  # noqa: F401

    assert is_loaded()
    a.take()
    return a, b


def positive(n: int, seed: int = 0):
    import torch

    m = torch.randn(n, n, dtype=torch.float64, generator=torch.Generator().manual_seed(seed))
    return m @ m.mT + n * torch.eye(n, dtype=torch.float64)


def residual(s, factor) -> float:
    return float((factor @ factor.mT - s).norm() / s.norm())


def python(code: str, *args: str, **env: str) -> str:
    """The output of `code` in a process of its own, with this one's environment and `env`."""
    p = subprocess.run([sys.executable, "-B", "-c", code, *args], env={**os.environ, **env},
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=600)
    assert p.returncode == 0, f"exit {p.returncode}\n{p.stdout}\n{p.stderr}"
    return p.stdout


# ---- who asks: no PyTorch needed --------------------------------------------

ASK = """
import sys
sys.path.insert(0, sys.argv[1])
import blasius
import blasius.dropin
{0}
import torch
print("libblasius_torch.so" in open("/proc/self/maps").read(), blasius.get_slot_info(blasius.dense_lp64).active)
"""


def ask(tmp_path: Path, statement: str = "", **env: str) -> bool:
    """Whether a program with this statement and environment has PyTorch served."""
    (tmp_path / "torch.py").write_text("")
    loaded, active = python(ASK.format(statement), str(tmp_path), **env).split()
    assert active == "False", "asking opened a provider"
    return loaded == "True"


def test_ask_nobody(tmp_path) -> None:
    assert not ask(tmp_path)


def test_ask_environment(tmp_path) -> None:
    for variable in ("BLASIUS_DENSE_LP64_PROVIDER", "BLASIUS_DENSE_PROVIDER", "BLASIUS_DENSE_ALL_PROVIDER"):
        assert ask(tmp_path, **{variable: "shipped-baseline"}), variable
    # The other width, and settings that name no provider.
    for other in ({"BLASIUS_DENSE_ILP64_PROVIDER": "shipped-baseline"}, {"BLASIUS_THREADS": "2"},
                  {"BLASIUS_DENSE_LP64_PROVIDER": ""}):
        assert not ask(tmp_path, **other), other


def test_ask_file(tmp_path) -> None:
    config = tmp_path / "blasius.toml"
    config.write_text('dense.lp64.provider = "shipped-baseline"\n')
    assert ask(tmp_path, BLASIUS_CONFIG=str(config))
    config.write_text('dense.ilp64.provider = "shipped-baseline"\nthreads = 2\n')
    assert not ask(tmp_path, BLASIUS_CONFIG=str(config))


def test_ask_program(tmp_path) -> None:
    name = "blasius.{}(blasius.{}, name='shipped-baseline')"
    assert ask(tmp_path, name.format("set_provider", "dense_lp64"))
    assert ask(tmp_path, name.format("set_provider", "dense_all"))
    assert not ask(tmp_path, name.format("set_provider", "dense_ilp64"))
    # What a library prefers is not what the user asked for.
    assert not ask(tmp_path, name.format("default_provider", "dense_lp64"))


def test_ask_configuration_from_code(tmp_path) -> None:
    """A configuration that the program gives counts before `import torch`, which reads it. After that
    it is refused, as after a first BLAS call; the other settings stay open."""
    text = 'dense.lp64.provider = "shipped-baseline"'
    assert ask(tmp_path, f"assert blasius.set_config_text({text!r}) == blasius.status.ok")
    out = python(ASK.format("") + f"print(blasius.set_config_text({text!r}), blasius.set_threads(3))\n"
                 "print(blasius.explain()['threads'].value)", str(tmp_path))
    assert out.split() == ["False", "False", "status.already_resolved", "status.ok", "3"]


def test_ask_late(tmp_path) -> None:
    """After PyTorch, `import blasius.dropin` says that it is too late."""
    (tmp_path / "torch.py").write_text("")
    out = python("import sys; sys.path.insert(0, sys.argv[1]); import torch\n"
                 "try:\n    import blasius.dropin\nexcept RuntimeError as e:\n    print(e)", str(tmp_path))
    assert "imported after torch" in out


def test_ask_says_so(tmp_path) -> None:
    """The reason is in the log, for a user who wonders why PyTorch isn't served."""
    (tmp_path / "torch.py").write_text("")
    out = python("import logging; logging.basicConfig(level='INFO', stream=__import__('sys').stdout)" + ASK.format(""),
                 str(tmp_path))
    assert "PyTorch keeps its own BLAS and LAPACK: no provider is named for dense.lp64" in out


def test_ask_too_late_for_names(tmp_path) -> None:
    """A library that put dgemm_ in the global scope first gets PyTorch's calls. The log says so."""
    (tmp_path / "torch.py").write_text("")
    first = Path(blasius.get_lib_dir()) / "blasius" / "dropin" / "libblas.so.3"
    code = "import logging; logging.basicConfig(stream=__import__('sys').stdout)" + ASK
    load = f"import ctypes, os; ctypes.CDLL({str(first)!r}, mode=os.RTLD_NOW | os.RTLD_GLOBAL)"
    assert "import torch before NumPy and SciPy" in python(code.format(load), str(tmp_path))
    assert "import torch before" not in python(code.format(""), str(tmp_path))


# ---- the list of names ------------------------------------------------------

# What PyTorch keeps to itself although BLASius has the name.
KEPT = {
    # oneMKL returns the result through a hidden first argument, and BLASius in registers, as gfortran
    # does. PyTorch reads the first way: through BLASius it would get 0, with no error.
    "cdotc_", "cdotu_", "zdotc_", "zdotu_",
    "xerbla_",  # oneMKL's own error reports
}
# CBLAS names of oneMKL that BLASius doesn't have.
ONEMKL_ONLY = {"cblas_sgemm_batch", "cblas_dgemm_batch", "cblas_cgemm_batch", "cblas_zgemm_batch",
               "cblas_sgemm_pack", "cblas_sgemm_pack_get_size", "cblas_sgemm_compute",
               "cblas_gemm_bf16bf16f32", "cblas_gemm_f16f16f32", "cblas_xerbla"}


def symbols(tool: str, *args: str) -> list[list[str]]:
    out = subprocess.run([tool, *args], stdout=subprocess.PIPE, text=True, check=True).stdout
    return [line.split() for line in out.splitlines()]


def test_names() -> None:
    """names.txt has the routines that the installed PyTorch calls, no more and no fewer."""
    import _blasius_torch

    listed = {fields[-1] for fields in symbols("nm", "-D", "--defined-only", _blasius_torch._LIBRARY)}
    assert "blasius_dropin_library" in listed
    listed.remove("blasius_dropin_library")
    ours = {fields[-1].removeprefix("blasius_")
            for fields in symbols("nm", "-D", "--defined-only", blasius.get_library()) if fields[-1].startswith("blasius_")}
    assert listed <= ours

    libraries = Path(importlib.util.find_spec("torch").submodule_search_locations[0]) / "lib"
    called = set()
    for library in sorted(libraries.glob("libtorch*.so")):
        for fields in symbols("readelf", "-rW", str(library)):
            if len(fields) > 4 and fields[2].startswith(("R_X86_64_JUMP_SLO", "R_X86_64_GLOB_DAT")):
                called.add(fields[4].partition("@")[0])
    assert "dgemm_" in called, "this PyTorch doesn't call its BLAS through the loader: blasius-torch can't serve it"
    new = (called & ours) - listed - KEPT
    assert not new, f"PyTorch calls routines that names.txt lacks. Add them, or say in KEPT why not: {sorted(new)}"
    gone = listed - called
    assert not gone, f"names.txt has routines that this PyTorch doesn't call: {sorted(gone)}"
    unknown = {name for name in called if name.startswith("cblas_") or re.fullmatch(r"[sdcz][a-z0-9]{2,8}_", name)}
    unknown -= ours | ONEMKL_ONLY
    assert not unknown, f"PyTorch calls BLAS or LAPACK routines that BLASius doesn't have: {sorted(unknown)}"


# ---- PyTorch, nobody asking -------------------------------------------------

RESULTS = """
import sys
{0}
import torch
torch.set_num_threads(4)
torch.manual_seed(0)
a = torch.randn(200, 200, dtype=torch.float64)
s = a @ a.mT + 200 * torch.eye(200, dtype=torch.float64)
q = torch.randn(2, 4, 100, 16)
z = torch.randn(50, dtype=torch.complex128)
L = torch.linalg
import hashlib
for r in (a @ a, a @ a[0], L.cholesky(s), L.solve(s, a), L.svdvals(a), L.eigh(s)[0], torch.vdot(z, z),
          torch.nn.functional.scaled_dot_product_attention(q, q, q)):
    print(hashlib.sha256(r.numpy().tobytes()).hexdigest())
"""


def test_default() -> None:
    """With no provider named, PyTorch is as without BLASius, and NumPy and SciPy are served."""
    import blasius.dropin
    import torch

    s = positive(200)
    assert residual(s, torch.linalg.cholesky(s)) < 1e-14
    torch.linalg.svd(s)
    assert not is_loaded()
    assert not blasius.get_slot_info(LP64).active, "PyTorch called BLASius"

    import numpy as np
    import scipy.linalg

    m = s.numpy()
    np.testing.assert_allclose(np.linalg.solve(m, m), np.eye(200), atol=1e-12)
    np.testing.assert_allclose(scipy.linalg.solve(m, m), np.eye(200), atol=1e-12)
    for slot in (LP64, blasius.dense_ilp64):
        assert "libblasius_openblas" in blasius.get_slot_info(slot).library_path
        assert blasius.scan_bypasses(slot) == []

    alone = python(RESULTS.format(""))
    assert alone == python(RESULTS.format("import blasius.dropin")), "PyTorch's results changed"


# ---- PyTorch, served --------------------------------------------------------

def check_routes(served, dtypes: str, sizes: tuple[int, ...], transform=None, skip=(), unserved=()) -> int:
    """Every operation right, twice, and calling BLASius if it can. Returns how many were checked."""
    import torch
    import torch_routes

    count, wrong = 0, []
    for dtype in (getattr(torch, name) for name in dtypes.split()):
        for n in sizes:
            for name, route in torch_routes.routes(dtype, n).items():
                if (name, dtype) in skip or name in skip:
                    continue
                call = transform(route) if transform else route.call
                errors = [route.error(route.run(call))]
                served[0].take()
                errors.append(route.error(route.run(call)))
                calls = served[0].take()
                if not max(errors) < torch_routes.tolerance(dtype):
                    wrong.append(f"{name} {dtype} {n}: error {max(errors):.1e}")
                if bool(calls) != (torch_routes.is_served(name, dtype) and name not in unserved):
                    wrong.append(f"{name} {dtype} {n}: calls {calls or 'nothing'}")
                count += 1
    assert not wrong, "\n".join(wrong)
    return count


def test_eager(served) -> None:
    assert check_routes(served, "float32 float64 complex64 complex128", (8, 300)) == 356


def test_complex_dot(served) -> None:
    """The complex dot products are right, and so not through BLASius."""
    import numpy as np
    import torch

    for dtype, tolerance in ((torch.complex64, 1e-4), (torch.complex128, 1e-12)):
        for n in (1, 4, 100, 5000):
            x, y = torch.randn(n, dtype=dtype), torch.randn(n, dtype=dtype)
            for call, answer in ((torch.dot, np.dot), (torch.vdot, np.vdot), (torch.matmul, np.dot)):
                expected = answer(x.numpy(), y.numpy())
                assert abs(call(x, y).item() - expected) <= tolerance * n**0.5, (dtype, n, call)
    assert served[0].take() == {}


# What each version can't do with an operation, with or without BLASius.
SPARSE = ("sparse_csr @ dense", "sparse_csr @ vector", "sparse_csr @ sparse_csr", "sparse_coo @ dense")


def version() -> tuple[int, int]:
    import torch

    return tuple(int(x) for x in torch.__version__.split(".")[:2])


def test_compile(served) -> None:
    """torch.compile. Its own loops replace mv and dot."""
    import torch
    from torch._dynamo.utils import counters

    skip = {*SPARSE, "vmap(mm)", "vmap(cholesky)", "lstsq", "lstsq_gelsd"}  # these stay eager
    skip |= {("grad(cholesky)", torch.complex128)}  # 2.4.1 and 2.9.1 refuse it
    skip |= {("vdot", torch.complex128)}  # 2.4.1 refuses it
    skip |= {"eig"} if version() == (2, 9) else set()  # 2.9.1 refuses it
    skip |= {("pinv", torch.complex128)}  # wrong in 2.16.0, without BLASius too

    def compiled(route):
        torch._dynamo.reset()  # it gives up on a function after 8 compilations, and this is one function
        return torch.compile(lambda *args: route.call(*args))  # torch.dot itself would not be compiled

    count = check_routes(served, "float32 float64 complex128", (32,), compiled, skip, unserved=("mv", "dot", "vdot"))
    assert count > 100 and counters["stats"]["unique_graphs"] >= count


def test_export(served) -> None:
    """torch.export, saved and loaded."""
    import io

    import torch

    def exported(route):
        class Module(torch.nn.Module):
            def forward(self, *args):
                return route.call(*args)

        file = io.BytesIO()
        torch.export.save(torch.export.export(Module(), route.args), file)
        file.seek(0)
        return torch.export.load(file).module()

    skip = {*SPARSE, "vmap(mm)", "vmap(cholesky)", "lstsq", "lstsq_gelsd"}
    skip |= {("mm_transposed", torch.complex128)} if version() == (2, 4) else set()  # it can't export mH
    assert check_routes(served, "float32 float64 complex128", (32,), exported, skip) > 100


WRITE_PACKAGE = """
import sys, torch
class Module(torch.nn.Module):
    def forward(self, x):
        a = torch.nn.functional.linear(x, x)
        return torch.linalg.solve(a + 500 * torch.eye(128), x), a
torch.manual_seed(0)
x = torch.randn(128, 128)
torch._inductor.aoti_compile_and_package(torch.export.export(Module(), (x,)), package_path=sys.argv[1] + "/m.pt2")
torch.save([x, *Module()(x)], sys.argv[1] + "/answer.pt")
assert "blasius" not in sys.modules
"""


def test_package(served, tmp_path) -> None:
    """An AOTInductor package that was built without BLASius."""
    import torch

    python(WRITE_PACKAGE, str(tmp_path))
    x, *answers = torch.load(tmp_path / "answer.pt")
    module = torch._inductor.aoti_load_package(str(tmp_path / "m.pt2"))
    for provider in served:
        provider.activate()
        for result, answer in zip(module(x), answers, strict=True):
            assert float((result - answer).norm() / answer.norm()) < 1e-5
        assert set(provider.take()) == {"sgemm_", "sgetrf_", "sgetrs_"}
    assert served[0].take() == {}


def test_swap(served) -> None:
    """A Swap reaches eager and compiled calls, and nothing is compiled again."""
    import torch
    from torch._dynamo.utils import counters

    s = positive(60)
    compiled = torch.compile(lambda s: torch.relu(torch.linalg.cholesky(s) @ s))
    first = compiled(s)
    graphs = counters["stats"]["unique_graphs"]
    assert graphs == 1
    a, b = served
    for new, old in ((b, a), (a, b)):
        new.activate()
        a.take(), b.take()
        torch.testing.assert_close(compiled(s), first)
        torch.linalg.cholesky(s)
        assert new.take() == {"dpotrf_": 2, "dgemm_": 1}
        assert old.take() == {}
    assert counters["stats"]["unique_graphs"] == graphs


def test_threads(served) -> None:
    """Three Python threads, eager and compiled, while the provider changes."""
    import torch

    matrices = [positive(200 + i, i) for i in range(3)]
    compiled = torch.compile(torch.linalg.cholesky)
    for s in matrices:
        compiled(s)
    for provider in served:
        provider.take()
    stop = threading.Event()
    done, worst, errors = [0] * 3, [0.0] * 3, []

    def work(i: int) -> None:
        try:
            while not stop.is_set():
                factor = (compiled if i else torch.linalg.cholesky)(matrices[i])
                worst[i] = max(worst[i], residual(matrices[i], factor))
                done[i] += 1
        except Exception as e:  # noqa: BLE001 (reported below)
            errors.append(repr(e))

    threads = [threading.Thread(target=work, args=(i,)) for i in range(3)]
    for t in threads:
        t.start()
    end = time.monotonic() + 5
    while time.monotonic() < end:
        for provider in reversed(served):
            provider.activate()
            time.sleep(0.002)
    stop.set()
    for t in threads:
        t.join()
    assert not errors, errors
    assert min(done) > 0 and max(worst) < 1e-14, (done, worst)
    assert sum(p.take().get("dpotrf_", 0) for p in served) == sum(done)


LOADER = """
import blasius
import blasius.dropin
import json, os, sys
import torch

def work(i):
    m = torch.randn(80, 80, dtype=torch.float64)
    s = m @ m.mT + 80 * torch.eye(80, dtype=torch.float64)
    f = torch.linalg.cholesky(s)
    return [os.getpid(), float((f @ f.mT - s).norm() / s.norm()),
            "libblasius_torch.so" in open("/proc/self/maps").read(),
            blasius.get_slot_info(blasius.dense_lp64).library_path]

class Data(torch.utils.data.Dataset):
    def __len__(self):
        return 8
    def __getitem__(self, i):
        return work(i)

if __name__ == "__main__":
    work(0)  # the parent's threads exist before the workers do
    for method in sys.argv[1:]:
        loader = torch.utils.data.DataLoader(Data(), num_workers=2, batch_size=None, timeout=60, multiprocessing_context=method)
        for item in loader:
            assert item[0] != os.getpid()
            print(json.dumps([method, *item]))
"""


def test_loader(tmp_path, fx) -> None:
    """DataLoader workers of each kind are served like their parent, and end."""
    script = tmp_path / "loader.py"
    script.write_text(LOADER)
    methods = ("fork", "spawn", "forkserver")
    provider = fx["count_a"]
    p = subprocess.run([sys.executable, "-B", str(script), *methods], stdout=subprocess.PIPE, text=True, timeout=300,
                       env={**os.environ, "BLASIUS_DENSE_LP64_PROVIDER": f"{provider},prefix=cnt_"})
    assert p.returncode == 0
    items = [json.loads(line) for line in p.stdout.splitlines()]
    assert [item[0] for item in items] == [m for m in methods for _ in range(8)]
    for method, _, error, loaded, library in items:
        assert error < 1e-14 and loaded and library == provider, (method, error, loaded, library)


def test_launcher(tmp_path, fx) -> None:
    """`python -m blasius run` serves an unchanged program."""
    script = tmp_path / "app.py"
    script.write_text("import torch, sys\nassert 'blasius' in sys.modules\n"
                      "print(float(torch.linalg.det(2 * torch.eye(3, dtype=torch.float64))))\n"
                      "import blasius\nprint(blasius.get_slot_info(blasius.dense_lp64).library_path)\n")
    p = subprocess.run([sys.executable, "-B", "-m", "blasius", "run", str(script)], stdout=subprocess.PIPE, text=True,
                       timeout=300, env={**os.environ, "BLASIUS_DENSE_LP64_PROVIDER": f"{fx['count_a']},prefix=cnt_"})
    assert p.returncode == 0
    assert p.stdout.split() == ["8.0", fx["count_a"]]
