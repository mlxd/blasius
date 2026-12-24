# SPDX-License-Identifier: Apache-2.0
"""One Fortran object linked twice: through BLASius and directly to a provider.

  through BLASius   the object, libblasius_fortran.a (or fortran64) and libblasius, with the
                    provider chosen by the environment
                    with --dropin, that directory's liblapack.so.3 and libblas.so.3 (or the 64-bit
                    ones) instead of the archive: what a program finds that was linked with -llapack
                    -lblas and never heard of BLASius
  directly          the object and the provider's own library, its undefined names moved to the
                    provider's spelling with objcopy, or on macOS, which has no objcopy, defined as
                    jumps to it (mach_o_jumps)

check_blas_testing.py and check_lapack_testing.py require the same output from both. That is the
criterion, not that every test inside passes: a provider has failures of its own (a sum accumulated
in another order, say), and they are the same ones in both.
"""

import ctypes
import os
import platform
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

SKIP_TAG = "BLASIUS_SKIP"
DARWIN = sys.platform == "darwin"
# dlopen takes this path, but no file is there: the library is in dyld's shared cache.
ACCELERATE = "/System/Library/Frameworks/Accelerate.framework/Accelerate"
# One thread everywhere: the reference programs' numbers depend on the order of a sum.
ENV = {
    "PATH": os.environ.get("PATH", ""), "OPENBLAS_NUM_THREADS": "1", "OMP_NUM_THREADS": "1",
    "MKL_THREADING_LAYER": "SEQUENTIAL", "VECLIB_MAXIMUM_THREADS": "1", "BLASIUS_CONFIG": "", "BLASIUS_LOG": "info",
    # A Gap would be served by the Shipped baseline, and the comparison would not say so.
    "BLASIUS_ON_MISSING": "abort",
}


def run(cmd, **kw) -> subprocess.CompletedProcess:
    p = subprocess.run([str(c) for c in cmd], text=True, errors="replace", capture_output=True, **kw)
    assert p.returncode == 0, f"{' '.join(str(c) for c in cmd)}\n{p.stdout}{p.stderr}"
    return p


def options(request) -> dict:
    """The command line's options, or a skip when the compiler or the provider is not here."""
    keys = ("fc", "cc", "objcopy", "nm", "width", "provider", "provider_lib", "baseline_lib", "blasius", "fortran_names", "work",
            "emulator", "dropin")
    opts = {k: request.config.getoption("--" + k.replace("_", "-")) for k in keys}
    if opts["fc"] and shutil.which(opts["fc"]) is None:
        pytest.skip(f"{SKIP_TAG}: no {opts['fc']}")
    if opts["provider"] == "accelerate":
        opts["provider_lib"] = ACCELERATE
    elif not opts["provider_lib"] or not Path(opts["provider_lib"]).exists():
        pytest.skip(f"{SKIP_TAG}: no {opts['width']} library for {opts['provider']} ({opts['provider_lib'] or 'none given'})")
    shutil.rmtree(opts["work"], ignore_errors=True)
    opts["work"].mkdir(parents=True)
    return opts


def integer_flags(width: str) -> list[str]:
    return ["-fdefault-integer-8"] if width == "ilp64" else []


def symbols(o: dict, library: Path, which: str) -> set[str]:
    """The names a library or program has for the loader, as C spells them: `defined` or `undefined` ones."""
    if DARWIN:
        flags = {"defined": "-gU", "undefined": "-gu"}[which]
        return set(re.findall(r"(?:^| )_(\S+)$", run([o["nm"], flags, library]).stdout, re.M))
    return set(re.findall(r" (\S+?)(?:@\S+)?$", run([o["nm"], "-D", f"--{which}-only", library]).stdout, re.M))


def direct_link(o: dict) -> tuple[str, list[str]]:
    """The provider's Fortran prefix, and the link line of a program that calls it directly."""
    lib = Path(o["provider_lib"]).resolve()
    if o["provider"] == "baseline":
        return f"blasius_{o['width']}_", [str(lib), f"-Wl,-rpath,{lib.parent}"]
    if o["provider"] in ("openblas", "reference"):
        return "", [str(lib), f"-Wl,-rpath,{lib.parent}"]
    # libmkl_rt returns COMPLEX the Intel way unless told otherwise; the gf layer is the one a
    # gfortran or Flang program links.
    version = lib.name.removeprefix("libmkl_rt")
    libs = [lib.parent / f"libmkl_{part}{version}" for part in (f"gf_{o['width']}", "sequential", "core")]
    return "", ["-Wl,--no-as-needed", *map(str, libs), f"-Wl,-rpath,{lib.parent}"]


