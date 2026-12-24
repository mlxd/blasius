# SPDX-License-Identifier: Apache-2.0
"""Sparse products, sums and BSR of libblasius beside SciPy's, on random matrices.

The library is called through its C API with ctypes, on the provider that the
configuration names: BLASIUS_SPARSE_LP64_PROVIDER and BLASIUS_SPARSE_ILP64_PROVIDER
with a vendor library's path check that library, and --provider then says which
name must have served the products of CSR matrices. Without NumPy and SciPy the
tests skip.
"""

import ctypes as ct
import itertools

import pytest

np = pytest.importorskip("numpy", reason="BLASIUS_SKIP: no NumPy")
sp = pytest.importorskip("scipy.sparse", reason="BLASIUS_SKIP: no SciPy")

OK = 0
OPS = {"N": 0, "T": 1, "H": 2}
ROW_MAJOR, COL_MAJOR = 101, 102
FORMATS = {"csr": 0, "csc": 1, "coo": 2, "bsr": 3}
DTYPES = {np.float32: 1, np.float64: 2, np.complex64: 3, np.complex128: 4}
WIDTHS = {np.int32: 0, np.int64: 1}
BLOCK = (2, 3)


class Desc(ct.Structure):
    """blasius_sparse_desc, with a 64-bit blasius_int64."""

    _fields_ = [
        *((name, ct.c_int) for name in ("format", "dtype", "offset_width", "index_width", "index_base", "kind", "fill", "diag")),
        *((name, ct.c_int) for name in ("block_rows", "block_cols", "block_layout")),
        *((name, ct.c_int64) for name in ("rows", "cols", "nnz")),
        *((name, ct.c_void_p) for name in ("offsets", "indices", "values")),
    ]


def address(array):
    """A void pointer to the array's data, which keeps the array alive."""
    return array.ctypes.data_as(ct.c_void_p)


@pytest.fixture(scope="module")
def lib(request):
    library = ct.CDLL(str(request.config.getoption("--library")))
    library.blasius_sparse_matrix_last_provider_name.restype = ct.c_char_p
    return library


@pytest.fixture(scope="module")
def provider(request):
    return request.config.getoption("--provider")


class Matrix:
    """A libblasius matrix over the arrays of a SciPy one, whose index type is made `index`."""

    def __init__(self, lib, a, index, layout=ROW_MAJOR):
        self.lib, self.dtype, self.index, self.handle = lib, a.dtype.type, index, ct.c_void_p()
        d = Desc(format=FORMATS[a.format], dtype=DTYPES[self.dtype], offset_width=WIDTHS[index], index_width=WIDTHS[index])
        d.rows, d.cols = a.shape
        offsets, indices, values = (a.row, a.col, a.data) if a.format == "coo" else (a.indptr, a.indices, a.data)
        if a.format == "bsr":
            d.block_rows, d.block_cols = a.blocksize
            d.block_layout = layout
            if layout == COL_MAJOR:
                values = values.transpose(0, 2, 1)
        self.arrays = [np.ascontiguousarray(offsets, index), np.ascontiguousarray(indices, index), np.ascontiguousarray(values)]
        d.nnz = len(indices)
        d.offsets, d.indices, d.values = map(address, self.arrays)
        assert lib.blasius_sparse_create(ct.byref(self.handle), ct.byref(d)) == OK

    def __del__(self):
        self.lib.blasius_sparse_destroy(self.handle)


