#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate the CBLAS Adapter's C++ wrappers from netlib CBLAS.

Reads CBLAS/ of the Reference-LAPACK that ext/ref-lapack.pin names
(ref_lapack.py; read, never compiled):

  include/cblas.h      C signatures and the enum values. Cross-checked
                       against BLASius's CBLAS table
                       (include/blasius/cblas_functions.inc): the routine set
                       and every signature must agree, apart from the
                       upstream routines listed in NOT_IN_SURFACE.
  include/cblas_f77.h  Fortran prototypes. Every FCHAR gets a hidden length
                       (always passed, 1 per char) and FINT follows the
                       index width.
  src/*sub.f           Fortran function results (`real`, `double complex`,
                       `integer`, ...) behind the F77_*_sub helpers.
  src/cblas_*.c        What each wrapper does: its enum-to-character
                       mappings, its Fortran call and, for row-major, the
                       operand and transpose swaps and the conjugated copies.
                       Each row-major branch is matched against the known
                       patterns below (ROW_SWAPS, CONJ_PATTERNS); a wrapper
                       that matches none fails generation, naming the routine.

and writes into src/cblas_adapter/generated/:

  fortran_blas.hpp     The Fortran BLAS routines the wrappers call, sorted:
                       their slots in a Fortran table follow the LAPACK ones
                       (src/lapacke_adapter, FortranTable).
  cblas_wrappers.inc   One C++ function template per CBLAS routine,
                       templated on the index type and the Fortran return
                       convention (ADR 0012), plus the routine table. Included
                       by cblas_adapter.cpp inside an anonymous namespace.

The wrappers keep no state: no RowMajorStrg or CBLAS_CallFromC. A bad enum
argument is reported through the BLASius logger with its CBLAS argument number
(the parameter's position in the C signature) and the call returns.

Output is deterministic (everything is sorted or in cblas_functions.inc
order).

Usage: /usr/bin/python3 tools/gen_cblas_adapter.py [--ref-lapack DIR]
"""

from __future__ import annotations

import argparse
import itertools
import re
import sys
from pathlib import Path

import generated_tree
import ref_lapack

TABLE = Path("include/blasius/cblas_functions.inc")
LAPACK_SLOTS = Path("src/lapacke_adapter/generated/fortran_routines.inc")
OUT = Path("src/cblas_adapter/generated")

# Upstream routines BLASius's CBLAS Surface does not carry (yet). The set is
# checked both ways: a new upstream routine, or one of these joining the
# Surface, fails generation until this list is updated.
NOT_IN_SURFACE = {
    "cblas_crotg", "cblas_zrotg", "cblas_csrot", "cblas_zdrot",
    "cblas_scabs1", "cblas_dcabs1",
    "cblas_sgemmtr", "cblas_dgemmtr", "cblas_cgemmtr", "cblas_zgemmtr",
    "cblas_xerbla",
}

ENUM_TYPES = {"CBLAS_LAYOUT", "CBLAS_ORDER", "CBLAS_TRANSPOSE", "CBLAS_UPLO", "CBLAS_DIAG", "CBLAS_SIDE"}

# Row-major operand swaps netlib makes, as pairs of CBLAS parameter groups.
# A row-major call must equal the column-major call with some subset of these
# applied (plus the conjugation substitutions of its CONJ_PATTERNS entry).
ROW_SWAPS = [
    (("M",), ("N",)),
    (("KL",), ("KU",)),
    (("A", "lda"), ("B", "ldb")),
    (("X", "incX"), ("Y", "incY")),
    (("TransA",), ("TransB",)),
]

# Conjugation patterns of row-major branches, by what the branch does:
#   copies   vectors copied, conjugated, into a malloc'd buffer (inc 1)
#   inplace  vectors conjugated in place before the call and back after it
#   scalars  scalars passed conjugated (alpha, beta)
#   guard    None (always) or the enum value that triggers it
#   callee   the Fortran routine called instead (gerc: the geru call)
CONJ_PATTERNS = {
    "none": dict(copies=(), inplace=(), scalars=(), guard=None),
    # ?gemv, ?gbmv with ConjTrans
    "conj-trans-mv": dict(copies=("X",), inplace=("Y",), scalars=("alpha", "beta"), guard="CblasConjTrans"),
    # ?hemv, ?hbmv, ?hpmv
    "hermitian-mv": dict(copies=("X",), inplace=("Y",), scalars=("alpha", "beta"), guard=None),
    # ?her, ?hpr
    "hermitian-r": dict(copies=("X",), inplace=(), scalars=(), guard=None),
    # ?her2, ?hpr2
    "hermitian-r2": dict(copies=("X", "Y"), inplace=(), scalars=(), guard=None),
    # ?gerc: A += alpha x y^H is A^T += alpha conj(y) x^T, a geru
    "gerc": dict(copies=("Y",), inplace=(), scalars=(), guard=None, callee=("gerc", "geru")),
    # ?tr/tb/tp mv/sv with ConjTrans
    "conj-trans-tri": dict(copies=(), inplace=("X",), scalars=(), guard="CblasConjTrans"),
    # ?her2k
    "conj-alpha": dict(copies=(), inplace=(), scalars=("alpha",), guard=None),
}

def header(name, brief, body):
    """The SPDX line and the @file block of generated file `name`: `brief` (one
    sentence, wrapped by the caller) and `body` (lines, without ` * `)."""
    # The licence tag is split so `reuse lint` reads only this file's own tag.
    lines = ["// SPDX-" "License-Identifier: Apache-2.0", "/**", f" * @file {name}"]
    lines += [f" * @brief {brief[0]}"] + [f" *        {b}" for b in brief[1:]]
    lines += [" *", " * GENERATED by tools/gen_cblas_adapter.py from the netlib CBLAS pinned in",
              " * ext/ref-lapack.pin. Do not hand-edit; regenerate instead."]
    if body:
        lines += [" *"] + [f" * {b}".rstrip() for b in body]
    return "\n".join(lines + [" */", ""])


class GenError(Exception):
    pass


