// SPDX-License-Identifier: Apache-2.0
/**
 * @file program.cpp
 * @brief The `linked` stand-in's "program": what a JIT-compiled program library does with the
 *        kernels, plus the equivalence oracle.
 *
 * It calls the pattern's 44 routines through the kernels library in both
 * LAPACK_ROW_MAJOR and LAPACK_COL_MAJOR, checks each result with
 * provider-independent residuals (common/oracle.hpp), checks that the two
 * layouts agree, and optionally compares invariant quantities with an
 * independent LP64 provider called directly.
 *
 *   int linked_run(const char *compare)  0 when every check passes. `compare`
 *       is the path of the comparison provider (plain cblas_/LAPACKE_ names);
 *       null, empty or absent skips the comparison.
 *   void *linked_bound_symbol(void)      the address the kernels' reference to
 *       blasius_LAPACKE_dgetrf bound to (for dladdr in the coexistence check).
 *
 * Output: one "PASS"/"FAIL" line per routine group and layout, "VALUE" lines
 * with the invariants, "COMPARE" lines, and a final "SUMMARY" line.
 */
#include <cstdio>
#include <dlfcn.h>
#include <functional>
#include <set>
#include <string>
#include <sys/stat.h>
#include <tuple>
#include <type_traits>
#include <vector>

#include "../common/oracle.hpp"
#include "kernels.hpp"

using namespace oracle; // NOLINT(google-build-using-namespace)

