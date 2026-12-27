# SPDX-License-Identifier: Apache-2.0
"""examples/demos: fastest_per_step, with one provider and with two."""

import math
import re
from operator import mul

import pytest
from page import check_page
from programs import ROOT, run

STEPS = ("gram", "factor", "solve", "sample", "qr", "project", "svd")
SIZE = 40


def dot(a, b) -> float:
    return math.fsum(map(mul, a, b))


def eigen(a: list[list[float]]) -> list[tuple[float, list[float]]]:
    """Eigenvalues, the largest first, and eigenvectors of a symmetric matrix: Jacobi's rotations."""
    n = len(a)
    a = [row[:] for row in a]
    v = [[float(i == j) for j in range(n)] for i in range(n)]  # row i becomes eigenvector i
    while max(abs(a[i][j]) for i in range(n) for j in range(i)) > 1e-14:
        for p in range(n):
            for q in range(p + 1, n):
                angle = 0.5 * math.atan2(2 * a[p][q], a[q][q] - a[p][p])
                c, s = math.cos(angle), math.sin(angle)
                for row in a:
                    row[p], row[q] = c * row[p] - s * row[q], s * row[p] + c * row[q]
                for rows in (a, v):
                    rows[p], rows[q] = ([c * x - s * y for x, y in zip(rows[p], rows[q])],
                                        [s * x + c * y for x, y in zip(rows[p], rows[q])])
    return sorted(((a[i][i], v[i]) for i in range(n)), reverse=True)


def patterns(n: int = SIZE) -> list[tuple[float, int]]:
    """Score and strongest sample of the five strongest patterns: the same job in plain Python, no BLAS."""
    m, k, state = 2 * n, n // 2, 1

    def noise() -> float:
        nonlocal state
        state = state * 48271 % 2147483647
        return 2 * state / 2147483647 - 1

    samples = [[0.3 * noise() + sum(math.cos(h * i) * math.cos(h * j) / h for h in (1, 2, 3)) for i in range(n)]
               for j in range(m)]
    probe = [[noise() for _ in range(n)] for _ in range(k)]
    things = list(zip(*samples))
    lower: list[list[float]] = []
    for i in range(n):
        row: list[float] = []
        for j in range(i):
            row.append((dot(things[i], things[j]) - dot(row, lower[j])) / lower[j][j])
        row.append(math.sqrt(dot(things[i], things[i]) + n - dot(row, row)))
        lower.append(row)
    white = []
    for x in samples:
        z: list[float] = []
        for row, value in zip(lower, x):
            z.append((value - dot(z, row)) / row[-1])
        white.append(z)

    basis: list[list[float]] = []
    for column in probe:
        mix = [dot(w, column) for w in white]
        q = [dot(row, mix) for row in zip(*white)]
        for b in basis * 2:  # Gram-Schmidt, twice for its rounding errors
            along = dot(q, b)
            q = [x - along * y for x, y in zip(q, b)]
        length = math.sqrt(dot(q, q))
        basis.append([x / length for x in q])
    small = [[dot(b, w) for w in white] for b in basis]

    # The squares of the singular values of `small` are the eigenvalues of small small^T.
    found = []
    for score, u in eigen([[dot(a, b) for b in small] for a in small])[:5]:
        share = [abs(dot(u, column)) for column in zip(*small)]
        found.append((score, share.index(max(share))))
    return found


@pytest.fixture(scope="module")
def reference() -> list[tuple[float, int]]:
    return patterns()


def printed(text: str) -> list[tuple[float, int]]:
    rows = re.findall(r"^ +(\d)  (\d\.\d{8})  sample (\d+)$", text, re.M)
    assert [r[0] for r in rows] == list("12345"), text
    return [(float(score), int(at)) for _, score, at in rows]


def check(text: str, reference) -> None:
    got = printed(text)
    assert [at for _, at in got] == [at for _, at in reference], text
    assert [score for score, _ in got] == pytest.approx([score for score, _ in reference], rel=0, abs=2e-8), text


@pytest.fixture(scope="module")
def program(request, work, prefix, env):
    tree = work / "build-demos"
    run(["cmake", "--fresh", "-S", ROOT / "examples" / "demos", "-B", tree, f"-DCMAKE_PREFIX_PATH={prefix}",
         f"-DCMAKE_C_COMPILER={request.config.getoption('--cc')}", "-DCMAKE_C_FLAGS=-Wall -Wextra -Werror"], env=env)
    run(["cmake", "--build", tree], env=env)
    return tree / "fastest_per_step"