def accelerate_name(o: dict, routine: str) -> str | None:
    """Accelerate's symbol for a routine, or None when it has none."""
    name = routine + ("$NEWLAPACK$ILP64" if o["width"] == "ilp64" else "$NEWLAPACK")
    return name if hasattr(ctypes.CDLL(ACCELERATE), name) else None


# COMPLEX comes back from Accelerate, and from a C_LAPACK baseline's ?LADIV, through a hidden first
# argument; a gfortran program wants it in registers.
HIDDEN_RESULT = """
struct {kind}_{name} {{ {kind} re, im; }};
void {name}_provider(struct {kind}_{name}*{more}) __asm__("_{target}");
struct {kind}_{name} {name}_({parameters}) {{
    struct {kind}_{name} result;
    {name}_provider(&result{arguments});
    return result;
}}
"""


def mach_o_jumps(o: dict, called: set[str]) -> tuple[str, list[str]]:
    """C source that defines the plain names as the provider's routines, and the libraries it needs.

    What Accelerate lacks is the Shipped baseline's, as it is through BLASius.
    """
    jump = {"x86_64": 'jmp *_{target}@GOTPCREL(%rip)',
            "arm64": 'adrp x16, _{target}@GOTPAGE\\nldr x16, [x16, _{target}@GOTPAGEOFF]\\nbr x16'}[platform.machine()]
    baseline = Path(o["baseline_lib"] or o["provider_lib"]).resolve()
    baseline_names = symbols(o, baseline, "defined")
    source = ""
    for name in sorted(called):
        target = accelerate_name(o, name) if o["provider"] == "accelerate" else None
        hidden = target is not None
        if target is None:
            spellings = [f"blasius_{o['width']}_{n}_" for n in (name.removesuffix("r") if name.endswith("gemmtr") else name, name)]
            target = next(n for n in spellings if n in baseline_names)
            hidden = name.endswith("ladiv")
        if hidden and re.fullmatch("[cz](dot[cu]|ladiv)", name):
            count = 2 if name.endswith("ladiv") else 5
            source += HIDDEN_RESULT.format(
                kind="float" if name[0] == "c" else "double", name=name, target=target, more=", const void*" * count,
                parameters=", ".join(f"const void* a{i}" for i in range(count)), arguments="".join(f", a{i}" for i in range(count)))
        else:
            source += f'__asm__(".text\\n.globl _{name}_\\n.p2align 4\\n_{name}_:\\n{jump.format(target=target)}");\n'
    links = [str(baseline), f"-Wl,-rpath,{baseline.parent}"]
    return source, [*links, "-Wl,-framework,Accelerate"] if o["provider"] == "accelerate" else links


def choice(o: dict) -> dict:
    """The environment that makes the provider Active."""
    key = f"BLASIUS_DENSE_{o['width'].upper()}_PROVIDER"
    if o["provider"] == "accelerate":  # with the Shipped baseline for the few routines it lacks
        return {key: "accelerate", "BLASIUS_ON_MISSING": "baseline"}
    if o["provider"] == "mkl":  # by word, for the preset's ILP64 names
        return {key: "mkl", "MKLROOT": str(Path(o["provider_lib"]).parent.parent)}
    if o["provider"] == "reference":
        return {key: o["provider_lib"] + ",cblas=adapter"}
    return {key: "shipped-baseline" if o["provider"] == "baseline" else o["provider_lib"]}