namespace {

template <class T>
constexpr char prec() {
    if constexpr (std::is_same_v<T, float>) {
        return 's';
    } else if constexpr (std::is_same_v<T, double>) {
        return 'd';
    } else if constexpr (std::is_same_v<T, consumer::cf>) {
        return 'c';
    } else {
        return 'z';
    }
}

// The table entry for T among the four precisions.
template <class T, class S, class D, class C, class Z>
constexpr auto pick(S s, D d, C c, Z z) {
    if constexpr (std::is_same_v<T, float>) {
        return s;
    } else if constexpr (std::is_same_v<T, double>) {
        return d;
    } else if constexpr (std::is_same_v<T, consumer::cf>) {
        return c;
    } else {
        return z;
    }
}

template <class T>
double tol(int n, double scale) {
    return kResidual * n * eps<T>() * std::max(scale, 1e-300);
}

template <class T>
void add_parts(Invariants& inv, const Mat<T>& a) {
    for (const auto& x : a.v) {
        inv.add(static_cast<double>(std::real(x)));
        inv.add(static_cast<double>(std::imag(x)));
    }
}

struct Result {
    bool ok = true;
    Invariants inv;
};

// ---- the routines ----------------------------------------------------------

template <class T>
Result trsm(const consumer::table& t, int layout) {
    Result r;
    Check c(std::string(1, prec<T>()) + "trsm");
    Rng rng(11);
    const int m = 6;
    const int n = 4;
    for (int cfg = 0; cfg < 2; ++cfg) {
        // cfg 0: Left, Lower, NoTrans. cfg 1: Right, Upper, (Conj)Trans.
        const bool left = cfg == 0;
        const int k = left ? m : n;
        Mat<T> a = random<T>(k, k, rng);
        for (int j = 0; j < k; ++j) {
            for (int i = 0; i < k; ++i) {
                if (cfg == 0 ? j > i : i > j) { a(i, j) = T(0); }
            }
            a(j, j) += T(static_cast<real_t<T>>(k));
        }
        const Mat<T> b = random<T>(m, n, rng);
        T alpha = T(static_cast<real_t<T>>(1.5));
        if constexpr (is_complex_v<T>) { alpha = T(1.5, 0.5); }
        const auto trans = cfg == 0 ? consumer::CblasNoTrans : (is_complex_v<T> ? consumer::CblasConjTrans : consumer::CblasTrans);
        const int lda = ld_for(k, k, layout);
        const int ldb = ld_for(m, n, layout);
        std::vector<T> abuf = pack(a, layout, lda);
        std::vector<T> bbuf = pack(b, layout, ldb);
        const auto order = layout == kRowMajor ? consumer::CblasRowMajor : consumer::CblasColMajor;
        const auto side = left ? consumer::CblasLeft : consumer::CblasRight;
        const auto uplo = cfg == 0 ? consumer::CblasLower : consumer::CblasUpper;
        if constexpr (is_complex_v<T>) {
            pick<T>(t.cblas_strsm, t.cblas_dtrsm, t.cblas_ctrsm, t.cblas_ztrsm)(order, side, uplo, trans, consumer::CblasNonUnit, m, n,
                                                                                &alpha, abuf.data(), lda, bbuf.data(), ldb);
        } else {
            pick<T>(t.cblas_strsm, t.cblas_dtrsm, t.cblas_ctrsm, t.cblas_ztrsm)(order, side, uplo, trans, consumer::CblasNonUnit, m, n,
                                                                                alpha, abuf.data(), lda, bbuf.data(), ldb);
        }
        const Mat<T> x = unpack(bbuf, m, n, layout, ldb);
        const Mat<T> opa = cfg == 0 ? a : (is_complex_v<T> ? adjoint(a) : transpose(a));
        const Mat<T> lhs = left ? mul(opa, x) : mul(x, opa);
        c.bound("op(A)X = alpha B", norm(sub(lhs, scale(b, alpha))), tol<T>(k, norm(a) * norm(x)));
        add_parts(r.inv, x);
    }
    r.ok = c.ok();
    return r;
}

template <class T>
Result getrf(const consumer::table& t, int layout) {
    Result r;
    Check c(std::string(1, prec<T>()) + "getrf");
    Rng rng(21);
    const int m = 7;
    const int n = 5;
    const int k = std::min(m, n);
    const Mat<T> a = random<T>(m, n, rng);
    const int lda = ld_for(m, n, layout);
    std::vector<T> buf = pack(a, layout, lda);
    std::vector<consumer::lapack_int> ipiv(k, -1);
    const int info =
        pick<T>(t.LAPACKE_sgetrf, t.LAPACKE_dgetrf, t.LAPACKE_cgetrf, t.LAPACKE_zgetrf)(layout, m, n, buf.data(), lda, ipiv.data());
    c.expect("info == 0", info == 0);
    const Mat<T> lu = unpack(buf, m, n, layout, lda);
    Mat<T> l(m, k);
    Mat<T> u(k, n);
    for (int i = 0; i < m; ++i) {
        for (int j = 0; j < k; ++j) {
            l(i, j) = i == j ? T(1) : (i > j ? lu(i, j) : T(0));
        }
    }
    for (int i = 0; i < k; ++i) {
        for (int j = i; j < n; ++j) {
            u(i, j) = lu(i, j);
        }
    }
    Mat<T> plu = mul(l, u);
    for (int i = k - 1; i >= 0; --i) {
        const int p = ipiv[i] - 1;
        c.expect("ipiv in range", p >= i && p < m);
        if (p != i && p >= 0 && p < m) {
            for (int j = 0; j < n; ++j) {
                std::swap(plu(i, j), plu(p, j));
            }
        }
    }
    c.bound("P L U = A", norm(sub(plu, a)), tol<T>(n, norm(a)));
    add_parts(r.inv, lu);
    for (const int p : ipiv) {
        r.inv.add(p);
    }
    r.ok = c.ok();
    return r;
}

template <class T>
Result geqrf_orgqr(const consumer::table& t, int layout) {
    Result r;
    Check c(std::string(1, prec<T>()) + "geqrf+" + prec<T>() + (is_complex_v<T> ? "ungqr" : "orgqr"));
    Rng rng(31);
    const int m = 7;
    const int n = 5;
    const Mat<T> a = random<T>(m, n, rng);
    const int lda = ld_for(m, n, layout);
    std::vector<T> buf = pack(a, layout, lda);
    std::vector<T> tau(n);
    int info = pick<T>(t.LAPACKE_sgeqrf, t.LAPACKE_dgeqrf, t.LAPACKE_cgeqrf, t.LAPACKE_zgeqrf)(layout, m, n, buf.data(), lda, tau.data());
    c.expect("geqrf info == 0", info == 0);
    const Mat<T> qr = unpack(buf, m, n, layout, lda);
    Mat<T> rr(n, n);
    for (int i = 0; i < n; ++i) {
        for (int j = i; j < n; ++j) {
            rr(i, j) = qr(i, j);
        }
    }
    info = pick<T>(t.LAPACKE_sorgqr, t.LAPACKE_dorgqr, t.LAPACKE_cungqr, t.LAPACKE_zungqr)(layout, m, n, n, buf.data(), lda, tau.data());
    c.expect("orgqr/ungqr info == 0", info == 0);
    const Mat<T> q = unpack(buf, m, n, layout, lda);
    c.bound("Q R = A", norm(sub(mul(q, rr), a)), tol<T>(m, norm(a)));
    c.bound("Q^H Q = I", orthonormality(q), tol<T>(m, std::sqrt(n)));
    r.inv.add_abs(rr);
    r.ok = c.ok();
    return r;
}

template <class T>
Result potrf(const consumer::table& t, int layout) {
    Result r;
    Check c(std::string(1, prec<T>()) + "potrf");
    Rng rng(41);
    const int n = 6;
    const Mat<T> b = random<T>(n, n, rng);
    Mat<T> a = mul(adjoint(b), b);
    for (int i = 0; i < n; ++i) {
        a(i, i) += T(static_cast<real_t<T>>(n));
    }
    const int lda = ld_for(n, n, layout);
    std::vector<T> buf = pack(a, layout, lda);
    const int info = pick<T>(t.LAPACKE_spotrf, t.LAPACKE_dpotrf, t.LAPACKE_cpotrf, t.LAPACKE_zpotrf)(layout, 'L', n, buf.data(), lda);
    c.expect("info == 0", info == 0);
    const Mat<T> f = unpack(buf, n, n, layout, lda);
    Mat<T> l(n, n);
    for (int j = 0; j < n; ++j) {
        for (int i = j; i < n; ++i) {
            l(i, j) = f(i, j);
        }
    }
    c.bound("L L^H = A", norm(sub(mul(l, adjoint(l)), a)), tol<T>(n, norm(a)));
    add_parts(r.inv, l);
    r.ok = c.ok();
    return r;
}

template <class T>
Result gesdd(const consumer::table& t, int layout) {
    Result r;
    Check c(std::string(1, prec<T>()) + "gesdd");
    Rng rng(51);
    const int m = 7;
    const int n = 5;
    const int k = std::min(m, n);
    const Mat<T> a = random<T>(m, n, rng);
    const int lda = ld_for(m, n, layout);
    const int ldu = ld_for(m, k, layout);
    const int ldvt = ld_for(k, n, layout);
    std::vector<T> buf = pack(a, layout, lda);
    std::vector<real_t<T>> s(k);
    std::vector<T> ubuf = pack(Mat<T>(m, k), layout, ldu);
    std::vector<T> vtbuf = pack(Mat<T>(k, n), layout, ldvt);
    const int info = pick<T>(t.LAPACKE_sgesdd, t.LAPACKE_dgesdd, t.LAPACKE_cgesdd,
                             t.LAPACKE_zgesdd)(layout, 'S', m, n, buf.data(), lda, s.data(), ubuf.data(), ldu, vtbuf.data(), ldvt);
    c.expect("info == 0", info == 0);
    const Mat<T> u = unpack(ubuf, m, k, layout, ldu);
    const Mat<T> vt = unpack(vtbuf, k, n, layout, ldvt);
    Mat<T> us = u;
    for (int j = 0; j < k; ++j) {
        for (int i = 0; i < m; ++i) {
            us(i, j) *= s[j];
        }
        r.inv.add(s[j]);
        c.expect("sigma >= 0", s[j] >= 0);
        c.expect("sigma descending", j == 0 || s[j] <= s[j - 1]);
    }
    c.bound("U S V^H = A", norm(sub(mul(us, vt), a)), tol<T>(m, norm(a)));
    c.bound("U^H U = I", orthonormality(u), tol<T>(m, std::sqrt(k)));
    c.bound("V^H V = I", orthonormality(adjoint(vt)), tol<T>(n, std::sqrt(k)));
    r.ok = c.ok();
    return r;
}

template <class T>
Result evd(const consumer::table& t, int layout) {
    Result r;
    Check c(std::string(1, prec<T>()) + (is_complex_v<T> ? "heevd" : "syevd"));
    Rng rng(61);
    const int n = 6;
    const Mat<T> a = hermitian<T>(n, rng);
    const int lda = ld_for(n, n, layout);
    std::vector<T> buf = pack(a, layout, lda);
    std::vector<real_t<T>> w(n);
    const int info =
        pick<T>(t.LAPACKE_ssyevd, t.LAPACKE_dsyevd, t.LAPACKE_cheevd, t.LAPACKE_zheevd)(layout, 'V', 'L', n, buf.data(), lda, w.data());
    c.expect("info == 0", info == 0);
    const Mat<T> v = unpack(buf, n, n, layout, lda);
    Mat<T> vl = v;
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            vl(i, j) *= w[j];
        }
        c.expect("eigenvalues ascending", j == 0 || w[j] >= w[j - 1]);
        r.inv.add(w[j]);
    }
    c.bound("A V = V L", norm(sub(mul(a, v), vl)), tol<T>(n, norm(a)));
    c.bound("V^H V = I", orthonormality(v), tol<T>(n, std::sqrt(n)));
    r.ok = c.ok();
    return r;
}