def fail(msg):
    raise GenError(msg)


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def normalize_c(text):
    """Comments and preprocessor lines dropped, whitespace collapsed."""
    text = strip_comments(text)
    text = re.sub(r"(?m)^\s*#.*$", " ", text)
    return " ".join(text.split())


def split_params(params):
    return [p.strip() for p in params.split(",") if p.strip()]


def param_name(param):
    m = re.search(r"(\w+)\s*$", param)
    return m.group(1)


def norm_type(decl):
    """A parameter's type, spelled the way cblas_functions.inc spells it."""
    decl = " ".join(decl.split())
    pointer = "*" in decl
    base = decl.replace("*", " ").split()
    words = [w for w in base if w != "const"]
    leading_const = base[0] == "const" if base else False
    if len(words) >= 1 and words[0] == "enum":
        words = words[1:]
    t = words[0]
    if t in ENUM_TYPES:
        t = "int"
    elif t == "CBLAS_INT":
        t = "BLASIUS_INT"
    elif t == "CBLAS_INDEX":
        t = "size_t"
    if pointer:
        return ("const " if leading_const else "") + t + "*"
    return t  # top-level const is not part of the function type


# --- cblas.h ---------------------------------------------------------------


def parse_cblas_h(cblas):
    text = normalize_c((cblas / "include" / "cblas.h").read_text())
    enums = {}
    for body in re.findall(r"enum\s+\w+\s*\{([^}]*)\}", text):
        for item in body.split(","):
            name, _, value = item.partition("=")
            enums[name.strip()] = int(value)
    protos = {}
    for m in re.finditer(r"(void|float|double|CBLAS_INDEX)\s+(?:API_SUFFIX\()?(cblas_\w+)\)?\s*\(([^)]*)\)\s*;", text):
        ret, name, params = m.groups()
        ret = "size_t" if ret == "CBLAS_INDEX" else ret
        protos[name] = (ret, [norm_type(p[: p.rfind(param_name(p))]) for p in split_params(params) if p != "..."],
                        [p for p in split_params(params)])
    return enums, protos


def parse_table(path):
    """BLASius's CBLAS Surface: name -> (ret, [types], [names]) in table order."""
    out = {}
    for m in re.finditer(r"^BL_FN\((\w+), (\w+), \((.*?)\), \((.*?)\)\)$", path.read_text(), re.M):
        ret, name, params, _ = m.groups()
        decls = split_params(params)
        out[name] = (ret, [norm_type(d[: d.rfind(param_name(d))]) for d in decls], [param_name(d) for d in decls])
    if not out:
        fail(f"{path}: no BL_FN entries")
    return out


# --- cblas_f77.h and *sub.f ------------------------------------------------


def parse_f77_h(cblas):
    """F77 helper name ("dgemv", "sdot_sub") -> [Fortran parameter types]."""
    lines = []
    for line in strip_comments((cblas / "include" / "cblas_f77.h").read_text()).splitlines():
        s = line.strip()
        if s.startswith("#ifdef BLAS_FORTRAN_STRLEN_END") or s.startswith("#endif"):
            continue
        lines.append(line)
    text = " ".join(" ".join(lines).split())
    protos = {}
    for m in re.finditer(r"void (?:__attribute__\(\(weak\)\) )?F77_(\w+)_base\s*\(([^)]*)\)\s*;", text):
        name, params = m.groups()
        if "#" in params:
            fail(f"cblas_f77.h: unexpected preprocessor text in F77_{name}_base")
        types = []
        for p in split_params(params):
            p = re.sub(r"\b(X)\b(?=\s*$)", "", p).strip()  # "void *X" in csrot/zdrot
            types.append(" ".join(p.replace("*", " * ").split()).replace(" *", "*"))
        protos[name] = types
    if not protos:
        fail("cblas_f77.h: no F77_*_base prototypes")
    return protos


FORTRAN_TYPES = {
    "real": "real", "double precision": "double", "complex": "complex", "double complex": "zcomplex",
    "integer": "integer",
}


def parse_sub_f(cblas):
    """Helper ("sdotsub") -> (function, result kind, function argument names, helper params)."""
    out = {}
    for path in sorted((cblas / "src").glob("*sub.f")):
        lines = [l for l in path.read_text().lower().splitlines() if l[:1] not in ("c", "*", "!") and l.strip()]
        text = "\n".join(" ".join(l.split()) for l in lines)
        m = re.search(r"subroutine (\w+)\(([^)]*)\)", text)
        if not m:
            fail(f"{path.name}: no subroutine")
        helper, params = m.group(1), [p.strip() for p in m.group(2).split(",")]
        call = re.search(r"^(\w+)\s*=\s*(\w+)\(([^)]*)\)$", text, re.M)
        if not call or call.group(1) != params[-1]:
            fail(f"{path.name}: no '<result>=<function>(...)' assignment of its last argument")
        fn, args = call.group(2), [a.strip() for a in call.group(3).split(",")]
        kind = None
        for decl in re.finditer(r"^(double precision|double complex|real|complex|integer) (.*)$", text, re.M):
            names = [n.strip().split("(")[0] for n in decl.group(2).split(",")]
            if fn in names:
                kind = FORTRAN_TYPES[decl.group(1)]
        if kind is None:
            fail(f"{path.name}: no type declared for function {fn}")
        if args != params[:-1]:
            fail(f"{path.name}: {fn} takes {args}, not the helper's arguments {params[:-1]} in order")
        out[helper] = (fn, kind)
    return out


# --- the wrappers ----------------------------------------------------------


def balanced(text, start):
    """Index just past the {...} block whose '{' is at `start`."""
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return i + 1
    fail("unbalanced braces")


def statement_end(text, start):
    """Index just past the statement or block starting at `start`."""
    while text[start] == " ":
        start += 1
    if text[start] == "{":
        return balanced(text, start)
    return text.index(";", start) + 1


class Wrapper:
    """What one netlib wrapper does, as extracted from its source."""

    def __init__(self, name, text, params):
        self.name = name
        self.text = text
        self.params = params  # names, in order


