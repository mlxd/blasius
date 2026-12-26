# SPDX-License-Identifier: Apache-2.0
"""PyTorch operations with their right answers, for torch_check.py.

`routes(dtype, n)` gives each operation once: what to call, on what, and how far the result is from
the answer, by NumPy or by the definition of a factorization. Import `blasius.dropin` first.
"""

from __future__ import annotations

from collections.abc import Callable
from typing import NamedTuple

import numpy as np
import torch
import torch.nn.functional as F

L = torch.linalg

# Operations that call no routine BLASius could serve, by the types they hold for ("" is all).
UNSERVED = {
    "bmm": "", "vmap(mm)": "",  # cblas_?gemm_batch, which BLASius doesn't have
    "outer": "",  # PyTorch's own loops
    "mv": "complex", "dot": "complex", "vdot": "complex",  # own loops; oneMKL by its own convention
    "conv2d": "float32",  # oneDNN
    "sparse_csr @ dense": "", "sparse_csr @ vector": "", "sparse_csr @ sparse_csr": "", "sparse_coo @ dense": "",
}


class Route(NamedTuple):
    call: Callable
    args: tuple
    error: Callable  # of the outputs, relative
    grad: bool = False

    def run(self, call: Callable | None = None):
        """The outputs of `call`, or of the operation itself, on the arguments; or their gradients."""
        call = call or self.call
        if not self.grad:
            with torch.no_grad():
                return call(*self.args)
        args = [x.detach().clone().requires_grad_() for x in self.args]
        return torch.autograd.grad(call(*args).real.sum(), args)


def is_served(name: str, dtype: torch.dtype) -> bool:
    return name not in UNSERVED or UNSERVED[name] not in str(dtype)


def tolerance(dtype: torch.dtype) -> float:
    return 2e-3 if dtype in (torch.float32, torch.complex64) else 1e-9


def array(x) -> np.ndarray:
    return x.detach().resolve_conj().resolve_neg().numpy() if isinstance(x, torch.Tensor) else np.asarray(x)


def distance(a, b) -> float:
    a, b = array(a).astype(np.complex128), array(b).astype(np.complex128)
    return float(np.linalg.norm(a - b) / max(np.linalg.norm(b), 1e-300))


def adjoint(x: np.ndarray) -> np.ndarray:
    return np.conj(np.swapaxes(x, -1, -2))


def exponential(a: np.ndarray) -> np.ndarray:
    """The matrix exponential of a matrix of small norm, by its series."""
    total = np.eye(len(a), dtype=np.complex128)
    term = total.copy()
    for k in range(1, 60):
        term = term @ a / k
        total = total + term
    return total