template <class T>
Result geev(const consumer::table& t, int layout) {
    using Z = std::complex<double>;
    Result r;
    Check c(std::string(1, prec<T>()) + "geev");
    Rng rng(71);
    const int n = 6;
    const Mat<T> a = random<T>(n, n, rng);
    const int lda = ld_for(n, n, layout);
    std::vector<T> buf = pack(a, layout, lda);
    std::vector<T> vrbuf = pack(Mat<T>(n, n), layout, lda);
    std::vector<T> vl(1);
    std::vector<Z> lambda(n);
    Mat<Z> vecs(n, n);
    Mat<T> vrm;
    int info = 0;
    if constexpr (is_complex_v<T>) {
        std::vector<T> w(n);
        info = pick<T>(t.LAPACKE_sgeev, t.LAPACKE_dgeev, t.LAPACKE_cgeev, t.LAPACKE_zgeev)(layout, 'N', 'V', n, buf.data(), lda, w.data(),
                                                                                           vl.data(), 1, vrbuf.data(), lda);
        vrm = unpack(vrbuf, n, n, layout, lda);
        for (int j = 0; j < n; ++j) {
            lambda[j] = Z(w[j]);
            for (int i = 0; i < n; ++i) {
                vecs(i, j) = Z(vrm(i, j));
            }
        }
    } else {
        std::vector<T> wr(n);
        std::vector<T> wi(n);
        info = pick<T>(t.LAPACKE_sgeev, t.LAPACKE_dgeev, t.LAPACKE_cgeev, t.LAPACKE_zgeev)(layout, 'N', 'V', n, buf.data(), lda, wr.data(),
                                                                                           wi.data(), vl.data(), 1, vrbuf.data(), lda);
        vrm = unpack(vrbuf, n, n, layout, lda);
        for (int j = 0; j < n; ++j) {
            lambda[j] = Z(wr[j], wi[j]);
            if (wi[j] == 0) {
                for (int i = 0; i < n; ++i) {
                    vecs(i, j) = Z(vrm(i, j));
                }
            } else if (wi[j] > 0 && j + 1 < n) { // a conjugate pair: columns j (re) and j+1 (im)
                for (int i = 0; i < n; ++i) {
                    vecs(i, j) = Z(vrm(i, j), vrm(i, j + 1));
                    vecs(i, j + 1) = Z(vrm(i, j), -vrm(i, j + 1));
                }
            }
        }
    }
    c.expect("info == 0", info == 0);
    Mat<Z> az(n, n);
    for (std::size_t k = 0; k < a.v.size(); ++k) {
        az.v[k] = Z(a.v[k]);
    }
    for (int j = 0; j < n; ++j) {
        Mat<Z> v(n, 1);
        for (int i = 0; i < n; ++i) {
            v(i, 0) = vecs(i, j);
        }
        const Mat<Z> av = mul(az, v);
        c.bound("A v = lambda v", norm(sub(av, scale(v, lambda[j]))), tol<T>(n, norm(a) * norm(v)));
        c.expect("eigenvector nonzero", norm(v) > 0.5);
    }
    r.inv.spectrum = lambda;
    r.ok = c.ok();
    return r;
}