def read_wrapper(cblas, name):
    path = cblas / "src" / f"{name}.c"
    if not path.exists():
        fail(f"{name}: no {path.name} in netlib's CBLAS/src")
    text = normalize_c(path.read_text())
    m = re.search(r"(?:API_SUFFIX\()?" + name + r"\)?\s*\(([^)]*)\)\s*\{", text)
    if not m:
        fail(f"{name}: no definition in {path.name}")
    params = [param_name(p) for p in split_params(m.group(1))]
    body = text[m.end() - 1 : balanced(text, m.end() - 1)]
    return Wrapper(name, body, params)


def branches(w):
    """(column-major branch text, row-major branch text, layout parameter)."""
    layout = w.params[0]
    col = re.search(r"if\s*\(\s*" + layout + r"\s*==\s*CblasColMajor\s*\)\s*\{", w.text)
    row = re.search(r"else\s+if\s*\(\s*" + layout + r"\s*==\s*CblasRowMajor\s*\)\s*\{", w.text)
    if not col or not row:
        fail(f"{w.name}: no ColMajor/RowMajor branches on {layout}")
    col_text = w.text[col.end() - 1 : balanced(w.text, col.end() - 1)]
    row_end = balanced(w.text, row.end() - 1)
    row_text = w.text[row.end() - 1 : row_end]
    # Post-call work some wrappers do after the if/else (?hemv): a second
    # `if (layout == CblasRowMajor) {...}` block belongs to the row branch.
    post = re.search(r"if\s*\(\s*" + layout + r"\s*==\s*CblasRowMajor\s*\)\s*\{", w.text[row_end:])
    if post:
        s = row_end + post.end() - 1
        row_text += w.text[s : balanced(w.text, s)]
    return col_text, row_text, layout


ENUM_IF_RE = re.compile(r"if\s*\(\s*(\w+)\s*==\s*(Cblas\w+)\s*\)")
CHAR_SET_RE = re.compile(r"\b([A-Z]{2})\s*=\s*'(\w)'\s*;")
XERBLA_RE = re.compile(r"cblas_xerbla\)?\s*\(\s*(\d+)\s*,\s*\"(\w+)\"\s*,\s*\"[^\"]*\"\s*,\s*(\w+)\s*\)")


def enum_maps(w, text, layout):
    """{CBLAS enum parameter: (Fortran character variable, {enum name: char})}."""
    maps = {}
    for m in ENUM_IF_RE.finditer(text):
        param, value = m.groups()
        if param == layout:
            continue
        if param not in w.params:
            fail(f"{w.name}: compares unknown parameter {param}")
        body = text[m.end() : statement_end(text, m.end())]
        sets = CHAR_SET_RE.findall(body)
        if not sets:
            continue  # a guard on the value (the conjugation work), not a mapping
        if len(sets) != 1:
            fail(f"{w.name}: the {param} == {value} branch sets {len(sets)} Fortran characters")
        var, char = sets[0]
        prev = maps.setdefault(param, (var, {}))
        if prev[0] != var:
            fail(f"{w.name}: {param} maps into both {prev[0]} and {var}")
        prev[1][value] = char
    for _, _, param in XERBLA_RE.findall(text):
        if param != layout and param not in maps:
            fail(f"{w.name}: reports a bad {param} it never maps")
    return maps


F77_CALL_RE = re.compile(r"\bF77_(\w+)\s*\(([^;]*)\)\s*;")


def calls(text):
    return [(m.start(), m.group(1), [" ".join(a.split()) for a in m.group(2).split(",")]) for m in F77_CALL_RE.finditer(text)]


def guard_of(text, pos, guards):
    """The enum value whose `if (P == value)` body (or the else after it) holds `pos`."""
    for m in ENUM_IF_RE.finditer(text):
        if m.group(2) not in guards:
            continue
        end = statement_end(text, m.end())
        if m.end() <= pos < end:
            return m.group(2), True
        rest = text[end:].lstrip()
        if rest.startswith("else") and not rest.startswith("else if"):
            s = end + (len(text[end:]) - len(rest)) + 4
            if s <= pos < statement_end(text, s):
                return m.group(2), False
    return None, None


# Statements that write memory in a row-major branch. Anything else that
# writes through a pointer or into an array is an unknown pattern.
KNOWN_WRITES = [
    r"\*([xy]) = \*\1\1",          # copy loop: real part
    r"([xy])\[1\] = -\1\1\[1\]",   # copy loop: conjugated imaginary part
    r"\*([xy]) = -\(\*\1\)",        # in-place conjugation (pointer past the real part)
    r"([xy])\[1\] = -\1\[1\]",       # in-place conjugation (imaginary part indexed)
    # conjugated scalars: ALPHA = conj(alpha), spelled through `alp` or a cast
    r"ALPHA\[0\] ?= ?(?:\*alp|\*\( ?\(const (?:float|double) \*\) ?alpha ?\))",
    r"ALPHA\[1\] ?= ?-(?:alp\[1\]|\( ?\*\( ?\(const (?:float|double) \*\) ?alpha ?\+ ?1 ?\) ?\))",
    r"BETA\[0\] ?= ?(?:\*bet|\*\( ?\(const (?:float|double) \*\) ?beta ?\))",
    r"BETA\[1\] ?= ?-(?:bet\[1\]|\( ?\*\( ?\(const (?:float|double) \*\) ?beta ?\+ ?1 ?\) ?\))",
]
WRITE_RE = re.compile(r"(?:\*\s*\(?\s*\w+\s*\)?|\b\w+\s*\[\s*\w+\s*\])\s*=(?!=)[^;]*")


