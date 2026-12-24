#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Dropping a LAPACKE `info` through blasius.h is a compiler warning.

An Unserved LAPACKE call returns BLASIUS_LAPACK_INFO_UNSERVED instead of
aborting, so a caller that ignores `info` carries on with untouched
outputs. blasius.h therefore marks every `lapack_int`-returning LAPACKE
declaration must-use ([[nodiscard]] in C++ and C23, __attribute__((warn_unused_result))
in older C on GCC and Clang). This checks, for one compiler, by compiling small
translation units (the try_compile idiom: only the compile result matters):

  * a discarded result FAILS under -Werror=unused-result for the prefixed
    blasius_LAPACKE_dgesv / _64, the default source spelling LAPACKE_dgesv / _64,
    and the forced name-macro path, in C11, C17, C23 and C++11/17/20;
  * the same call with the result used compiles cleanly, and so does a `(void)`
    cast, except for GCC with the attribute spelling (C before C23, C++ before
    C++17), whose warn_unused_result ignores a `(void)` cast (a long-standing
    GCC behaviour); there the result is stored;
  * entries that do not return `info` (LAPACKE_dlange, a void entry, a CBLAS
    entry) carry no attribute: discarding them compiles cleanly;
  * under BLASIUS_COMPAT, and through the stock lapacke.h, the standard
    LAPACKE_dgesv is not marked;
  * the C++ wrapper's blasius::lapack_info_result is
    [[nodiscard]]: discarding it FAILS in C++20 and C++23 for an LP64 and an
    ILP64 `info`, and using it or casting it to `void` compiles cleanly.

Each check is one pytest test, named after its standard and case:

  python -I -B -m pytest check_nodiscard.py --cc gcc --src <repo> --work <dir> [--ref-lapack <dir>]