template <class T>
Result gees(const consumer::table& t, int layout) {
    using Z = std::complex<double>;
    Result r;
    Check c(std::string(1, prec<T>()) + "gees");
    Rng rng(81);
    const int n = 6;
    const Mat<T> a = random<T>(n, n, rng);
    const int lda = ld_for(n, n, layout);
    std::vector<T> buf = pack(a, layout, lda);
    std::vector<T> vsbuf = pack(Mat<T>(n, n), layout, lda);
    consumer::lapack_int sdim = -1;
    std::vector<Z> lambda(n);
    int info = 0;
    if constexpr (is_complex_v<T>) {
        std::vector<T> w(n);
        info = pick<T>(t.LAPACKE_sgees, t.LAPACKE_dgees, t.LAPACKE_cgees, t.LAPACKE_zgees)(layout, 'V', 'N', nullptr, n, buf.data(), lda,
                                                                                           &sdim, w.data(), vsbuf.data(), lda);
        for (int j = 0; j < n; ++j) {
            lambda[j] = Z(w[j]);
        }
    } else {
        std::vector<T> wr(n);
        std::vector<T> wi(n);
        info = pick<T>(t.LAPACKE_sgees, t.LAPACKE_dgees, t.LAPACKE_cgees, t.LAPACKE_zgees)(layout, 'V', 'N', nullptr, n, buf.data(), lda,
                                                                                           &sdim, wr.data(), wi.data(), vsbuf.data(), lda);
        for (int j = 0; j < n; ++j) {
            lambda[j] = Z(wr[j], wi[j]);
        }
    }
    c.expect("info == 0", info == 0);
    c.expect("sdim == 0 (no sorting)", sdim == 0);
    const Mat<T> tt = unpack(buf, n, n, layout, lda);
    const Mat<T> q = unpack(vsbuf, n, n, layout, lda);
    c.bound("Q T Q^H = A", norm(sub(mul(mul(q, tt), adjoint(q)), a)), tol<T>(n, norm(a)));
    c.bound("Q^H Q = I", orthonormality(q), tol<T>(n, std::sqrt(n)));
    // (Quasi-)upper triangular: nothing below the first subdiagonal, and for a
    // complex T nothing below the diagonal; real 2x2 blocks never touch.
    const double zero = tol<T>(n, norm(a));
    double below = 0;
    for (int j = 0; j < n; ++j) {
        for (int i = j + (is_complex_v<T> ? 1 : 2); i < n; ++i) {
            below = std::max(below, static_cast<double>(std::abs(tt(i, j))));
        }
    }
    c.bound("T (quasi-)upper triangular", below, zero);
    if constexpr (!is_complex_v<T>) {
        for (int j = 0; j + 2 < n; ++j) {
            c.expect("no adjacent 2x2 blocks", !(std::abs(tt(j + 1, j)) > zero && std::abs(tt(j + 2, j + 1)) > zero));
        }
    }
    r.inv.spectrum = lambda;
    r.ok = c.ok();
    return r;
}