def routes(dtype: torch.dtype, n: int) -> dict[str, Route]:
    generator = torch.Generator().manual_seed(n)

    def random(*shape: int) -> torch.Tensor:
        return torch.randn(*shape, dtype=dtype, generator=generator)

    def near(answer) -> Callable:
        return lambda out: distance(out, answer)

    eye = torch.eye(n, dtype=dtype)
    a, b, v, w = random(n, n), random(n, n), random(n), random(n)
    s = a @ a.mH + n * eye
    s = (s + s.mH) / 2  # positive definite
    a3, b3 = random(6, n, n), random(6, n, n)
    s3 = a3 @ a3.mH + n * eye
    rhs, tall, lower = random(n, 3), random(2 * n, n), torch.tril(a) + n * eye
    rhs2 = torch.cat([rhs, rhs])
    well = eye + a / (10 * n)  # a determinant of ordinary size
    sparse = torch.where(torch.rand(n, n, generator=generator) < 0.2, a, torch.zeros((), dtype=dtype)) + eye
    csr, coo = sparse.to_sparse_csr(), sparse.to_sparse_coo()
    na, nb, nv, nw, ns, na3, nb3, ns3, nrhs, ntall, nlower, nrhs2, nwell, nsparse = map(
        array, (a, b, v, w, s, a3, b3, s3, rhs, tall, lower, rhs2, well, sparse))
    ones = np.ones((n, n))
    factor = L.cholesky(s)

    def reflect(x, c):
        h = torch.geqrf(x)
        return torch.ormqr(h[0], h[1], c)

    r = {
        "mm": Route(lambda a, b: a @ b, (a, b), near(na @ nb)),
        "addmm": Route(lambda a, b, c: torch.addmm(c, a, b, beta=0.5, alpha=2.0), (a, b, s), near(0.5 * ns + 2 * na @ nb)),
        "mm_transposed": Route(lambda a, b: a.mT @ b.mH, (a, b), near(na.T @ adjoint(nb))),
        "bmm": Route(torch.bmm, (a3, b3), near(na3 @ nb3)),
        "mv": Route(lambda a, v: a @ v, (a, v), near(na @ nv)),
        "dot": Route(torch.dot, (v, w), near(np.dot(nv, nw))),
        "vdot": Route(torch.vdot, (v, w), near(np.vdot(nv, nw))),
        "outer": Route(torch.outer, (v, w), near(np.outer(nv, nw))),
        "einsum": Route(lambda a, b, c: torch.einsum("ij,jk,kl->il", a, b, c), (a, b, s), near(na @ nb @ ns)),
        "vmap(mm)": Route(lambda a, b: torch.func.vmap(torch.mm)(a, b), (a3, b3), near(na3 @ nb3)),
        "linear": Route(F.linear, (a, b, v), near(na @ nb.T + nv)),
        "cholesky": Route(L.cholesky, (s,), lambda o: distance(array(o) @ adjoint(array(o)), ns)),
        "cholesky_solve": Route(torch.cholesky_solve, (rhs, factor), near(np.linalg.solve(ns, nrhs))),
        "cholesky_inverse": Route(torch.cholesky_inverse, (factor,), near(np.linalg.inv(ns))),
        "lu": Route(lambda a: tuple(L.lu(a)), (a,), lambda o: distance(array(o[0]) @ array(o[1]) @ array(o[2]), na)),
        "qr": Route(lambda a: tuple(L.qr(a)), (tall,), lambda o: distance(array(o[0]) @ array(o[1]), ntall)),
        "ormqr": Route(reflect, (tall, tall), lambda o: abs(np.linalg.norm(array(o)) / np.linalg.norm(ntall) - 1)),
        "eigh": Route(lambda s: tuple(L.eigh(s)), (s,),
                      lambda o: distance(array(o[1]) * array(o[0]) @ adjoint(array(o[1])), ns)),
        "eigvalsh": Route(L.eigvalsh, (s,), near(np.linalg.eigvalsh(ns))),
        "svd": Route(lambda a: tuple(L.svd(a, full_matrices=False)), (a,),
                     lambda o: distance(array(o[0]) * array(o[1]) @ array(o[2]), na)),
        "svdvals": Route(L.svdvals, (a,), near(np.linalg.svd(na, compute_uv=False))),
        "eig": Route(lambda a: tuple(L.eig(a)), (a,), lambda o: distance(na @ array(o[1]), array(o[1]) * array(o[0]))),
        "solve": Route(L.solve, (s, rhs), near(np.linalg.solve(ns, nrhs))),
        "lstsq": Route(lambda a, b: L.lstsq(a, b).solution, (tall, rhs2),
                       near(np.linalg.lstsq(ntall, nrhs2, rcond=None)[0])),
        "lstsq_gelsd": Route(lambda a, b: L.lstsq(a, b, driver="gelsd").solution, (tall, rhs2),
                             near(np.linalg.lstsq(ntall, nrhs2, rcond=None)[0])),
        "inv": Route(L.inv, (s,), near(np.linalg.inv(ns))),
        "pinv": Route(L.pinv, (tall,), near(np.linalg.pinv(ntall))),
        "slogdet": Route(lambda s: L.slogdet(s)[1], (s,), near(np.linalg.slogdet(ns)[1])),
        "det": Route(L.det, (well,), near(np.linalg.det(nwell))),
        "ldl": Route(lambda s: tuple(L.ldl_factor(s, hermitian=True)), (s,),
                     lambda o: distance(L.ldl_solve(o[0], o[1], rhs, hermitian=True), np.linalg.solve(ns, nrhs))),
        "solve_triangular": Route(lambda t, b: L.solve_triangular(t, b, upper=False), (lower, rhs),
                                  near(np.linalg.solve(nlower, nrhs))),
        "matrix_exp": Route(L.matrix_exp, (a / n,), near(exponential(na / n))),
        "matrix_power": Route(lambda a: L.matrix_power(a, 5), (a / n,), near(np.linalg.matrix_power(na / n, 5))),
        "cholesky_batch": Route(L.cholesky, (s3,), lambda o: distance(array(o) @ adjoint(array(o)), ns3)),
        "vmap(cholesky)": Route(lambda s: torch.func.vmap(L.cholesky)(s), (s3,),
                                lambda o: distance(array(o) @ adjoint(array(o)), ns3)),
        "grad(mm)": Route(lambda a, b: a @ b, (a, b), lambda o: distance(o[0], ones @ adjoint(nb)), True),
        "grad(solve)": Route(L.solve, (s, rhs),
                             lambda o: distance(o[1], np.linalg.solve(adjoint(ns), np.ones((n, 3)))), True),
        "grad(logdet)": Route(lambda s: L.slogdet(s)[1], (s,), lambda o: distance(o[0], adjoint(np.linalg.inv(ns))), True),
        "grad(cholesky)": Route(L.cholesky, (s,), lambda o: 0.0 if np.isfinite(array(o[0])).all() else 1.0, True),
        "sparse_csr @ dense": Route(lambda c, b: c @ b, (csr, b), near(nsparse @ nb)),
        "sparse_csr @ vector": Route(lambda c, v: c @ v, (csr, v), near(nsparse @ nv)),
        "sparse_csr @ sparse_csr": Route(lambda c, d: (c @ d).to_dense(), (csr, csr), near(nsparse @ nsparse)),
        "sparse_coo @ dense": Route(torch.sparse.mm, (coo, b), near(nsparse @ nb)),
    }
    if dtype.is_complex:
        return r

    gaps = ((na[:, None] - nb[None]) ** 2).sum(-1)
    r["cdist"] = Route(lambda a, b: torch.cdist(a, b, compute_mode="use_mm_for_euclid_dist"), (a, b), near(np.sqrt(gaps)))
    image, kernel = random(2, 4, 24, 24), random(8, 4, 3, 3)
    windows = np.lib.stride_tricks.sliding_window_view(array(image), (3, 3), axis=(2, 3))
    r["conv2d"] = Route(F.conv2d, (image, kernel), near(np.einsum("bchwij,ocij->bohw", windows, array(kernel))))
    query, key, value = random(2, 4, n, 16), random(2, 4, n, 16), random(2, 4, n, 16)
    score = array(query) @ np.swapaxes(array(key), -1, -2) / 4.0
    weight = np.exp(score - score.max(-1, keepdims=True))
    r["attention"] = Route(F.scaled_dot_product_attention, (query, key, value),
                           near(weight / weight.sum(-1, keepdims=True) @ array(value)))
    return r