pytest exits 77 when the compiler is not installed (CTest SKIP_RETURN_CODE;
conftest.py).
"""

import shutil
import subprocess

import pytest

# A call of dgesv through each spelling. The arguments are valid for every
# width: the TU is only compiled, never linked or run.
DGESV = "{name}(101, 2, 1, a, 2, {ipiv}, b, 1)"

PRELUDE = """
#include <blasius/blasius.h>
void f(double* a, double* b, blasius_int* ipiv, blasius_int64* ipiv64, float* fx)
{{
    (void)ipiv64; (void)fx;
{body}
}}
"""

# (label, defines, spelling of dgesv, the pivot array of its width) for the
# declarations that must warn.
MUST_WARN = [
    ("prefixed blasius_LAPACKE_dgesv", [], "blasius_LAPACKE_dgesv", "ipiv"),
    ("prefixed blasius_LAPACKE_dgesv_64", [], "blasius_LAPACKE_dgesv_64", "ipiv64"),
    ("default LAPACKE_dgesv", [], "LAPACKE_dgesv", "ipiv"),
    ("default LAPACKE_dgesv_64", [], "LAPACKE_dgesv_64", "ipiv64"),
    ("name macros LAPACKE_dgesv", ["-DBLASIUS_FORCE_NAME_MACROS"], "LAPACKE_dgesv", "ipiv"),
    ("name macros LAPACKE_dgesv_64", ["-DBLASIUS_FORCE_NAME_MACROS"], "LAPACKE_dgesv_64", "ipiv64"),
    ("ILP64 default LAPACKE_dgesv", ["-DBLASIUS_ILP64"], "LAPACKE_dgesv", "ipiv64"),
]

# Calls that must compile cleanly when discarded: no `info` returned.
NO_ATTRIBUTE = [
    ("LAPACKE_dlange (double)", "LAPACKE_dlange(101, '1', 2, 2, a, 2)"),
    ("blasius_LAPACKE_dlange (double)", "blasius_LAPACKE_dlange(101, '1', 2, 2, a, 2)"),
    ("LAPACKE_ilaver (void)", "LAPACKE_ilaver(ipiv, ipiv, ipiv)"),
    ("cblas_ddot (CBLAS)", "cblas_ddot(2, a, 1, b, 1)"),
    ("cblas_idamax (CBLAS)", "cblas_idamax(2, a, 1)"),
    ("cblas_dscal (CBLAS void)", "cblas_dscal(2, 2.0, a, 1)"),
]

# (label, -x, language, -std)
STANDARDS = [
    ("c11", "-x", "c", "-std=c11"),
    ("c17", "-x", "c", "-std=c17"),
    ("c23", "-x", "c", "-std=c2x"),  # the spelling that GCC 13, which has no -std=c23, takes too
    ("c++11", "-x", "c++", "-std=c++11"),
    ("c++17", "-x", "c++", "-std=c++17"),
    ("c++20", "-x", "c++", "-std=c++20"),
]

# The standards the C++ wrapper, blasius.hpp, compiles in.
WRAPPER_STANDARDS = [
    ("c++20", "-x", "c++", "-std=c++20"),
    ("c++23", "-x", "c++", "-std=c++23"),
]


COMPILERS = {"gcc": ("gcc", "g++"), "clang": ("clang", "clang++")}


def finished_c23(cc: str) -> bool:
    """Whether -std=c2x means C23 as published: GCC 13 implements a draft, and blasius.h treats it as older C."""
    if shutil.which(cc) is None:
        return False
    macros = subprocess.run([cc, "-std=c2x", "-dM", "-E", "-x", "c", "/dev/null"], capture_output=True, text=True, check=True).stdout
    return "__STDC_VERSION__ 202311L" in macros


def cases(cc: str):
    """(id, standard, source, defines, extra flags, must fail with unused-result) for every check."""
    c23 = finished_c23(cc)
    for std in STANDARDS:
        tag = std[3][5:]
        # GCC's warn_unused_result ignores `(void)`; only its [[nodiscard]] (C23, C++17 and
        # later, where blasius.h picks that spelling) honours it. Clang honours both.
        void_cast_silences = cc == "clang" or (std[0] == "c23" and c23) or std[3] in ("-std=c++17", "-std=c++20")

        for label, defs, name, ipiv in MUST_WARN:
            call = DGESV.format(name=name, ipiv=ipiv)
            yield f"{tag}: discarded {label} fails", std, PRELUDE.format(body=f"    {call};"), defs, [], True
            yield (f"{tag}: used {label} compiles", std,
                   PRELUDE.format(body=f"    blasius_int info = (blasius_int){call}; (void)info;"), defs, [], False)
            if void_cast_silences:
                yield f"{tag}: (void) {label} compiles", std, PRELUDE.format(body=f"    (void){call};"), defs, [], False

        for label, call in NO_ATTRIBUTE:
            yield f"{tag}: discarded {label} compiles", std, PRELUDE.format(body=f"    {call};"), [], [], False

        # BLASIUS_COMPAT: the standard name keeps the stock declaration, no attribute.
        for width, ipiv in (("", "ipiv"), ("_64", "ipiv64")):
            call = DGESV.format(name=f"LAPACKE_dgesv{width}", ipiv=ipiv)
            yield (f"{tag}: discarded BLASIUS_COMPAT LAPACKE_dgesv{width} compiles", std,
                   PRELUDE.format(body=f"    {call};"), ["-DBLASIUS_COMPAT"], [], False)

        # The stock (drop-in) lapacke.h declares no attribute either.
        yield (f"{tag}: discarded stock lapacke.h LAPACKE_dgesv compiles", std,
               "#include <lapacke.h>\nvoid f(double* a, double* b, lapack_int* ipiv)\n{\n"
               "    LAPACKE_dgesv(101, 2, 1, a, 2, ipiv, b, 1);\n}\n", [], "stock", False)

    # blasius.hpp: lapack_info_result is [[nodiscard]]. C++20 and later only.
    for std in WRAPPER_STANDARDS:
        tag = std[3][5:]
        for label, int_type in (("int", "int"), ("int64_t", "std::int64_t")):
            def wrapper_tu(body: str) -> str:
                return ("#include <blasius/blasius.hpp>\n#include <cstdint>\n"
                        f"void f({int_type} info)\n{{\n    {body}\n}}\n")
            yield (f"{tag}: discarded lapack_info_result({label}) fails", std,
                   wrapper_tu("blasius::lapack_info_result(info);"), [], [], True)
            yield (f"{tag}: used lapack_info_result({label}) compiles", std,
                   wrapper_tu("if (!blasius::lapack_info_result(info)) { return; }"), [], [], False)
            yield (f"{tag}: (void) lapack_info_result({label}) compiles", std,
                   wrapper_tu("(void)blasius::lapack_info_result(info);"), [], [], False)


def pytest_generate_tests(metafunc):
    if "case" in metafunc.fixturenames:
        cc = metafunc.config.getoption("--cc")
        params = [pytest.param(c[1:], id=c[0]) for c in cases(cc)]
        metafunc.parametrize("case", params)


@pytest.fixture(scope="session")
def compilers(cc) -> tuple[str, str]:
    """The C and C++ compilers of --cc, or skip when either is not installed."""
    names = COMPILERS[cc]
    for n in names:
        if shutil.which(n) is None:
            pytest.skip(f"{n} not installed")
    return names


def test_nodiscard(case, compilers, src, includes, ref_lapack_dir, scratch):
    std, source, defs, extra, must_fail = case
    if extra == "stock":
        extra = [f"-I{src / 'include' / 'ref_headers'}",
                 f"-I{ref_lapack_dir / 'LAPACKE' / 'include'}",
                 f"-I{src / 'tests' / 'header' / 'stock'}"]
    tu = scratch / "tu.c"
    tu.write_text(source)
    exe = compilers[0] if std[2] == "c" else compilers[1]
    # -c, not -fsyntax-only: GCC reports warn_unused_result while compiling the body.
    p = subprocess.run([exe, std[1], std[2], std[3], "-Wall", "-Wextra", "-Werror=unused-result",
                        *includes, *defs, *extra, "-c", str(tu), "-o", str(scratch / "tu.o")],
                       capture_output=True, text=True)
    output = (p.stderr + p.stdout)[:700]
    if must_fail:
        assert p.returncode != 0 and "unused-result" in p.stderr, f"exit {p.returncode}:\n{output}"
    else:
        assert p.returncode == 0, f"exit {p.returncode}:\n{output}"