template <class T>
Result gehrd(const consumer::table& t, int layout) {
    Result r;
    Check c(std::string(1, prec<T>()) + "gehrd");
    Rng rng(91);
    const int n = 6;
    const Mat<T> a = random<T>(n, n, rng);
    const int lda = ld_for(n, n, layout);
    std::vector<T> buf = pack(a, layout, lda);
    std::vector<T> tau(n - 1);
    int info =
        pick<T>(t.LAPACKE_sgehrd, t.LAPACKE_dgehrd, t.LAPACKE_cgehrd, t.LAPACKE_zgehrd)(layout, n, 1, n, buf.data(), lda, tau.data());
    c.expect("gehrd info == 0", info == 0);
    const Mat<T> out = unpack(buf, n, n, layout, lda);
    Mat<T> h(n, n);
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i <= std::min(j + 1, n - 1); ++i) {
            h(i, j) = out(i, j);
        }
    }
    std::vector<T> qbuf = buf;
    info = pick<T>(t.LAPACKE_sorghr, t.LAPACKE_dorghr, t.LAPACKE_cunghr, t.LAPACKE_zunghr)(layout, n, 1, n, qbuf.data(), lda, tau.data());
    c.expect("orghr/unghr info == 0", info == 0);
    const Mat<T> q = unpack(qbuf, n, n, layout, lda);
    c.bound("Q H Q^H = A (H upper Hessenberg)", norm(sub(mul(mul(q, h), adjoint(q)), a)), tol<T>(n, norm(a)));
    c.bound("Q^H Q = I", orthonormality(q), tol<T>(n, std::sqrt(n)));
    r.inv.add_abs(h);
    r.ok = c.ok();
    return r;
}