def filled(like, plan_call, lines, shape, block=None, layout=ROW_MAJOR):
    """Run `plan_call(plan, nnz)`, fill the plan, and return the result as a SciPy matrix, in order or not."""
    plan, nnz = ct.c_void_p(), ct.c_int64()
    assert plan_call(ct.byref(plan), ct.byref(nnz)) == OK
    n = nnz.value
    offsets = np.empty(lines + 1, like.index)
    indices = np.empty(n, like.index)
    values = np.empty((n, *(block or ())), like.dtype)
    if block and layout == COL_MAJOR:
        values = np.empty((n, block[1], block[0]), like.dtype)
    assert like.lib.blasius_sparse_plan_fill(plan, address(offsets), address(indices), address(values)) == OK
    assert like.lib.blasius_sparse_plan_destroy(plan) == OK
    in_line = np.repeat(np.arange(lines), np.diff(offsets))
    assert np.all((np.diff(in_line) > 0) | (np.diff(indices) > 0)), "the columns of a row are not in ascending order"
    if block:
        return sp.bsr_array((values.transpose(0, 2, 1) if layout == COL_MAJOR else values, indices, offsets), shape=shape)
    return sp.csr_array((values, indices, offsets), shape=shape)


def random_matrix(rng, shape, dtype, fmt, density=0.03):
    """A random matrix with empty rows, in @p fmt; its entries come in SciPy's order, reversed for CSR and CSC."""
    a = sp.random_array(shape, density=density, rng=rng, format="coo", dtype=np.float64)
    values = rng.uniform(-1, 1, a.nnz)
    if np.issubdtype(dtype, np.complexfloating):
        values = values + 1j * rng.uniform(-1, 1, a.nnz)
    a = sp.coo_array((values.astype(dtype), (a.row, a.col)), shape=shape)
    if fmt == "bsr":
        return a.tobsr(BLOCK)
    a = a.asformat(fmt)
    if fmt != "coo":
        for line in range(len(a.indptr) - 1):
            part = slice(a.indptr[line], a.indptr[line + 1])
            a.indices[part], a.data[part] = a.indices[part][::-1].copy(), a.data[part][::-1].copy()
        a.has_sorted_indices = False
    return a


def applied(op, a):
    return a if op == "N" else a.T if op == "T" else a.conj().T


def structure(a):
    """The places of a's entries, zeros in BSR blocks included, as a CSR matrix of ones."""
    ones = a.copy()
    ones.data = np.ones_like(a.data, dtype=np.float64)
    return ones.tocsr()


def same(got, want, places):
    """`got` has an entry in exactly `places`, and the values of `want`."""
    places = places.tocsr()
    places.sort_indices()
    np.testing.assert_array_equal(got.indptr, places.indptr)
    np.testing.assert_array_equal(got.indices, places.indices)
    difference = got.toarray() - want.toarray()
    assert np.abs(difference).max(initial=0) <= 200 * np.finfo(got.dtype).eps * max(1, np.abs(want.toarray()).max(initial=0))


CASES = pytest.mark.parametrize("index", WIDTHS, ids=lambda t: t.__name__)
TYPES = pytest.mark.parametrize("dtype", DTYPES, ids=lambda t: t.__name__)
PAIRS = pytest.mark.parametrize("formats", list(itertools.product(FORMATS, FORMATS)), ids="-".join)


@CASES
@TYPES
@PAIRS
def test_product(lib, provider, formats, dtype, index):
    rng = np.random.default_rng(12)
    for op_a, op_b in itertools.product(OPS, OPS):
        rows, inner, cols = 120, 90, 150
        a = random_matrix(rng, (rows, inner) if op_a == "N" else (inner, rows), dtype, formats[0])
        b = random_matrix(rng, (inner, cols) if op_b == "N" else (cols, inner), dtype, formats[1])
        left, right = Matrix(lib, a, index), Matrix(lib, b, index)
        got = filled(
            left,
            lambda plan, nnz: lib.blasius_sparse_spgemm_plan(plan, OPS[op_a], left.handle, OPS[op_b], right.handle, nnz),
            rows,
            (rows, cols),
        )
        if formats == ("csr", "csr") and index is np.int32 and provider:
            assert lib.blasius_sparse_matrix_last_provider_name(left.handle).decode() == provider
        same(got, applied(op_a, a) @ applied(op_b, b), structure(applied(op_a, a)) @ structure(applied(op_b, b)))