def conj_ops(w, text):
    """The conjugation work of a row-major branch: (copies, inplace, scalars, guard)."""
    for m in WRITE_RE.finditer(text):
        stmt = " ".join(m.group(0).split())
        if not any(re.fullmatch(p, stmt) for p in KNOWN_WRITES):
            fail(f"{w.name}: row-major branch writes '{stmt}', which no known pattern does")
    copies, inplace, guards = {}, {}, set()
    for m in re.finditer(r"\b([xy])\s*=\s*malloc\(", text):
        var = m.group(1)
        lens = re.findall(r"\bn\s*=\s*(\w+)\s*<<\s*1\s*;", text[: m.start()])
        if not lens:
            fail(f"{w.name}: malloc of {var} with no 'n = <length> << 1' before it")
        copies[var.upper()] = lens[-1]
        guards.add(guard_of(text, m.start(), {"CblasConjTrans"})[0])
    for m in re.finditer(r"\*([xy])\s*=\s*-\(\*\1\)|\b([xy])\[1\]\s*=\s*-\2\[1\]", text):
        var = (m.group(1) or m.group(2)).upper()
        # "n = i * N" or "n = N*2*(tincX)": the span of the vector, in reals
        lens = [a or b for a, b in re.findall(r"\bn\s*=\s*(?:i\s*\*\s*(\w+)|(\w+)\s*\*\s*2\s*\*\s*\(?\s*\w+\s*\)?)\s*;", text)]
        if not lens:
            fail(f"{w.name}: in-place conjugation of {var} with no 'n = i * <length>'")
        if len(set(lens)) != 1:
            fail(f"{w.name}: in-place conjugation lengths disagree: {lens}")
        inplace[var] = lens[0]
        guards.add(guard_of(text, m.start(), {"CblasConjTrans"})[0])
    scalars = tuple(s for s, a in (("alpha", "ALPHA"), ("beta", "BETA")) if re.search(a + r"\[1\]\s*=\s*-", text))
    for s in scalars:
        guards.add(guard_of(text, text.index({"alpha": "ALPHA[1]", "beta": "BETA[1]"}[s]), {"CblasConjTrans"})[0])
    for v, n in list(copies.items()) + list(inplace.items()):
        if v not in w.params or n not in w.params:
            fail(f"{w.name}: conjugates {v} over {n}, not parameters of the routine")
    if len(guards) > 1:
        fail(f"{w.name}: conjugation work under different guards {sorted(map(str, guards))}")
    return copies, inplace, scalars, (guards.pop() if guards else None)


class Arg:
    """One argument of a Fortran call, resolved against the CBLAS parameters."""

    def __init__(self, kind, param):
        self.kind = kind    # char | ref | val | conj_scalar | vec | result
        self.param = param  # the CBLAS parameter (or None for a result)

    def key(self):
        """What the argument is, conjugation aside (for the swap check): a
        conjugated scalar or a copied vector stands for its parameter."""
        return ("val" if self.kind in ("conj_scalar", "vec") else self.kind, self.param)


def resolve_args(w, args, maps, result):
    out = []
    char_vars = {var: p for p, (var, _) in maps.items()}
    for a in args:
        if m := re.fullmatch(r"F77_([A-Z]{2})", a):
            if m.group(1) not in char_vars:
                fail(f"{w.name}: passes character {m.group(1)} that no enum maps into")
            out.append(Arg("char", char_vars[m.group(1)]))
        elif m := re.fullmatch(r"&\s*(?:F77_)?(\w+)", a):
            name = m.group(1)
            if name in w.params:
                out.append(Arg("ref", name))
            elif name == result or name == "iamax":
                out.append(Arg("result", None))
            else:
                fail(f"{w.name}: passes &{name}, neither a parameter nor its result")
        elif a in ("ALPHA", "BETA"):
            out.append(Arg("conj_scalar", a.lower()))
        elif a in ("x", "y", "stx", "sty") and a[-1].upper() in w.params:
            # the vector or its conjugated copy (stx: cgemv's alias of the copy)
            out.append(Arg("vec", a[-1].upper()))
        elif a in w.params:
            out.append(Arg("val", a))
        else:
            fail(f"{w.name}: passes '{a}', which no known pattern does")
    return out


def swapped(keys, swaps):
    rename = {}
    for left, right in swaps:
        for l, r in zip(left, right):
            rename[l], rename[r] = r, l
    return [(k, rename.get(p, p)) for k, p in keys]


class Routine:
    """Everything needed to emit one wrapper."""

    result = None        # Fortran function result kind; None for a subroutine
    result_param = None  # the CBLAS parameter that receives it (?dot?_sub)


def fortran_sig(f77, helper):
    if helper not in f77:
        fail(f"cblas_f77.h: no F77_{helper}_base prototype")
    return f77[helper]


