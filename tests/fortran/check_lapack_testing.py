# SPDX-License-Identifier: Apache-2.0
"""Reference-LAPACK's TESTING programs through BLASius, against a direct link.

The LAPACK test drivers (xlintst?, xeigtst? and their relatives) are linked twice (links.py) and run
on every input file of the release; the two outputs must be the same, but for the times they report.

Two steps, a ctest fixture and its users (tests/fortran/CMakeLists.txt):

  -k build      compile the drivers for one compiler and width, and make one object of each: the
                driver, the parts of LIN/ or EIG/ it uses, and the test-matrix generators of MATGEN/,
                which BLASius has no names for. Everything but `main` is local to the object, so
                the driver's own XERBLA, ILAENV and XLAENV reach its own calls in both links and
                neither provider: linked directly, an ELF program would hand them to the library.
  -k same       link and run them for one provider: --drivers says which

As with the BLAS programs, the error-exit tests are off: they replace XERBLA. The input files
?ec.in have no switch for theirs, which report in both links that no error was detected.
"""

import re
import shutil
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import links
import pytest

ROOT = Path(__file__).resolve().parents[2]
ENUMERATE = ROOT / "ext" / "baseline" / "lapack" / "enumerate.cmake"
# The switch of the error-exit tests: named as such, or alone on the line after the threshold.
ERROR_EXITS = re.compile(r"^(?:T|\.TRUE\.)(?= +Put T to test the error exits)|(?<=Threshold for test ratios\n)T$", re.M)
# What a driver prints about time, and nothing else.
TIMES = re.compile(r"^.*(?:Total time used|seconds).*$\n?", re.M | re.I)


def manifest(testing: Path, work: Path) -> dict[str, list[str]]:
    """Reference-LAPACK's own lists of drivers, their sources and their input files."""
    out = work / "manifest.cmake"
    links.run(["cmake", f"-DTESTING_DIR={testing}", f"-DOUTPUT={out}", "-P", ENUMERATE])
    return {k: v.split(";") for k, v in re.findall(r'^set\(BLASIUS_LAPACK_(\w+) "([^"]*)"\)$', out.read_text(), re.M)}


def test_build(request, ref_lapack_dir):
    fc = request.config.getoption("--fc")
    if shutil.which(fc) is None:
        pytest.skip(f"{links.SKIP_TAG}: no {fc}")
    width = request.config.getoption("--width")
    objcopy = request.config.getoption("--objcopy")
    work = request.config.getoption("--programs")
    testing = ref_lapack_dir / "TESTING"
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    lists = manifest(testing, work)
    flags = ["-O1", "-w", *links.integer_flags(width)]

    def compile_one(source: str) -> Path:
        obj = work / "obj" / f"{source}.o"
        obj.parent.mkdir(parents=True, exist_ok=True)
        links.run([fc, *flags, "-c", testing / source, "-o", obj], cwd=obj.parent)
        return obj

    used = {s for d in lists["DRIVERS"] for s in lists[f"{d}_SOURCES"]}
    matgen = {f"MATGEN/{p.name}" for p in (testing / "MATGEN").glob("*.f")}
    with ThreadPoolExecutor(request.config.getoption("--jobs")) as pool:
        ordered = sorted(used | matgen)
        objects = dict(zip(ordered, pool.map(compile_one, ordered), strict=True))
    generators = work / "matgen.a"
    links.run([request.config.getoption("--ar"), "qcs", generators, *(objects[s] for s in sorted(matgen))])
    for driver in lists["DRIVERS"]:
        whole = work / f"{driver}.whole.o"
        # -d gives COMMON blocks their storage here, so that they can be local too. The C compiler
        # links: Flang's driver has no -r.
        parts = [objects[s] for s in dict.fromkeys(lists[f"{driver}_SOURCES"])]
        partial = [request.config.getoption("--cc"), "-r", "-nostdlib"]
        if links.DARWIN:  # its linker has no -d, and hides the COMMON blocks with the rest
            links.run([*partial, "-Wl,-exported_symbol,_main", "-o", work / f"{driver}.o", *parts, generators])
            continue
        links.run([*partial, "-Wl,-d", "-o", whole, *parts, generators])
        links.run([objcopy, "--keep-global-symbol=main", whole, work / f"{driver}.o"])
        whole.unlink()


def pytest_generate_tests(metafunc):
    if "run" in metafunc.fixturenames:
        wanted = (metafunc.config.getoption("--drivers") or "").split(",")
        path = metafunc.config.getoption("--programs") / "manifest.cmake"
        text = path.read_text() if path.is_file() else ""
        runs = re.search(r'BLASIUS_LAPACK_RUNS "([^"]*)"', text)
        pairs = [r.split("|") for r in runs[1].split(";")] if runs else []
        # One case that fails when there is nothing to run, where an empty list would count as skipped.
        chosen = [p for p in pairs if p[0] in wanted] or [("nothing", "to run")]
        metafunc.parametrize("run", chosen, ids="-".join)


@pytest.fixture(scope="module")
def o(request) -> dict:
    return links.options(request)


@pytest.fixture(scope="module")
def programs(o, request):
    """driver -> (through BLASius, directly, routines called), linked at the first use."""
    linked = {}

    def get(driver: str):
        if driver not in linked:
            linked[driver] = links.link_both(o, request.config.getoption("--programs") / f"{driver}.o", driver)
        return linked[driver]
    return get


def test_same_output_as_a_direct_link(run, o, programs, ref_lapack_dir, request):
    driver, file = run
    assert driver != "nothing", f"no runs of {request.config.getoption('--drivers')}: is -k build done?"
    through, straight, called = programs(driver)
    data = ERROR_EXITS.sub("F", (ref_lapack_dir / "TESTING" / file).read_text())
    if o["provider"] == "accelerate":
        # LIN/?LATTB swaps with an increment of 0, for which Accelerate's SSWAP and DSWAP end the
        # program, linked directly too. So the banded triangular routines of these types are left out.
        data = re.sub(r"^[SD]TB .*\n", "", data, flags=re.M)
    name = f"{driver}-{file}"
    want = links.output_of(o, straight, data, o["work"] / f"{name}.direct.run", links.ENV, 7200)
    got, log = links.split_log(links.output_of(o, through, data, o["work"] / f"{name}.blasius.run",
                                               {**links.ENV, **links.choice(o)}, 7200))
    links.assert_served(o, log)
    want, got = TIMES.sub("", want), TIMES.sub("", got)
    (o["work"] / f"{name}.direct.txt").write_text(want)
    (o["work"] / f"{name}.blasius.txt").write_text(got)
    assert re.search(r"End of tests|Test completed", want), want[-3000:]
    assert got == want
    print(f"{name}: {len(called)} routines called, {len(want.splitlines())} lines the same, "
          f"{len(re.findall('FAIL|SUSPECT|failed to pass', want))} lines of failures in both")