@CASES
@TYPES
@PAIRS
def test_sum(lib, formats, dtype, index):
    rng = np.random.default_rng(13)
    add, scalar = {
        np.float32: (lib.blasius_sparse_add_plan_s, ct.c_float),
        np.float64: (lib.blasius_sparse_add_plan_d, ct.c_double),
        np.complex64: (lib.blasius_sparse_add_plan_c, None),
        np.complex128: (lib.blasius_sparse_add_plan_z, None),
    }[dtype]
    shape = (120, 90)
    for op in OPS:
        a = random_matrix(rng, shape if op == "N" else shape[::-1], dtype, formats[0])
        b = random_matrix(rng, shape, dtype, formats[1])
        left, right = Matrix(lib, a, index), Matrix(lib, b, index)
        value = dtype(-1.5 + 0.5j if scalar is None else -1.5)
        alpha = scalar(value) if scalar else address(np.array([value]))
        got = filled(left, lambda plan, nnz: add(plan, OPS[op], alpha, left.handle, right.handle, nnz), shape[0], shape)
        same(got, value * applied(op, a) + b, structure(applied(op, a)) + structure(b))


@CASES
@TYPES
@pytest.mark.parametrize("layout", (ROW_MAJOR, COL_MAJOR), ids=("by_rows", "by_columns"))
@pytest.mark.parametrize("block", ((2, 3), (3, 3), (1, 5)), ids=lambda b: f"{b[0]}x{b[1]}")
def test_blocks(lib, block, layout, dtype, index):
    """To BSR as SciPy's tobsr() makes it, and from there back and into a product with a vector."""
    rng = np.random.default_rng(14)
    a = random_matrix(rng, (120, 90), dtype, "csr")
    csr = Matrix(lib, a, index)
    got = filled(
        csr,
        lambda plan, nnz: lib.blasius_sparse_convert_bsr_plan(plan, OPS["N"], csr.handle, *block, layout, nnz),
        120 // block[0],
        a.shape,
        block,
        layout,
    )
    want = a.tobsr(block)
    want.sort_indices()
    np.testing.assert_array_equal(got.indptr, want.indptr)
    np.testing.assert_array_equal(got.indices, want.indices)
    np.testing.assert_array_equal(got.data, want.data)

    bsr = Matrix(lib, want, index, layout)
    back = filled(
        bsr, lambda plan, nnz: lib.blasius_sparse_convert_plan(plan, OPS["N"], bsr.handle, FORMATS["csr"], nnz), 120, a.shape
    )
    same(back, want, structure(want))

    spmv = getattr(lib, "blasius_sparse_spmv_" + "sdcz"[DTYPES[dtype] - 1])
    x = random_matrix(rng, (120, 1), dtype, "coo", 1.0).toarray().ravel()
    y = np.empty(90, dtype)
    if np.issubdtype(dtype, np.complexfloating):
        one, zero = address(np.array([1], dtype)), address(np.array([0], dtype))
    else:
        one, zero = (ct.c_float if dtype is np.float32 else ct.c_double)(1), (ct.c_float if dtype is np.float32 else ct.c_double)(0)
    assert spmv(OPS["H"], one, bsr.handle, address(x), zero, address(y)) == OK
    np.testing.assert_allclose(y, want.conj().T @ x, rtol=0, atol=1000 * np.finfo(dtype).eps)


def test_larger_product(lib):
    """A product with a few hundred thousand entries, in the size range where a vendor library uses threads."""
    rng = np.random.default_rng(15)
    a = random_matrix(rng, (3000, 4000), np.float64, "csr", 0.004)
    b = random_matrix(rng, (4000, 3000), np.float64, "csc", 0.004)
    left, right = Matrix(lib, a, np.int32), Matrix(lib, b, np.int32)
    got = filled(
        left, lambda plan, nnz: lib.blasius_sparse_spgemm_plan(plan, 0, left.handle, 0, right.handle, nnz), 3000, (3000, 3000)
    )
    same(got, a @ b, structure(a) @ structure(b))