def analyse(cblas, name, ret, types, enums, f77, subs):
    w = read_wrapper(cblas, name)
    if len(w.params) != len(types):
        fail(f"{name}: definition has {len(w.params)} parameters, cblas.h {len(types)}")
    r = Routine()
    r.name, r.ret, r.types, r.params = name, ret, types, w.params
    r.has_layout = types[0] == "int" and w.params[0] in ("layout", "order", "Order")
    if not r.has_layout:
        # Level 1: one Fortran call, no enums.
        cs = calls(w.text)
        if len(cs) != 1:
            fail(f"{name}: {len(cs)} Fortran calls in a routine without a layout")
        _, helper, args = cs[0]
        result = None
        if helper.endswith("_sub"):
            res = re.search(r"\breturn\s*\(?\s*(\w+)", w.text)
            result = res.group(1) if res else None
        r.col = dict(helper=helper, args=resolve_args(w, args, {}, result), maps={})
        r.result = None
        if helper.endswith("_sub"):
            sub = helper[:-4] + "sub"
            if sub not in subs:
                fail(f"{name}: calls F77_{helper} but there is no {sub}.f")
            fn, kind = subs[sub]
            r.result = kind
            r.col["callee"] = fn
            r.col["sig"] = fortran_sig(f77, helper)[:-1]
            if kind == "integer":
                if not re.search(r"F77_iamax\s*>\s*0\s*\)\s*\?\s*\(CBLAS_INDEX\)\s*\(\s*F77_iamax\s*-\s*1\s*\)\s*:\s*\(CBLAS_INDEX\)\s*0", w.text):
                    fail(f"{name}: integer result without netlib's 1-based to 0-based conversion")
            last = r.col["args"][-1]
            if last.kind not in ("result", "val"):
                fail(f"{name}: the result of {fn} does not go to a local or a parameter")
            r.result_param = last.param
            r.col["args"] = r.col["args"][:-1]
        else:
            r.col["callee"] = helper
            r.col["sig"] = fortran_sig(f77, helper)
        if [a.param for a in r.col["args"]] != [p for p in w.params if p != getattr(r, "result_param", None)]:
            fail(f"{name}: the Fortran call does not take the CBLAS parameters in order")
        r.deps = {r.col["callee"]}
        return r

    col_text, row_text, layout = branches(w)
    r.layout = layout
    # Column-major: enum maps, then one call taking the parameters in order.
    col_maps = enum_maps(w, col_text, layout)
    col_calls = calls(col_text)
    if len(col_calls) != 1:
        fail(f"{name}: {len(col_calls)} Fortran calls in the column-major branch")
    if re.search(r"malloc|ALPHA|\*[xy]\s*=", col_text):
        fail(f"{name}: column-major branch does conjugation work, which no known pattern does")
    _, helper, args = col_calls[0]
    col_args = resolve_args(w, args, col_maps, None)
    expect = [p for p in w.params[1:]]
    if [a.param for a in col_args] != expect:
        fail(f"{name}: the column-major call does not take the CBLAS parameters in order")
    r.col = dict(helper=helper, callee=helper, args=col_args, maps=col_maps, sig=fortran_sig(f77, helper))

    # Row-major: enum maps, conjugation work, one or two calls.
    row_maps = enum_maps(w, row_text, layout)
    if set(row_maps) != set(col_maps):
        fail(f"{name}: row-major branch maps {sorted(row_maps)}, column-major {sorted(col_maps)}")
    copies, inplace, scalars, guard = conj_ops(w, row_text)
    found = None
    for pname, p in CONJ_PATTERNS.items():
        if set(p["copies"]) == set(copies) and set(p["inplace"]) == set(inplace) \
                and set(p["scalars"]) == set(scalars) and (p["guard"] == guard or not (copies or inplace or scalars)):
            found = pname
            break
    if found is None:
        fail(f"{name}: row-major conjugation (copies {sorted(copies)}, in place {sorted(inplace)}, "
             f"scalars {list(scalars)}, guard {guard}) matches no known pattern")
    pattern = CONJ_PATTERNS[found]
    row_calls = calls(row_text)
    conj_call = plain_call = None
    if guard is not None and len(row_calls) == 2 and scalars:
        for pos, h, a in row_calls:
            g, inside = guard_of(row_text, pos, {guard})
            if g != guard:
                fail(f"{name}: a row-major call outside the {guard} guard")
            if inside:
                conj_call = (h, a)
            else:
                plain_call = (h, a)
        if conj_call is None or plain_call is None:
            fail(f"{name}: row-major calls do not split on {guard}")
    elif len(row_calls) == 1:
        conj_call = plain_call = (row_calls[0][1], row_calls[0][2])
    else:
        fail(f"{name}: {len(row_calls)} Fortran calls in the row-major branch")
    callees = {conj_call[0], plain_call[0]}
    if len(callees) != 1:
        fail(f"{name}: row-major calls reach {sorted(callees)}")
    row_helper = conj_call[0]
    allowed = {helper}
    if "callee" in pattern:
        frm, to = pattern["callee"]
        if helper.endswith(frm):
            allowed = {helper[: -len(frm)] + to}
    if row_helper not in allowed:
        fail(f"{name}: row-major call to F77_{row_helper}, column-major to F77_{helper}")
    conj_args = resolve_args(w, conj_call[1], row_maps, None)
    plain_args = resolve_args(w, plain_call[1], row_maps, None)
    if any(a.kind == "conj_scalar" for a in plain_args) and conj_call != plain_call:
        fail(f"{name}: the non-conjugated row-major call passes conjugated scalars")
    for a in conj_args:
        if a.kind == "conj_scalar" and a.param not in scalars:
            fail(f"{name}: passes conjugated {a.param} it never computes")
        if a.kind == "vec" and a.param not in copies and a.param not in inplace:
            fail(f"{name}: passes {a.param.lower()}, a copy it never makes")
    # The swap check: the row-major call is the column-major one with some of
    # the known operand swaps applied.
    col_keys = [a.key() for a in col_args]
    row_keys = [a.key() for a in plain_args]
    applied = None
    usable = [s for s in ROW_SWAPS if all(x in w.params for side in s for x in side)]
    for n in range(len(usable) + 1):
        for subset in itertools.combinations(usable, n):
            if swapped(col_keys, subset) == row_keys:
                applied = subset
                break
        if applied is not None:
            break
    if applied is None:
        fail(f"{name}: row-major call F77_{row_helper}({', '.join(plain_call[1])}) is not the column-major "
             f"call with known operand swaps: unknown pattern")
    if conj_call != plain_call:
        # The conjugated call differs only in its conjugated scalars.
        if [a.key() for a in conj_args] != row_keys:
            fail(f"{name}: the two row-major calls differ beyond conjugated scalars")
    r.row = dict(helper=row_helper, callee=row_helper, args=conj_args, plain_args=plain_args, maps=row_maps,
                 sig=fortran_sig(f77, row_helper), pattern=found, copies=copies, inplace=inplace,
                 scalars=scalars, guard=guard, swaps=applied)
    r.deps = {helper, row_helper}
    # Argument numbers for enum errors: the parameter's place in the C call.
    r.xerbla = {}
    for text_ in (col_text, row_text):
        for num, rout, param in XERBLA_RE.findall(text_):
            if rout != name:
                fail(f"{name}: reports errors as {rout}")
            r.xerbla.setdefault(param, set()).add(int(num))
    for maps in (col_maps, row_maps):
        for p, (_, m) in maps.items():
            for value in m:
                if value not in enums:
                    fail(f"{name}: unknown enum value {value}")
    return r


# --- emitting C++ ------------------------------------------------------------


def cpp_type(t, int_t="Int"):
    return t.replace("BLASIUS_INT", int_t).replace("size_t", "std::size_t")


def fortran_cpp_types(sig):
    out = []
    for t in sig:
        if t == "FCHAR":
            out.append("const char*")
        elif t == "FINT":
            out.append("const Int*")
        elif t == "FINT2":
            out.append("Int*")
        elif t == "FORTRAN_STRLEN":
            out.append("FLen")
        else:
            out.append(t)
    return out


