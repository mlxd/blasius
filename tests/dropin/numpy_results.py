# SPDX-License-Identifier: Apache-2.0
"""NumPy's BLAS and LAPACK users on fixed input, one line per result (check_programs.py).

Results are what the factors multiply back to, or sorted values, since a sign or an order may
differ between two libraries.
"""

import numpy as np

rng = np.random.default_rng(7)
a = rng.standard_normal((120, 120))
b = rng.standard_normal((120, 5))
c = a + 1j * rng.standard_normal((120, 120))
spd = a @ a.T + 120 * np.eye(120)
f32 = a.astype(np.float32)


def show(name, value):
    print(name, " ".join(f"{x:.9e}" for x in np.ravel(np.abs(value))[:12]))


show("matmul", a @ b)
show("syrk", a.T @ a)
show("gemv", c @ b[:, 0])
show("dot", np.dot(a[0], a[1]))
show("vdot", np.vdot(c[0], c[1]))
show("solve", np.linalg.solve(a, b))
show("csolve", np.linalg.solve(c, b))
show("inv", np.linalg.inv(spd))
show("det", np.linalg.slogdet(a)[1])
show("cholesky", np.linalg.cholesky(spd))
show("eigvalsh", np.linalg.eigvalsh(spd))
show("eigh", np.linalg.eigh(spd)[1] * np.linalg.eigh(spd)[0] @ np.linalg.eigh(spd)[1].T)
show("eigvals", np.sort(np.abs(np.linalg.eigvals(a))))
show("svd", np.linalg.svd(c, compute_uv=False))
q, r = np.linalg.qr(a)
show("qr", q @ r)
show("lstsq", np.linalg.lstsq(a[:, :60], b, rcond=None)[0])
print("solve32", " ".join(f"{x:.3f}" for x in np.linalg.solve(spd.astype(np.float32), f32[:, 0])[:12] * 100))