template <class T>
Result trd(const consumer::table& t, int layout) {
    Result r;
    Check c(std::string(1, prec<T>()) + (is_complex_v<T> ? "hetrd" : "sytrd"));
    Rng rng(101);
    const int n = 6;
    const Mat<T> a = hermitian<T>(n, rng);
    const int lda = ld_for(n, n, layout);
    std::vector<T> buf = pack(a, layout, lda);
    std::vector<real_t<T>> d(n);
    std::vector<real_t<T>> e(n - 1);
    std::vector<T> tau(n - 1);
    int info = pick<T>(t.LAPACKE_ssytrd, t.LAPACKE_dsytrd, t.LAPACKE_chetrd, t.LAPACKE_zhetrd)(layout, 'L', n, buf.data(), lda, d.data(),
                                                                                               e.data(), tau.data());
    c.expect("sytrd/hetrd info == 0", info == 0);
    info = pick<T>(t.LAPACKE_sorgtr, t.LAPACKE_dorgtr, t.LAPACKE_cungtr, t.LAPACKE_zungtr)(layout, 'L', n, buf.data(), lda, tau.data());
    c.expect("orgtr/ungtr info == 0", info == 0);
    const Mat<T> q = unpack(buf, n, n, layout, lda);
    Mat<T> tri(n, n);
    for (int i = 0; i < n; ++i) {
        tri(i, i) = T(d[i]);
        r.inv.add(d[i]);
        if (i + 1 < n) {
            tri(i + 1, i) = T(e[i]);
            tri(i, i + 1) = T(e[i]);
            r.inv.add(std::abs(e[i]));
        }
    }
    c.bound("Q T Q^H = A (T tridiagonal)", norm(sub(mul(mul(q, tri), adjoint(q)), a)), tol<T>(n, norm(a)));
    c.bound("Q^H Q = I", orthonormality(q), tol<T>(n, std::sqrt(n)));
    r.ok = c.ok();
    return r;
}

// ---- the run -----------------------------------------------------------------

struct Group {
    std::string name;
    std::vector<std::string> covers; // the pattern routines this group calls
    std::function<Result(const consumer::table&, int)> run;
};

template <class T>
void add_groups(std::vector<Group>& g) {
    const std::string p(1, prec<T>());
    const bool cx = is_complex_v<T>;
    g.push_back({p + "trsm", {"cblas_" + p + "trsm"}, trsm<T>});
    g.push_back({p + "getrf", {"LAPACKE_" + p + "getrf"}, getrf<T>});
    g.push_back({
        p + "geqrf", {"LAPACKE_" + p + "geqrf", "LAPACKE_" + p + (cx ? "ungqr" : "orgqr")},
           geqrf_orgqr<T>
    });
    g.push_back({p + "potrf", {"LAPACKE_" + p + "potrf"}, potrf<T>});
    g.push_back({p + "gesdd", {"LAPACKE_" + p + "gesdd"}, gesdd<T>});
    g.push_back({p + (cx ? "heevd" : "syevd"), {"LAPACKE_" + p + (cx ? "heevd" : "syevd")}, evd<T>});
    g.push_back({p + "geev", {"LAPACKE_" + p + "geev"}, geev<T>});
    g.push_back({p + "gees", {"LAPACKE_" + p + "gees"}, gees<T>});
    g.push_back({p + "gehrd", {"LAPACKE_" + p + "gehrd"}, gehrd<T>});
    g.push_back({p + (cx ? "hetrd" : "sytrd"), {"LAPACKE_" + p + (cx ? "hetrd" : "sytrd")}, trd<T>});
}

// Fill one table member from a provider's standard name.
template <auto Member>
bool lookup(void* handle, consumer::table& t, consumer::routine_name<Member> f, std::string& missing) {
    using Ptr = std::remove_reference_t<decltype(t.*Member)>;
    const std::string name(f.name);
    void* sym = dlsym(handle, name.c_str());
    if (sym == nullptr) {
        missing = name;
        return false;
    }
    t.*Member = reinterpret_cast<Ptr>(sym);
    return true;
}