def fn_sig(sig):
    """Fortran signature with a hidden length per FCHAR (cblas_f77.h's own
    lengths, checked to agree)."""
    types = fortran_cpp_types(sig)
    chars = sum(1 for t in sig if t == "FCHAR")
    lens = sum(1 for t in sig if t == "FORTRAN_STRLEN")
    if lens not in (0, chars):
        fail(f"cblas_f77.h: {chars} FCHAR but {lens} hidden lengths")
    if lens == 0:
        types += ["FLen"] * chars
    return types, chars


def render_args(r, args, branch, conj, chars):
    out = []
    copies = branch.get("copies", {}) if conj else {}
    for a in args:
        if a.kind == "char":
            out.append(f"&{a.param}_")
        elif a.kind == "ref":
            vec = {"incX": "X", "incY": "Y"}.get(a.param)
            if vec in copies:
                out.append(f"{vec.lower()}.inc()")
            else:
                out.append(f"&{a.param}")
        elif a.kind == "conj_scalar":
            out.append(f"{a.param.upper()}.data()" if conj else a.param)
        elif a.kind == "vec":
            out.append(f"{a.param.lower()}.data()" if conj and a.param in copies else a.param)
        elif a.kind == "val":
            out.append(a.param)
        else:
            fail(f"{r.name}: cannot render a {a.kind} argument")
    return out + ["1"] * chars


def emit_maps(r, maps, enums, indent):
    out = []
    order = [p for p in r.params if p in maps]
    for p in order:
        var, m = maps[p]
        pairs = ", ".join(f"{{.value = {v}, .code = '{c}'}}" for v, c in sorted(m.items(), key=lambda kv: enums[kv[0]]))
        argno = r.params.index(p) + 1
        out.append(f"{indent}const char {p}_ = encode({p}, {{{pairs}}});\n")
        out.append(f"{indent}if ({p}_ == 0) {{\n{indent}    badArg<Int>(kName, {argno}, {p});\n{indent}    return;\n{indent}}}\n")
    return out


def emit_call(r, branch, args, conj, indent):
    types, chars = fn_sig(branch["sig"])
    return f"{indent}fortran<Fn_{branch['callee']}, Int>(blas::{branch['callee']})({', '.join(render_args(r, args, branch, conj, chars))});\n"


def real_of(r):
    return "float" if r.name[6] in "sc" else "double"


def emit_row(r, enums):
    b = r.row
    out = emit_maps(r, b["maps"], enums, "        ")
    work = []
    t = real_of(r)
    for s in b["scalars"]:
        work.append(f"const auto {s.upper()} = conjugated<{t}>({s});\n")
    for v in sorted(b["copies"]):
        work.append(f"const ConjCopy<{t}, Int> {v.lower()}{{{v}, {b['copies'][v]}, inc{v}}};\n")
        work.append(f"if (!{v.lower()}) {{\n    noMemory<Int>(kName);\n    return;\n}}\n")
    pre = [f"conjInPlace<{t}>({v}, {n}, inc{v});\n" for v, n in sorted(b["inplace"].items())]
    if not (b["scalars"] or b["copies"] or b["inplace"]):
        out.append(emit_call(r, b, b["args"], False, "        "))
        return out
    body = work + pre + [emit_call(r, b, b["args"], True, "")] + pre
    cond = []
    if b["guard"] is not None:
        param = next(p for p, (_, m) in b["maps"].items() if b["guard"] in m)
        cond.append(f"{param} == {b['guard']}")
    if b["copies"] or b["inplace"]:
        # Conjugation touches the vectors: only for a call the provider will
        # take. Otherwise the provider gets the caller's arguments and reports
        # the bad one itself (netlib copies first, and reads past short buffers).
        cond.append(accepts(r))
    if not cond:
        out.extend("        " + line for s in body for line in s.splitlines(keepends=True))
        return out
    out.append(f"        if ({' && '.join(cond)}) {{\n")
    out.extend("            " + line for s in body for line in s.splitlines(keepends=True))
    out.append("            return;\n        }\n")
    out.append(emit_call(r, b, b["plain_args"], False, "        "))
    return out


# Argument checks of the Fortran routines a row-major call with conjugated
# vectors reaches (the reference BLAS's own, which raise xerbla_): argument
# names in call order, then the condition under which the routine takes it.
FORTRAN_CHECKS = {
    "gemv": ("trans m n alpha a lda x incx beta y incy",
             "m >= 0 && n >= 0 && lda >= std::max<Int>(1, m) && incx != 0 && incy != 0"),
    "gbmv": ("trans m n kl ku alpha a lda x incx beta y incy",
             "m >= 0 && n >= 0 && kl >= 0 && ku >= 0 && lda >= kl + ku + 1 && incx != 0 && incy != 0"),
    "hemv": ("uplo n alpha a lda x incx beta y incy", "n >= 0 && lda >= std::max<Int>(1, n) && incx != 0 && incy != 0"),
    "hbmv": ("uplo n k alpha a lda x incx beta y incy", "n >= 0 && k >= 0 && lda >= k + 1 && incx != 0 && incy != 0"),
    "hpmv": ("uplo n alpha ap x incx beta y incy", "n >= 0 && incx != 0 && incy != 0"),
    "her": ("uplo n alpha x incx a lda", "n >= 0 && incx != 0 && lda >= std::max<Int>(1, n)"),
    "hpr": ("uplo n alpha x incx ap", "n >= 0 && incx != 0"),
    "her2": ("uplo n alpha x incx y incy a lda", "n >= 0 && incx != 0 && incy != 0 && lda >= std::max<Int>(1, n)"),
    "hpr2": ("uplo n alpha x incx y incy ap", "n >= 0 && incx != 0 && incy != 0"),
    "geru": ("m n alpha x incx y incy a lda", "m >= 0 && n >= 0 && incx != 0 && incy != 0 && lda >= std::max<Int>(1, m)"),
    "trmv": ("uplo trans diag n a lda x incx", "n >= 0 && lda >= std::max<Int>(1, n) && incx != 0"),
    "trsv": ("uplo trans diag n a lda x incx", "n >= 0 && lda >= std::max<Int>(1, n) && incx != 0"),
    "tbmv": ("uplo trans diag n k a lda x incx", "n >= 0 && k >= 0 && lda >= k + 1 && incx != 0"),
    "tbsv": ("uplo trans diag n k a lda x incx", "n >= 0 && k >= 0 && lda >= k + 1 && incx != 0"),
    "tpmv": ("uplo trans diag n ap x incx", "n >= 0 && incx != 0"),
    "tpsv": ("uplo trans diag n ap x incx", "n >= 0 && incx != 0"),
}