def link_both(o: dict, obj: Path, name: str) -> tuple[Path, Path, set[str]]:
    """The two programs (through BLASius, directly) and the routines the object calls."""
    work, lib = o["work"], o["blasius"]
    through = work / f"{name}.blasius"
    if o["dropin"]:
        libs = [o["dropin"] / f"lib{part}{'64' if o['width'] == 'ilp64' else ''}.so.3" for part in ("lapack", "blas")]
        run([o["fc"], obj, *libs, f"-Wl,-rpath,{o['dropin']}", f"-Wl,-rpath-link,{lib.parent}", "-o", through])
        undefined = run([o["nm"], "-D", "--undefined-only", through]).stdout
        plain = run([o["nm"], "-D", "--defined-only", *libs]).stdout
        called = set(re.findall(r"\bU ([a-z0-9_]+?)_$", undefined, re.M)) & set(re.findall(r" T ([a-z0-9_]+?)_$", plain, re.M))
    else:
        run([o["fc"], obj, o["fortran_names"], lib, f"-Wl,-rpath,{lib.parent}", "-o", through])
        # The names are the program's own business: none is left to the loader, none is exported.
        undefined = symbols(o, through, "undefined")
        tail = "_64_" if o["width"] == "ilp64" else "_"
        called = {m[1] for n in undefined if (m := re.fullmatch(rf"blasius_([a-z0-9_]+?){tail}", n))}
        plain = {n for n in undefined if re.fullmatch(r"[cdsz][a-z0-9]+_", n)}
        # A Mach-O program exports its own subroutines, so only the routines' names count.
        plain |= {f"{n}_" for n in called} & symbols(o, through, "defined")
        assert not plain, plain
    assert called, f"{name} calls no BLASius entry point:\n{undefined}"

    straight = work / f"{name}.direct"
    if DARWIN:
        source, link = mach_o_jumps(o, called)
        jumps = work / f"{name}.jumps.c"
        jumps.write_text(source)
        run([o["cc"], "-O1", "-c", jumps, "-o", jumps.with_suffix(".o")])
        run([o["fc"], obj, jumps.with_suffix(".o"), *link, "-o", straight])
        return through, straight, called

    prefix, link = direct_link(o)
    redefine = work / f"{name}.syms"
    # ?gemmt for ?gemmtr where the provider has it, as BLASius does; the reference has only ?gemmtr.
    spelling = "gemmtr" if o["provider"] == "reference" else "gemmt"
    renames = [f"{n}_ {prefix}{re.sub('gemmtr$', spelling, n)}_\n" for n in sorted(called)]
    # A provider that BLASius loads never sees the program's own XERBLA, so the direct link's must not
    # either: a provider that rejects a valid call (OpenBLAS 0.3.26's ?gemmt does) then reports it the
    # same way in both.
    if re.search(r" T xerbla_$", run([o["nm"], obj]).stdout, re.M):
        renames.append("xerbla_ program_xerbla_\n")
    redefine.write_text("".join(renames))
    direct_obj = work / f"{name}.direct.o"
    run([o["objcopy"], f"--redefine-syms={redefine}", obj, direct_obj])
    run([o["fc"], direct_obj, *link, "-o", straight])
    return through, straight, called


GAP = r"^blasius\[warning\]: Fortran routine '(\w+)' .*; served by the baseline provider "


def split_log(output: str) -> tuple[str, str]:
    """A program's output without BLASius's Info lines and its reports of a Gap, and those lines."""
    lines = output.splitlines()
    info = [line for line in lines if line.startswith("blasius[info]") or re.match(GAP, line)]
    return "\n".join(line for line in lines if line not in info), "\n".join(info)


def output_of(o: dict, exe: Path, data: str | None, cwd: Path, env: dict, timeout: int = 600) -> str:
    """Everything the program printed or wrote, without what differs between any two runs."""
    cwd.mkdir()
    p = subprocess.run([*shlex.split(o["emulator"]), exe], input=data, cwd=cwd, env=env, text=True, errors="replace",
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    files = [f"== {f.name}\n{f.read_text(errors='replace')}" for f in sorted(cwd.iterdir())]
    # The runtimes' own messages at a STOP or an error: addresses and paths.
    lines = [line for line in "\n".join([p.stdout, *files]).splitlines()
             if line.startswith("blasius[") or (str(exe.parent) not in line and not re.match(r"#\d+ ", line))]
    return "\n".join([f"exit {p.returncode}", *lines])


def assert_served(o: dict, log: str) -> None:
    """BLASius's log says that the library under test, and no other, served the calls."""
    served = re.search(rf"swapped {o['width']} from no provider to '([^']+)'", log)
    same = served and (served[1] == ACCELERATE if o["provider"] == "accelerate" else Path(served[1]).samefile(o["provider_lib"]))
    assert same, f"another provider served the calls:\n{log}"
    # Only accelerate runs with a Baseline provider (choice), and only for what it lacks.
    wrong = {name for name in re.findall(GAP, log, re.M) if o["provider"] != "accelerate" or accelerate_name(o, name)}
    assert not wrong, f"the baseline served what the provider has: {wrong}"