// Fill a table from a provider's standard names; false (and the missing name) if any is absent.
bool table_from(void* handle, consumer::table& t, std::string& missing) {
    return std::apply([&](auto... f) { return (lookup(handle, t, f, missing) && ...); }, consumer::names);
}

// The comparison uses a looser bound than the layout agreement: another build
// may block and round differently.
constexpr double kCompareSlack = 4.0;

} // namespace

extern "C" void* linked_bound_symbol(void) { return consumer::consumer_bound_symbol(); }

extern "C" int linked_run(const char* compare) {
    std::vector<Group> groups;
    add_groups<float>(groups);
    add_groups<double>(groups);
    add_groups<consumer::cf>(groups);
    add_groups<consumer::cd>(groups);

    const consumer::table& blasius = *consumer::consumer_kernels();
    int failures = 0;
    std::set<std::string> passed[2];
    std::vector<Invariants> col_inv(groups.size());
    for (std::size_t g = 0; g < groups.size(); ++g) {
        const Group& grp = groups[g];
        Result res[2];
        const int layouts[2] = {kRowMajor, kColMajor};
        for (int l = 0; l < 2; ++l) {
            res[l] = grp.run(blasius, layouts[l]);
            std::printf("%s %s %s\n", res[l].ok ? "PASS" : "FAIL", grp.name.c_str(), layout_name(layouts[l]));
            std::printf("VALUE %s %s %s\n", grp.name.c_str(), layout_name(layouts[l]), format(res[l].inv).c_str());
        }
        const bool single = grp.name[0] == 's' || grp.name[0] == 'c';
        const double agree_tol = kResidual * 7 * (single ? eps<float>() : eps<double>());
        const double gap = invariants_gap(res[0].inv, res[1].inv, agree_tol);
        const bool agree = gap <= 1.0;
        if (!agree) { std::printf("FAIL %s: row- and col-major results differ (scaled gap %.3g)\n", grp.name.c_str(), gap); }
        for (int l = 0; l < 2; ++l) {
            if (res[l].ok && agree) {
                passed[l].insert(grp.covers.begin(), grp.covers.end());
            } else {
                ++failures;
            }
        }
        col_inv[g] = res[1].inv;
    }
    std::size_t covered = 0;
    for (const auto& name : passed[0]) {
        covered += passed[1].count(name);
    }

    // The optional comparison: the same inputs through an independent LP64
    // provider called directly, compared on invariant quantities.
    struct stat st{};
    if (compare == nullptr || *compare == '\0' || stat(compare, &st) != 0) {
        std::printf("COMPARE skipped: no comparison provider%s%s\n", compare && *compare ? " at " : "", compare && *compare ? compare : "");
    } else if (void* h = dlopen(compare, RTLD_NOW | RTLD_LOCAL); h == nullptr) {
        std::printf("COMPARE skipped: dlopen(%s) failed: %s\n", compare, dlerror());
    } else {
        consumer::table other{};
        std::string missing;
        if (!table_from(h, other, missing)) {
            std::printf("COMPARE skipped: %s lacks %s\n", compare, missing.c_str());
        } else {
            int compared = 0;
            for (std::size_t g = 0; g < groups.size(); ++g) {
                const Result ref = groups[g].run(other, kColMajor);
                const bool single = groups[g].name[0] == 's' || groups[g].name[0] == 'c';
                const double t = kCompareSlack * kResidual * 7 * (single ? eps<float>() : eps<double>());
                const double gap = invariants_gap(col_inv[g], ref.inv, t);
                const bool ok = ref.ok && gap <= 1.0;
                std::printf("COMPARE %s %s (scaled gap %.3g)\n", ok ? "PASS" : "FAIL", groups[g].name.c_str(), gap);
                failures += ok ? 0 : 1;
                ++compared;
            }
            std::printf("COMPARE done: %d groups against %s\n", compared, compare);
        }
        // Not dlclose'd: a provider's threads may still be winding down.
    }
    std::printf("SUMMARY linked routines=%zu layouts=2 failures=%d\n", covered, failures);
    std::fflush(stdout);
    return failures;
}