def accepts(r):
    """FORTRAN_CHECKS for the row-major call of `r`, in its CBLAS parameters."""
    b = r.row
    base = b["callee"][1:]
    if base not in FORTRAN_CHECKS:
        fail(f"{r.name}: row-major conjugation reaches {b['callee']}, which has no FORTRAN_CHECKS entry")
    names, cond = FORTRAN_CHECKS[base]
    names = names.split()
    if len(names) != len(b["plain_args"]):
        fail(f"{r.name}: {b['callee']} takes {len(b['plain_args'])} arguments, FORTRAN_CHECKS names {len(names)}")
    expr = {n: a.param for n, a in zip(names, b["plain_args"]) if a.kind == "ref"}

    def sub(m):
        if m.group(0) not in expr:
            fail(f"{r.name}: FORTRAN_CHECKS[{base}] uses {m.group(0)}, not an integer argument of the call")
        return expr[m.group(0)]

    return re.sub(r"\b(?!std\b|max\b)[a-z]+\b", sub, cond)


def emit_wrapper(r, enums):
    params = ", ".join(f"const {cpp_type(t)} {n}" if not t.endswith("*") else f"{cpp_type(t)} {n}"
                       for t, n in zip(r.types, r.params))
    out = []
    note = ""
    if r.has_layout:
        swaps = ", ".join("<->".join("/".join(side) for side in s) for s in r.row["swaps"]) or "none"
        note = f"; row-major: swaps {swaps}, conjugation {r.row['pattern']}"
    out.append(f"/** @brief {r.name} over the provider's Fortran BLAS (netlib CBLAS/src/{r.name}.c{note}). */\n")
    out.append("template <class Int, Returns R>\n")
    out.append(f"{cpp_type(r.ret)} {r.name}({params}) {{\n")
    seen = set()
    branches_ = [r.col] + ([r.row] if r.has_layout else [])
    for b in branches_:
        if b["callee"] in seen:
            continue
        seen.add(b["callee"])
        if r.result is None:
            types, _ = fn_sig(b["sig"])
            out.append(f"    using Fn_{b['callee']} = void({', '.join(types)});\n")
    if r.result is not None:
        return out + emit_function(r)
    if not r.has_layout:
        out.append(emit_call(r, r.col, r.col["args"], False, "    "))
        out.append("}\n")
        return out
    out.append(f"    constexpr std::string_view kName{{\"{r.name}\"}};\n")
    out.append(f"    if ({r.layout} == CblasColMajor) {{\n")
    out.extend(emit_maps(r, r.col["maps"], enums, "        "))
    out.append(emit_call(r, r.col, r.col["args"], False, "        "))
    out.append("        return;\n    }\n")
    out.append(f"    if ({r.layout} == CblasRowMajor) {{\n")
    out.extend(emit_row(r, enums))
    out.append("        return;\n    }\n")
    out.append(f"    badArg<Int>(kName, 1, {r.layout});\n}}\n")
    return out


def emit_function(r):
    """A routine whose Fortran routine is a function (the *sub.f helpers)."""
    types = fortran_cpp_types(r.col["sig"])
    args = ", ".join(render_args(r, r.col["args"], r.col, False, 0))
    fn, kind = r.col["callee"], r.result
    sig = ", ".join(types)
    out = [f"    void* const fn = fortranSymbol<Int>(blas::{fn});\n"]
    if kind == "integer":
        out.append(f"    const Int index = as<Int({sig})>(fn)({args});\n")
        out.append("    return index > 0 ? static_cast<std::size_t>(index - 1) : 0;\n}\n")
    elif kind in ("real", "double"):
        t = "float" if kind == "real" else "double"
        if kind == "real":
            out.append("    if constexpr (R == Returns::F2c) {\n")
            out.append(f"        return static_cast<float>(as<double({sig})>(fn)({args}));\n")
            out.append("    } else {\n")
            out.append(f"        return as<float({sig})>(fn)({args});\n")
            out.append("    }\n}\n")
        else:
            out.append(f"    return as<{t}({sig})>(fn)({args});\n}}\n")
    elif kind in ("complex", "zcomplex"):
        t = "float" if kind == "complex" else "double"
        out.append(f"    Complex<{t}> result{{}};\n")
        out.append("    if constexpr (R == Returns::Gnu) {\n")
        out.append(f"        result = as<Complex<{t}>({sig})>(fn)({args});\n")
        out.append("    } else {\n")
        out.append(f"        as<void(Complex<{t}>*, {sig})>(fn)(&result, {args});\n")
        out.append("    }\n")
        out.append(f"    std::memcpy({r.result_param}, &result, sizeof result);\n}}\n")
    else:
        fail(f"{r.name}: no return convention known for a {kind} result")
    return out


def depends_on_returns(r):
    return r.result in ("real", "complex", "zcomplex")


def emit_entry(r):
    """A convention-dependent routine's entry: the bound table's convention
    picks the instantiation."""
    params = ", ".join(f"const {cpp_type(t)} {n}" if not t.endswith("*") else f"{cpp_type(t)} {n}"
                       for t, n in zip(r.types, r.params))
    names = ", ".join(r.params)
    ret = cpp_type(r.ret)
    ret_kw = "return " if r.ret != "void" else ""
    out = [f"/** @brief {r.name}'s entry point: the bound table's return convention picks the wrapper. */\n",
           f"template <class Int>\n{ret} {r.name}_entry({params}) {{\n"]
    out.append("    switch (boundReturns<Int>()) {\n")
    for conv in ("Intel", "F2c"):
        stmt = f"{ret_kw}{r.name}<Int, Returns::{conv}>({names});"
        if not ret_kw:
            stmt += "\n            return;"
            out.append(f"        case Returns::{conv}:\n            {stmt}\n")
        else:
            out.append(f"        case Returns::{conv}:\n            {stmt}\n")
    out.append("        case Returns::Gnu:\n            break;\n    }\n")
    out.append(f"    {ret_kw}{r.name}<Int, Returns::Gnu>({names});\n}}\n")
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ref_lapack.add_argument(ap)
    generated_tree.add_argument(ap)
    args = ap.parse_args(argv)
    try:
        return generate(ref_lapack.resolve(args.ref_lapack) / "CBLAS", args.out)
    except (GenError, ref_lapack.RefLapackError) as e:
        print(f"gen_cblas_adapter: {e}", file=sys.stderr)
        return 1