def timings(text: str) -> dict[str, list[str]]:
    """The rows of the table of times, by the name of the step."""
    rows = [line.split() for line in text.splitlines()]
    return {r[0]: r[1:] for r in rows if r and r[0] in (*STEPS, "total")}


def test_one_provider_leaves_nothing_to_choose(program, env, reference):
    out = run([program, SIZE, "shipped-baseline", "/nowhere/libnone.so"], env=env).stdout
    assert "not available: /nowhere/libnone.so (library_not_found)" in out, out
    assert "nothing to choose" in out and "swapped" not in out, out
    rows = timings(out)
    assert set(rows) == {*STEPS, "total"} and all(len(r) == 1 for r in rows.values()), out
    check(out, reference)


def test_two_providers(program, env, second, reference):
    spec, _ = second
    out = run([program, SIZE, "shipped-baseline", spec], env=env).stdout
    assert "[1] shipped-baseline" in out and f"[2] {spec}" in out, out
    rows = timings(out)
    assert set(rows) == {*STEPS, "total"}, out
    columns = [[float(rows[s][c]) for s in STEPS] for c in range(3)]
    for c, column in enumerate(columns):
        assert sum(column) == pytest.approx(float(rows["total"][c]), abs=0.01), out
    # Each step of the swapped run is on the provider that was faster in its own run.
    for i, step in enumerate(STEPS):
        if columns[0][i] != columns[1][i]:  # as printed; the program compares every digit
            assert rows[step][3] == ("[1]" if columns[0][i] < columns[1][i] else "[2]"), out
    ratio = re.search(r"swapped run took (\d+\.\d\d) times as long as \[([12])\]", out)
    single = min(float(rows["total"][0]), float(rows["total"][1]))
    assert ratio and float(ratio[1]) == pytest.approx(float(rows["total"][2]) / single, abs=0.02), out
    check(out, reference)


def test_a_kernel_of_your_own(request, program, env, work, reference):
    """A library with one routine, and the cblas_ddot that BLASius asks for, is a provider: the Shipped baseline has the
    other routines."""
    source, library = work / "kernel.c", work / "libkernel.so"
    source.write_text('''\
#include <stdio.h>
double cblas_ddot(int n, const double* x, int incx, const double* y, int incy) {
    double sum = 0;
    for (int i = 0; i < n; ++i) { sum += x[i * incx] * y[i * incy]; }
    return sum;
}
void cblas_dsyrk(int layout, int uplo, int trans, int n, int k, double alpha, const double* a, int lda, double beta,
                 double* c, int ldc) {
    static int calls = 0;
    if (calls++ == 0) { puts("the kernel ran"); }
    (void)layout, (void)uplo, (void)trans;
    for (int j = 0; j < n; ++j) {
        for (int i = j; i < n; ++i) {
            double sum = 0;
            for (int l = 0; l < k; ++l) { sum += a[i + l * lda] * a[j + l * lda]; }
            c[i + j * ldc] = beta * c[i + j * ldc] + alpha * sum;
        }
    }
}
''')
    run([request.config.getoption("--cc"), "-O2", "-shared", "-fPIC", source, "-o", library], env=env)
    out = run([program, SIZE, "shipped-baseline", library], env=env).stdout
    assert f"[2] {library}" in out and "the kernel ran" in out, out
    check(out, reference)


def test_page(reader, env):
    """The commands of docs/tutorials/library-per-step.md. The times on the page are from one machine, so only the
    names of the steps are compared."""
    out = check_page("library-per-step", reader[0], env, reader[1], times=True)
    assert out.count("nothing to choose") + out.count("fastest single provider") == 2, out


def test_another_size(program, env, second):
    check(run([program, 31, "shipped-baseline", second[0]], env=env).stdout, patterns(31))


def test_the_providers_it_knows(program, env):
    """Without arguments it takes the providers of this machine; the Shipped baseline is always one.
    They all find the three patterns that are hidden in the data, and call the rest noise."""
    out = run([program], env=env).stdout
    assert "[1] shipped-baseline" in out, out
    scores = [score for score, _ in printed(out)]
    assert min(scores[:3]) > 0.9 and max(scores[3:]) < 0.5, out


@pytest.mark.parametrize("args", [["9"], ["-40"], ["10001"], ["many"], ["40x"], [""]])
def test_a_size_that_makes_no_sense(program, env, args):
    assert "usage:" in run([program, *args], status=2, env=env).stderr


def test_no_provider_at_all(program, env):
    assert "There is no provider to run on" in run([program, SIZE, "/nowhere/libnone.so"], status=1, env=env).stderr
