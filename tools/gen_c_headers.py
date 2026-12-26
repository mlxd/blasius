#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate BLASius's public C headers from the C++ declarations in include/blasius/abi/.

The C++ under include/blasius/abi/ is the single definition of BLASius's own C
API; the C headers are the interop surface derived from it. There are two
interchangeable generators, and both must print byte-identical text:

  - reflection: tools/gen_c_headers.cpp, a C++26 program built when the
    compiler supports static reflection (GCC 16 with -freflection). Preferred.
  - libclang: this script, which parses the same headers through libclang
    (pinned in the repo .venv). The fallback for every other compiler.

This script is also the one entry point for both: it runs the reflection
program when given one (--reflection-bin), libclang otherwise, then formats
each header with the pinned clang-format and writes it. --check-agree runs
both and fails unless the unformatted texts are byte-identical.

The mapping, which tools/gen_c_headers.cpp implements the same way:

  - abi/<x>.hpp gives blasius_<x>.h. Each C header holds, in source order,
    the enums, structs, aliases and constants declared in namespace
    `blasius::abi` in that file, and its global `extern "C"` functions.
    (Not `blasius` itself: the library's internal types live there.)
  - Names: `blasius::abi::<name>` is `blasius_<name>`; enumerator `<e>` of
    enum `<x>` is `BLASIUS_<X>_<E>`, a trailing `_` (which dodges a C++
    keyword: `auto_`) dropped. An override sits next to the C++ definition:
    `consteval const char* c_enumerator_prefix(<enum>)` replaces the
    `BLASIUS_<X>_` prefix, and `consteval const char* c_type(T <struct>::*)`
    spells every field of type T in that struct.
  - Types are read canonical: `long` is `int64_t`, `unsigned long` is
    `size_t`, `unsigned int` is `unsigned`. The 64-bit index alias
    `blasius_int64` (blasius_int.h) keeps its name, so a C Consumer's
    `BLASIUS_INT64` still respells it: both paths parse
    the abi headers with `BLASIUS_INT64` as `long long` and print `long
    long` as `blasius_int64`. An abi header never spells `long long` itself;
    this path rejects it. In the header that declares it, a
    struct alias prints as its name anywhere in a type, and a function-pointer
    alias as a whole parameter, field or return type.
  - A `constexpr int <name>` is the C constant
    `BLASIUS_<NAME>`, an enumerator of an anonymous enum (C11 has no
    constexpr).
  - Doc comments are copied from the C++ source: the `/**< */` comment after
    an enumerator or field, else the `/** */` block before a declaration.
    Ordinary comments are not doc comments and are not copied.
  - Under C++ the C header includes the abi header and spells the C names as
    aliases of the C++ types (`using blasius_status = ::blasius::abi::status;`)
    and each enumerator as a ::blasius::abi::c_enumerator constant, which
    converts to its enum and, as a C enumerator does, to `int`
    (abi/c_enumerator.hpp). C and C++ callers of the C header and the
    library all see one set of declarations. All of it is C++11.

  gen_c_headers.py [--reflection-bin EXE] [--out-dir DIR] [--cxx CXX]
  gen_c_headers.py --check-agree --reflection-bin EXE [--cxx CXX]

Run with the repo .venv's Python (it holds libclang and clang-format). The
output is deterministic.
"""

import argparse
import difflib
import re
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
INC = ROOT / "include" / "blasius"
ABI = INC / "abi"
# The headers, in a fixed order: abi/<x>.hpp gives blasius_<x>.h.
HEADERS = ("config", "gpu", "lapack_info", "provider_spec", "runtime", "sparse", "status", "types", "width")

BUILTINS = {
    "VOID": "void",
    "CHAR_S": "char",
    "CHAR_U": "char",
    "SCHAR": "signed char",
    "UCHAR": "unsigned char",
    "SHORT": "short",
    "USHORT": "unsigned short",
    "INT": "int",
    "UINT": "unsigned",
    "LONG": "int64_t",
    "ULONG": "size_t",
    "LONGLONG": "blasius_int64",  # only ever blasius_int64: see the module docstring
    "ULONGLONG": "unsigned long long",
    "FLOAT": "float",
    "DOUBLE": "double",
}


# ------------------------------------------------------------------ the model
# Both generators fill the same model and print it with the same rules.


@dataclass
class Item:
    """An enumerator or a struct field: its C text and its doc comment."""

    text: str
    doc: str = ""


@dataclass
class Decl:
    """One declaration of a header, at its source position."""

    line: int
    col: int
    kind: str  # "enum", "struct", "alias", "const", "function"
    c_name: str = ""
    cxx_name: str = ""  # qualified, for the C++ alias
    doc: str = ""
    text: str = ""  # alias: the typedef; function: the prototype
    items: list = field(default_factory=list)
    enumerators: list = field(default_factory=list)  # (C name, C++ name)


def strip_cxx_includes(src: str):
    """The abi header's includes, as the C header spells them: (system, local)."""
    system, local = [], []
    for m in re.finditer(r'^#include\s+([<"])([^>"]+)[>"]', src, re.M):
        name = m[2]
        if m[1] == "<":
            if not re.fullmatch(r"c[a-z]+", name):
                raise SystemExit(f"gen_c_headers: no C spelling for <{name}>")
            system.append(f"<{name[1:]}.h>")
        elif name.startswith("../"):
            local.append(f'"{name[3:]}"')
        elif name.endswith(".hpp"):
            local.append(f'"blasius_{name[:-4]}.h"')
        else:
            raise SystemExit(f'gen_c_headers: no C spelling for "{name}"')
    return system, local


def file_doc(stem: str, src: str) -> str:
    """The abi header's @file block, renamed for the C header."""
    for m in re.finditer(r"/\*\*.*?\*/", src, re.S):
        if "@file" in m[0]:
            return m[0].replace(f"@file abi/{stem}.hpp", f"@file blasius_{stem}.h", 1)
    raise SystemExit(f"gen_c_headers: abi/{stem}.hpp has no @file block")


def emit(stem: str, decls: list) -> str:
    """The C header for abi/<stem>.hpp, unformatted."""
    src = (ABI / f"{stem}.hpp").read_text()
    guard = f"BLASIUS_{stem.upper()}_H"
    system, local = strip_cxx_includes(src)
    out = ["/* SPDX-" "License-Identifier: Apache-2.0 */", file_doc(stem, src)]
    out.append(f"/* Generated from abi/{stem}.hpp by tools/gen_c_headers.py: do not edit (docs/DEVELOPMENT.md). */")
    out += [f"#ifndef {guard}", f"#define {guard}", ""]
    if system:
        out += [f"#include {h}" for h in system] + [""]
    if local:
        out += [f"#include {h}" for h in local] + [""]
    out += ["#ifdef __cplusplus"]
    if any(d.enumerators for d in decls):
        out.append('#include "abi/c_enumerator.hpp"')
    out += [f'#include "abi/{stem}.hpp"', ""]
    for d in decls:
        if d.kind == "const":
            out.append(f"constexpr int {d.c_name} = {d.cxx_name};")
        if d.kind in ("enum", "struct", "alias") and d.cxx_name:
            out.append(f"using {d.c_name} = {d.cxx_name};")
        for c, e in d.enumerators:
            out.append(f"constexpr ::blasius::abi::c_enumerator<{d.c_name}> {c}({d.c_name}::{e});")
    out += ["#else"]
    for d in decls:
        out.append("")
        if d.doc:
            out.append(d.doc)
        if d.kind in ("enum", "struct"):
            out.append(f"typedef {d.kind} {d.c_name} {{")
            for it in d.items:
                if it.doc.startswith("/**<"):
                    out.append(f"    {it.text} {it.doc}")
                elif it.doc:
                    out += [f"    {it.doc}", f"    {it.text}"]
                else:
                    out.append(f"    {it.text}")
            out.append(f"}} {d.c_name};")
        else:
            out.append(d.text)
    out += ["", "#endif", "", f"#endif /* {guard} */", ""]
    return "\n".join(out)


def c_int(v: int) -> str:
    """An enumerator value: decimal, or hex beyond 16 bits (`-0x42530000`), as a person writes a band."""
    return str(v) if abs(v) <= 0xFFFF else f"{'-' if v < 0 else ''}0x{abs(v):X}"


# --------------------------------------------------------- C type spelling
# A type is a tuple tree: ("leaf", spelling, const), ("ptr", inner, const),
# ("array", inner, n), ("fn", ret, [params]). Both generators build it.


def declarator(t, d: str) -> str:
    """C text declaring `d` (empty: abstract) with type `t`."""
    kind = t[0]
    if kind == "leaf":
        base = ("const " if t[2] else "") + t[1]
        return f"{base} {d}" if d else base
    if kind == "ptr":
        nd = "*" + (" const" if t[2] else "") + (f" {d}" if d else "")
        if t[1][0] in ("fn", "array"):
            nd = f"({nd})"
        return declarator(t[1], nd)
    if kind == "array":
        return declarator(t[1], f"{d}[{t[2]}]")
    params = ", ".join(declarator(p, "") for p in t[2]) or "void"
    return declarator(t[1], f"{d}({params})")


# ----------------------------------------------------------- libclang path


def compiler_include_dirs(cxx: str) -> list:
    """The C++ compiler's system include directories, so libclang finds <cstddef> without its own resource dir."""
    err = subprocess.run([cxx, "-xc++", "-E", "-v", "-"], input="", capture_output=True, text=True, check=True).stderr
    m = re.search(r"#include <\.\.\.> search starts here:\n(.*?)End of search list", err, re.S)
    return [ln.strip() for ln in m[1].splitlines() if ln.strip()] if m else []


class Libclang:
    """Reads the abi headers through libclang into the shared model."""

    def __init__(self, cxx: str):
        import clang.cindex as ci  # the pinned libclang in the repo .venv

        self.ci = ci
        unit = "".join(f'#include "abi/{s}.hpp"\n' for s in HEADERS)
        # BLASIUS_INT64: blasius_int64 arrives as `long long`, which prints as its name (module docstring).
        args = ["-x", "c++", "-std=c++20", f"-I{INC}", "-DBLASIUS_INT64=long long"] + [f"-isystem{d}" for d in compiler_include_dirs(cxx)]
        self.tu = ci.Index.create().parse("abi_unit.cpp", args=args, unsaved_files=[("abi_unit.cpp", unit)])
        errors = [str(d) for d in self.tu.diagnostics if d.severity >= ci.Diagnostic.Error]
        if errors:
            raise SystemExit("gen_c_headers: libclang:\n" + "\n".join(errors))
        self.prefix, self.ctype = {}, {}
        self.entities = []  # (stem, cursor), every declaration in an abi header
        self._walk(self.tu.cursor, [])
        # Aliases by canonical target, per header: (stem, is_fn_ptr, C name).
        self.aliases = {}
        for stem, c in self.entities:
            if c.kind == ci.CursorKind.TYPE_ALIAS_DECL:
                tgt = c.underlying_typedef_type.get_canonical()
                self.aliases.setdefault(tgt.spelling, []).append((stem, tgt.kind == ci.TypeKind.POINTER, f"blasius_{c.spelling}"))

    def _stem(self, c):
        f = c.location.file
        if f is None:
            return None
        p = Path(f.name).resolve()
        return p.stem if p.parent == ABI.resolve() else None

    def _walk(self, cur, ns):
        ci = self.ci
        for c in cur.get_children():
            k = c.kind
            if k == ci.CursorKind.NAMESPACE:
                self._walk(c, ns + [c.spelling])
            elif k == ci.CursorKind.LINKAGE_SPEC:
                self._walk(c, ns)
            elif self._stem(c) is None:
                continue
            elif k == ci.CursorKind.FUNCTION_DECL and ns:
                self._override(c)
            elif ns == ["blasius", "abi"] or (k == ci.CursorKind.FUNCTION_DECL and not ns):
                if k in (ci.CursorKind.ENUM_DECL, ci.CursorKind.STRUCT_DECL, ci.CursorKind.TYPE_ALIAS_DECL, ci.CursorKind.FUNCTION_DECL,
                         ci.CursorKind.VAR_DECL):
                    self.entities.append((self._stem(c), c))
                else:
                    raise SystemExit(f"gen_c_headers: {c.location}: {k} has no C form")

    def _override(self, c):
        """Read a `c_enumerator_prefix(E)` or `c_type(T S::*)` override; other namespace functions are not C API."""
        ci = self.ci
        if c.spelling not in ("c_enumerator_prefix", "c_type"):
            return
        lits = [t.spelling for t in c.get_tokens() if t.kind == ci.TokenKind.LITERAL and t.spelling.startswith('"')]
        args = list(c.get_arguments())
        if len(lits) != 1 or len(args) != 1:
            raise SystemExit(f"gen_c_headers: {c.location}: an override returns one string literal for one parameter")
        value = lits[0][1:-1]
        t = args[0].type.get_canonical()
        if c.spelling == "c_enumerator_prefix":
            self.prefix[t.spelling] = value
        else:
            if t.kind != ci.TypeKind.MEMBERPOINTER:
                raise SystemExit(f"gen_c_headers: {c.location}: c_type takes a pointer to member")
            self.ctype[(t.get_class_type().get_canonical().spelling, t.get_pointee().get_canonical().spelling)] = value

    def ctype_of(self, t, stem, top):
        """The type tree of libclang type `t`, read canonical."""
        ci = self.ci
        written = t
        t = t.get_canonical()
        const = t.is_const_qualified()
        if t.kind == ci.TypeKind.LONGLONG and written.get_declaration().spelling != "blasius_int64":
            raise SystemExit(f"gen_c_headers: `{written.spelling}`: spell a 64-bit index blasius_int64, not long long")
        if top:
            for s, fnptr, name in self.aliases.get(t.spelling, []):
                if fnptr and s == stem:
                    return ("leaf", name, const)
        k = t.kind
        if k == ci.TypeKind.POINTER:
            # The pointee as written, so the long long check above sees its alias.
            pointee = written.get_pointee() if written.kind == ci.TypeKind.POINTER else t.get_pointee()
            return ("ptr", self.ctype_of(pointee, stem, False), const)
        if k == ci.TypeKind.CONSTANTARRAY:
            return ("array", self.ctype_of(t.element_type, stem, False), t.element_count)
        if k in (ci.TypeKind.FUNCTIONPROTO, ci.TypeKind.FUNCTIONNOPROTO):
            return ("fn", self.ctype_of(t.get_result(), stem, False), [self.ctype_of(a, stem, False) for a in t.argument_types()])
        if k.name in BUILTINS:
            return ("leaf", BUILTINS[k.name], const)
        if k in (ci.TypeKind.ENUM, ci.TypeKind.RECORD):
            decl = t.get_declaration()
            unq = t.spelling.removeprefix("const ")
            if k == ci.TypeKind.RECORD:
                for s, fnptr, name in self.aliases.get(unq, []):
                    if not fnptr and s == stem:
                        return ("leaf", name, const)
            if unq == f"blasius::abi::{decl.spelling}":
                return ("leaf", f"blasius_{decl.spelling}", const)
        raise SystemExit(f"gen_c_headers: no C spelling for the type {t.spelling}")

    def model(self) -> dict:
        ci = self.ci
        out = {s: [] for s in HEADERS}
        for stem, c in self.entities:
            loc = c.location
            d = Decl(loc.line, loc.column, "", doc=c.raw_comment or "")
            name = c.spelling
            qual = c.type.get_canonical().spelling if c.kind != ci.CursorKind.FUNCTION_DECL else ""
            if c.kind == ci.CursorKind.ENUM_DECL:
                if not c.is_scoped_enum() or c.enum_type.get_canonical().kind != ci.TypeKind.INT:
                    raise SystemExit(f"gen_c_headers: {loc}: a C API enum is `enum class {name} : int`")
                d.kind, d.c_name, d.cxx_name = "enum", f"blasius_{name}", f"::{qual}"
                prefix = self.prefix.get(qual, f"BLASIUS_{name.upper()}_")
                for e in c.get_children():
                    if e.kind != ci.CursorKind.ENUM_CONSTANT_DECL:
                        continue
                    cn = prefix + e.spelling.rstrip("_").upper()
                    d.items.append(Item(f"{cn} = {c_int(e.enum_value)},", e.raw_comment or ""))
                    d.enumerators.append((cn, e.spelling))
            elif c.kind == ci.CursorKind.VAR_DECL:
                toks = [t.spelling for t in c.get_tokens()]
                if c.type.get_canonical().kind != ci.TypeKind.INT or "constexpr" not in toks or "=" not in toks:
                    raise SystemExit(f"gen_c_headers: {loc}: a C API constant is `constexpr int {name} = <integer>;`")
                init = "".join(toks[toks.index("=") + 1:]).rstrip(";")
                cn = f"BLASIUS_{name.upper()}"
                d.kind, d.c_name, d.cxx_name = "const", cn, "::" + "::".join(self._qual(c))
                d.text = f"enum {{ {cn} = {c_int(int(init, 0))} }};"
            elif c.kind == ci.CursorKind.STRUCT_DECL:
                if not c.is_definition():
                    continue  # an incomplete struct: its alias declares the C typedef
                d.kind, d.c_name, d.cxx_name = "struct", f"blasius_{name}", f"::{qual}"
                for f in c.get_children():
                    if f.kind != ci.CursorKind.FIELD_DECL:
                        continue
                    spelled = self.ctype.get((qual, f.type.get_canonical().spelling))
                    # The type as written: ctype_of() looks for the blasius_int64 alias.
                    t = ("leaf", spelled, False) if spelled else self.ctype_of(f.type, stem, True)
                    d.items.append(Item(declarator(t, f.spelling) + ";", f.raw_comment or ""))
            elif c.kind == ci.CursorKind.TYPE_ALIAS_DECL:
                tgt = c.underlying_typedef_type.get_canonical()
                d.kind, d.c_name = "alias", f"blasius_{name}"
                d.cxx_name = "::" + "::".join(self._qual(c))
                if tgt.kind == ci.TypeKind.RECORD:
                    d.text = f"typedef struct blasius_{tgt.get_declaration().spelling} {d.c_name};"
                else:
                    d.text = f"typedef {declarator(self.ctype_of(tgt, stem, False), d.c_name)};"
            else:
                d.kind = "function"
                params = ", ".join(declarator(self.ctype_of(a.type, stem, True), a.spelling) for a in c.get_arguments()) or "void"
                d.text = f"BLASIUS_API {declarator(self.ctype_of(c.result_type, stem, True), f'{name}({params})')};"
            out[stem].append(d)
        for s in out:
            out[s].sort(key=lambda d: (d.line, d.col))
        return out

    def _qual(self, c):
        parts = []
        while c is not None and c.kind != self.ci.CursorKind.TRANSLATION_UNIT:
            if c.kind != self.ci.CursorKind.LINKAGE_SPEC:
                parts.append(c.spelling)
            c = c.semantic_parent
        return parts[::-1]


def libclang_texts(cxx: str) -> dict:
    model = Libclang(cxx).model()
    return {f"blasius_{s}.h": emit(s, model[s]) for s in HEADERS}


# --------------------------------------------------------- reflection path


def reflection_texts(exe: Path) -> dict:
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([str(exe), str(ROOT), tmp], check=True)
        return {f"blasius_{s}.h": (Path(tmp) / f"blasius_{s}.h").read_text() for s in HEADERS}


# ----------------------------------------------------------------- driver


def clang_format(exe: str, name: str, text: str) -> str:
    return subprocess.run([exe, f"--assume-filename={INC / name}"], input=text, capture_output=True, text=True, check=True,
                          cwd=ROOT).stdout


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--reflection-bin", type=Path, help="the reflection generator (built from tools/gen_c_headers.cpp)")
    ap.add_argument("--check-agree", action="store_true", help="require byte-identical output from both paths")
    ap.add_argument("--out-dir", type=Path, default=INC, help="where to write the headers (default: include/blasius)")
    ap.add_argument("--cxx", default="c++", help="the C++ compiler whose system include directories libclang uses")
    ap.add_argument("--clang-format", default=str(Path(sys.executable).parent / "clang-format"), help="the pinned clang-format")
    args = ap.parse_args()

    if args.check_agree:
        if not args.reflection_bin:
            ap.error("--check-agree needs --reflection-bin")
        a, b = libclang_texts(args.cxx), reflection_texts(args.reflection_bin)
        bad = [n for n in a if a[n] != b[n]]
        for n in bad:
            sys.stderr.writelines(difflib.unified_diff(a[n].splitlines(True), b[n].splitlines(True), f"libclang/{n}", f"reflection/{n}"))
        print(f"gen_c_headers: {'paths differ: ' + ', '.join(bad) if bad else 'reflection and libclang agree'}")
        return 1 if bad else 0

    texts = reflection_texts(args.reflection_bin) if args.reflection_bin else libclang_texts(args.cxx)
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for name, text in texts.items():
        (args.out_dir / name).write_text(clang_format(args.clang_format, name, text))
    return 0


if __name__ == "__main__":
    sys.exit(main())