def generate(cblas, tree):
    enums, upstream = parse_cblas_h(cblas)
    table = parse_table(tree / TABLE)
    missing = sorted(set(table) - set(upstream))
    if missing:
        fail(f"cblas.h lacks BLASius CBLAS routines: {', '.join(missing)}")
    extra = set(upstream) - set(table)
    if extra != NOT_IN_SURFACE - {"cblas_xerbla"} | (extra & {"cblas_xerbla"}):
        fail(f"upstream routines outside BLASius's CBLAS table changed: new {sorted(extra - NOT_IN_SURFACE)}, "
             f"now in the table {sorted(NOT_IN_SURFACE - extra - {'cblas_xerbla'})}")
    for name, (ret, types, _) in table.items():
        up_ret, up_types, _ = upstream[name]
        if (ret, types) != (up_ret, up_types):
            fail(f"{name}: cblas.h signature {up_ret}({', '.join(up_types)}) differs from "
                 f"cblas_functions.inc {ret}({', '.join(types)})")
    f77 = parse_f77_h(cblas)
    subs = parse_sub_f(cblas)
    routines = [analyse(cblas, name, ret, types, enums, f77, subs) for name, (ret, types, _) in table.items()]

    blas = sorted(set().union(*(r.deps for r in routines)))
    blas_fn = {}
    for r in routines:
        for b in [r.col] + ([r.row] if r.has_layout else []):
            blas_fn[b["helper"]] = b["callee"]
    fortran = sorted({blas_fn.get(d, d) for d in blas})
    for r in routines:
        r.fdeps = sorted({blas_fn.get(d, d) for d in r.deps})
    lapack = set(re.findall(r"^BL_FR\((\w+)\)$", (tree / LAPACK_SLOTS).read_text(), re.M))
    if not lapack:
        fail(f"{LAPACK_SLOTS}: no LAPACK slots")
    clash = sorted(set(fortran) & lapack)
    if clash:
        fail(f"BLAS routines already in the LAPACK slots: {', '.join(clash)}")

    hpp = [header("fortran_blas.hpp", ["The Fortran BLAS routines the CBLAS Adapter calls, and their slots."],
                  ["Their slots in a Fortran table follow the LAPACK ones (lapacke_adapter.hpp,",
                   "FortranTable)."]),
           "#ifndef BLASIUS_CBLAS_ADAPTER_GENERATED_FORTRAN_BLAS_HPP\n",
           "#define BLASIUS_CBLAS_ADAPTER_GENERATED_FORTRAN_BLAS_HPP\n\n",
           "#include <array>\n#include <string_view>\n\n",
           "namespace blasius::cblas_adapter::blas {\n\n",
           "/** @brief Fortran BLAS routine names, sorted; the position is the routine's BLAS slot. */\n",
           f"inline constexpr std::array<std::string_view, {len(fortran)}> kNames{{\n"]
    hpp += [f"    \"{f}\",\n" for f in fortran]
    hpp.append("};\n\n")
    hpp.append("/** @brief Each routine's BLAS slot, by name: the wrappers index the table with these. */\n")
    hpp += [f"inline constexpr int {f} = {i};\n" for i, f in enumerate(fortran)]
    hpp.append("\n} // namespace blasius::cblas_adapter::blas\n\n#endif // BLASIUS_CBLAS_ADAPTER_GENERATED_FORTRAN_BLAS_HPP\n")
    generated_tree.write(tree / OUT / "fortran_blas.hpp", "".join(hpp))

    inc = [header("cblas_wrappers.inc", ["The CBLAS Adapter's wrappers, one per CBLAS routine, and the routine table."],
                  ["Included by cblas_adapter.cpp inside an anonymous namespace, after the",
                   "support code the wrappers use (cblas_adapter_support.hpp). Each wrapper is",
                   "a template on the CBLAS integer type and the provider's Fortran return",
                   "convention (ADR 0012), translated from netlib's C source for the routine."]),
           "\n"]
    inc.append("/** @brief CBLAS enum values (cblas.h), spelled here so no cblas.h is needed. */\n")
    inc += [f"constexpr int {k} = {v};\n" for k, v in sorted(enums.items(), key=lambda kv: kv[1])]
    inc.append("\n")
    for r in routines:
        inc += emit_wrapper(r, enums)
        inc.append("\n")
        if depends_on_returns(r):
            inc += emit_entry(r)
            inc.append("\n")
    inc.append("/** @brief Every routine the Adapter builds, in cblas_functions.inc order. */\n")
    inc.append(f"inline const std::array<RoutineRow, {len(routines)}>& routineRows() {{\n")
    inc.append(f"    static const std::array<RoutineRow, {len(routines)}> rows{{\n")
    for r in routines:
        target = f"{r.name}_entry" if depends_on_returns(r) else r.name
        lp = f"{target}<int>" if depends_on_returns(r) else f"{target}<int, Returns::Gnu>"
        ilp = f"{target}<long long>" if depends_on_returns(r) else f"{target}<long long, Returns::Gnu>"
        inc.append(f"        RoutineRow{{.name = \"{r.name}\", .deps = \"{' '.join(r.fdeps)}\", .lp64 = toEntry(&{lp}), .ilp64 = toEntry(&{ilp})}},\n")
    inc.append("    };\n    return rows;\n}\n")
    generated_tree.write(tree / OUT / "cblas_wrappers.inc", "".join(inc))
    print(f"{len(routines)} CBLAS routines over {len(fortran)} Fortran BLAS routines")
    return 0


if __name__ == "__main__":
    sys.exit(main())
