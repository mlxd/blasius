#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate the BLASius provider presets and supported cells from the facts file.

Reads presets/providers.toml (hand-edited facts) and writes, into
presets/generated/ by default:

  provider_presets.hpp   constexpr C++ presets holding every fact
  cells.json             cells computed by the rules below
  registration_objects.cmake
                         one blasius_registration_object() call per preset and
                         width that has a static artifact (ADR 0003)
  registration/blasius_static_<preset>_<width>.c
                         the source of each prebuilt registration object: the
                         preset's word, width and Symbol mangling over
                         include/blasius/register_provider.h, which expands the
                         .inc routine lists

Needs stdlib Python >= 3.11 (tomllib). CMake finds the interpreter with
find_package(Python3 3.11 COMPONENTS Interpreter) behind BLASIUS_REGENERATE=ON
or BLASIUS_ENABLE_LINT=ON; other builds never need Python because the outputs
are committed. The output is byte-identical across Python versions: nothing
here depends on set or dict hash order, locale, or the platform's newline.

Usage: gen_presets.py [--facts PATH] [--output-dir DIR]
"""

import argparse
import json
import re
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_FACTS = ROOT / "presets" / "providers.toml"
DEFAULT_OUT = ROOT / "presets" / "generated"

SCHEMA_VERSION = 1

WIDTHS = ("lp64", "ilp64")
ARTIFACT_KINDS = ("shared", "static")
SUPPORT = ("supported", "pending")
LAPACKE = ("native", "adapter", "auto")
CBLAS = ("native", "adapter", "auto")
# Fortran return convention (ADR 0012): how Fortran-style functions return results.
FORTRAN_RETURNS = ("gnu", "intel", "f2c")
THREAD_CONTROL = ("none", "openblas", "mkl", "aocl", "accelerate", "openmp")
OPENMP_FAMILY = ("none", "gnu", "llvm", "intel")
PRIME = ("none", "cblas_ddot_n1")
INIT = ("none", "gotoblas_init")
# How a provider's two widths are told apart (ADR 0007 "Width selected by").
WIDTH_BY = ("soname", "file", "directory", "suffix")
# Discovery location kinds (ADR 0007 "One-word providers"), tried in the order a
# platform lists them; the first that finds a file wins.
LOCATION_KINDS = ("env", "dir", "keg", "binding", "loader", "libblasius")
# Keys each location kind takes besides kind / source / unverified, and whether required.
LOCATION_KEYS = {
    "env": {"var": True, "path": False},
    "dir": {"path": True},
    "keg": {"formula": True},
    "binding": {},
    "loader": {},
    "libblasius": {"path": True},
}
THREADING_PLACEHOLDER = "{threading}"

# Cell axes: platform x provider x width x Consumer reference kind x Binding mode.
CELL_WIDTHS = WIDTHS
KINDS = ("prefixed", "compat", "compat64", "override", "direct")
MODES = ("runtime-load", "dynamic-link", "static-link", "preload-named", "preload-global")

# Which widths each Consumer reference kind can hold (ADR 0002). `compat64` is the
# unsuffixed-ILP64 kind (unsuffixed names taking 64-bit integers), so it has ILP64
# cells only; its LP64 names are `compat`'s.
KIND_WIDTHS = {
    "prefixed": ("lp64", "ilp64"),
    "compat": ("lp64", "ilp64"),
    "compat64": ("ilp64",),
    "override": ("lp64", "ilp64"),
    "direct": ("lp64", "ilp64"),
}

# Pairs of Consumer reference kinds that can never share one link, with the rule that
# says why (ADR 0002). `compat` and `compat64` both define the unsuffixed names, with
# different integer widths. `libblasius_override` has LP64 standard names plus `_64`
# and no variant that serves unsuffixed 64-bit names, so it cannot serve a `compat64`
# Consumer; `override` x `ilp64` (its `_64` names) is an ordinary cell.
LINK_CONFLICTS = (
    ("compat", "compat64", "compat-compat64-exclusive"),
    ("override", "compat64", "override-no-unsuffixed-ilp64"),
)

# Rule ids and their one-line statements. These end up in cells.json.
RULES = {
    "no-width-on-platform": "the provider has no artifact for this width on this platform",
    "static-needs-archive": "static link needs a .a for this width (ADR 0003)",
    "needs-shared-artifact": "every mode except static link needs a shared artifact for this width",
    "compat-compat64-exclusive": "compat and compat64 never share a link (ADR 0002)",
    "override-no-unsuffixed-ilp64": "override has no variant serving unsuffixed 64-bit names, so it never shares a link with compat64 (ADR 0002)",
    "preload-global-not-apple": "preload global is not offered on Apple (ADR 0002)",
    "direct-needs-link-time-binding": "a direct Consumer binds standard names at link time: only static or dynamic link (Glossary: Bypass)",
    "mangled-bypass-needs-header": "a zero-cost Bypass onto a mangled provider needs the provider's own header",
}

PROVIDER_KEYS = {
    "word": str,
    "title": str,
    "support": str,
    "support_reason": str,
    "lapacke": str,
    "cblas": str,
    "fortran_returns": str,
    "thread_control": str,
    "openmp_family": str,
    "openmp_families": list,
    "one_object_both_widths": bool,
    "same_names_both_widths": bool,
    "mangled_header": bool,
    "prime": str,
    "layers": list,
    "init": str,
    "tested_version": str,
    "ci_install": str,
    "width_by": str,
    "threaded": str,
    "serial": str,
    "preload_runtime": bool,
    "serial_fallback": bool,
    "unverified": list,
}
REQUIRED_PROVIDER_KEYS = tuple(
    k
    for k in PROVIDER_KEYS
    if k not in ("support_reason", "unverified", "threaded", "serial", "preload_runtime", "serial_fallback", "layers")
)
PLATFORM_KEYS = {k: v for k, v in PROVIDER_KEYS.items() if k not in ("word", "title")}
PLATFORM_KEYS["discovery"] = list

ARTIFACT_KEYS = {
    "width": str,
    "kind": str,
    "platforms": list,
    "subdir": str,
    "files": list,
    "c_prefix": str,
    "c_suffix": str,
    "f_prefix": str,
    "f_suffix": str,
    "f_underscore": bool,
}
FLOOR_KEYS = {
    "component": str,
    "version": str,
    "platforms": list,
    "width": str,
    "artifact": str,
    "reason": str,
}
EXCLUSION_SCOPES = ("cell", "width-pair", "provider-pair")

# Keys an earlier schema had, with what replaced them. Naming one gives this
# message instead of "unknown key", so an old facts file says how to update it.
RETIRED_KEYS = {
    "ref": "a location's 'ref' is now 'source': public text saying how the location was "
    'established (a vendor-doc URL, "measured: ...", or a doc section)',
    "ticket": "'ticket' was dropped: 'reason' states the fact",
    "support_ticket": "'support_ticket' is now 'support_reason': why support is pending, in words",
}


class FactsError(Exception):
    pass


def fail(msg):
    raise FactsError(msg)


def reject_unknown(where, key, unknown_msg):
    if key in RETIRED_KEYS:
        fail(f"{where}: {RETIRED_KEYS[key]}")
    fail(f"{where}: {unknown_msg}")


def check_keys(where, table, allowed, required=()):
    for key, value in table.items():
        if key not in allowed:
            reject_unknown(where, key, f"unknown key '{key}'")
        if not isinstance(value, allowed[key]):
            fail(f"{where}: '{key}' must be {allowed[key].__name__}")
    for key in required:
        if key not in table:
            fail(f"{where}: missing '{key}'")


def check_enum(where, key, value, allowed):
    if value not in allowed:
        fail(f"{where}: '{key}' = {value!r} is not one of {', '.join(allowed)}")


def check_provider_values(where, table):
    if "support" in table:
        check_enum(where, "support", table["support"], SUPPORT)
    if "lapacke" in table:
        check_enum(where, "lapacke", table["lapacke"], LAPACKE)
    if "cblas" in table:
        check_enum(where, "cblas", table["cblas"], CBLAS)
    if "fortran_returns" in table:
        check_enum(where, "fortran_returns", table["fortran_returns"], FORTRAN_RETURNS)
    if "thread_control" in table:
        check_enum(where, "thread_control", table["thread_control"], THREAD_CONTROL)
    if "openmp_family" in table:
        check_enum(where, "openmp_family", table["openmp_family"], OPENMP_FAMILY)
    for fam in table.get("openmp_families", []):
        check_enum(where, "openmp_families", fam, OPENMP_FAMILY)
    if "prime" in table:
        check_enum(where, "prime", table["prime"], PRIME)
    for layer in table.get("layers", []):
        if not isinstance(layer, str) or not layer or "/" in layer:
            fail(f"{where}: 'layers' entries are non-empty file names, got {layer!r}")
    if "init" in table:
        check_enum(where, "init", table["init"], INIT)
    if "width_by" in table:
        check_enum(where, "width_by", table["width_by"], WIDTH_BY)
    if ("threaded" in table) != ("serial" in table):
        fail(f"{where}: 'threaded' and 'serial' come as a pair")


def check_discovery(where, locations):
    """Validate one platform's structured discovery list; return it normalised."""
    out = []
    for i, loc in enumerate(locations):
        lw = f"{where}.discovery[{i}]"
        if not isinstance(loc, dict):
            fail(f"{lw}: a location is an inline table {{ kind = ..., source = ... }}")
        kind = loc.get("kind")
        if kind not in LOCATION_KINDS:
            fail(f"{lw}: 'kind' = {kind!r} is not one of {', '.join(LOCATION_KINDS)}")
        allowed = {"kind": True, "source": True, "unverified": False} | LOCATION_KEYS[kind]
        for key in loc:
            if key not in allowed:
                reject_unknown(lw, key, f"'{key}' is not a key of a {kind} location")
        for key, required in LOCATION_KEYS[kind].items():
            if required and key not in loc:
                fail(f"{lw}: a {kind} location needs '{key}'")
        if not isinstance(loc.get("source"), str) or not loc["source"].strip():
            fail(f"{lw}: every location needs a 'source' saying how it was established")
        if not isinstance(loc.get("unverified", False), bool):
            fail(f"{lw}: 'unverified' must be bool")
        for key in ("var", "path", "formula"):
            if key in loc and (not isinstance(loc[key], str) or not loc[key]):
                fail(f"{lw}: '{key}' must be a non-empty string")
        if kind == "env" and not re.fullmatch(r"[A-Z_][A-Z0-9_]*", loc["var"]):
            fail(f"{lw}: '{loc['var']}' is not an environment variable name")
        if kind == "dir" and not (loc["path"].startswith("/") or loc["path"].startswith("~/")):
            fail(f"{lw}: a dir location is absolute or starts with ~/ (discovery never searches the current directory)")
        if kind in ("env", "libblasius") and loc.get("path", "").startswith("/"):
            fail(f"{lw}: a {kind} location's path is relative to it")
        if kind == "loader" and i + 1 != len(locations):
            fail(f"{lw}: the loader location comes last, since what it finds is known only at load")
        out.append(
            {
                "kind": kind,
                "name": loc.get("var", loc.get("formula", "")),
                "path": loc.get("path", ""),
                "source": loc["source"],
                "unverified": loc.get("unverified", False),
            }
        )
    return out


# ---------------------------------------------------------------------------
# Loading and resolving the facts
# ---------------------------------------------------------------------------


def load_facts(path):
    with open(path, "rb") as fh:
        raw = tomllib.load(fh)
    check_keys("top level", raw, {"schema_version": int, "platforms": dict, "providers": dict, "exclusions": list})
    if raw.get("schema_version") != SCHEMA_VERSION:
        fail(f"schema_version must be {SCHEMA_VERSION}")

    platforms = {}
    for pid, p in raw.get("platforms", {}).items():
        check_keys(f"platforms.{pid}", p, {"os": str, "arch": str}, ("os", "arch"))
        platforms[pid] = {"id": pid, "os": p["os"], "arch": p["arch"], "apple": p["os"] == "macos"}
    if not platforms:
        fail("no platforms")

    providers = []
    for prid, p in raw.get("providers", {}).items():
        providers.append(resolve_provider(prid, p, platforms))
    if not providers:
        fail("no providers")

    exclusions = [check_exclusion(i, e, platforms, providers) for i, e in enumerate(raw.get("exclusions", []))]
    return {"platforms": platforms, "providers": providers, "exclusions": exclusions}


def resolve_provider(prid, p, platforms):
    where = f"providers.{prid}"
    check_keys(where, p, dict(PROVIDER_KEYS, platforms=dict, artifacts=list, floors=list), REQUIRED_PROVIDER_KEYS)
    check_provider_values(where, p)
    if not re.fullmatch(r"[a-z][a-z0-9_]*", prid):
        fail(f"{where}: provider id must be snake_case")

    artifacts = []
    for i, a in enumerate(p.get("artifacts", [])):
        aw = f"{where}.artifacts[{i}]"
        check_keys(aw, a, ARTIFACT_KEYS, ("width", "kind", "files"))
        check_enum(aw, "width", a["width"], WIDTHS)
        check_enum(aw, "kind", a["kind"], ARTIFACT_KINDS)
        if not a["files"]:
            fail(f"{aw}: files must not be empty")
        for plat in a.get("platforms", []):
            if plat not in platforms:
                fail(f"{aw}: unknown platform '{plat}'")
        artifacts.append(
            {
                "width": a["width"],
                "kind": a["kind"],
                "platforms": list(a.get("platforms", [])),
                "subdir": a.get("subdir", ""),
                "files": list(a["files"]),
                "c_prefix": a.get("c_prefix", ""),
                "c_suffix": a.get("c_suffix", ""),
                "f_prefix": a.get("f_prefix", ""),
                "f_suffix": a.get("f_suffix", ""),
                "f_underscore": a.get("f_underscore", True),
            }
        )

    plats = {}
    for plat, over in p.get("platforms", {}).items():
        pw = f"{where}.platforms.{plat}"
        if plat not in platforms:
            fail(f"{pw}: unknown platform")
        check_keys(pw, over, PLATFORM_KEYS)
        check_provider_values(pw, over)
        facts = {k: v for k, v in p.items() if k in PROVIDER_KEYS and k not in ("word", "title")}
        facts.update({k: v for k, v in over.items() if k != "unverified"})
        facts["unverified"] = sorted(set(p.get("unverified", [])) | set(over.get("unverified", [])))
        facts["discovery"] = check_discovery(pw, over.get("discovery", []))
        facts.setdefault("support_reason", "")
        facts.setdefault("threaded", "")
        facts.setdefault("serial", "")
        facts.setdefault("preload_runtime", False)
        facts.setdefault("serial_fallback", False)
        facts.setdefault("layers", [])
        if facts["support"] == "pending" and not facts["support_reason"].strip():
            fail(f"{pw}: support = pending needs a support_reason")
        plats[plat] = facts
    if not plats:
        fail(f"{where}: no platforms")

    floors = []
    for i, f in enumerate(p.get("floors", [])):
        fw = f"{where}.floors[{i}]"
        check_keys(fw, f, FLOOR_KEYS, ("component", "version", "reason"))
        if not f["reason"].strip():
            fail(f"{fw}: empty reason")
        if "width" in f:
            check_enum(fw, "width", f["width"], WIDTHS)
        if "artifact" in f:
            check_enum(fw, "artifact", f["artifact"], ARTIFACT_KINDS)
        for plat in f.get("platforms", list(plats)):
            if plat not in plats:
                fail(f"{fw}: provider has no platform '{plat}'")
        floors.append(
            {
                "component": f["component"],
                "version": f["version"],
                "platforms": list(f.get("platforms", list(plats))),
                "width": f.get("width"),
                "artifact": f.get("artifact"),
                "reason": f["reason"],
            }
        )

    prov = {"id": prid, "word": p["word"], "title": p["title"], "platforms": plats, "artifacts": artifacts, "floors": floors}
    check_artifacts(prov)
    check_width_by(prov)
    check_threading(prov)
    return prov


def artifacts_for(prov, plat, width=None, kind=None):
    return [
        a
        for a in prov["artifacts"]
        if (not a["platforms"] or plat in a["platforms"])
        and (width is None or a["width"] == width)
        and (kind is None or a["kind"] == kind)
    ]


def check_artifacts(prov):
    """Cross-check the declared both-widths facts against the artifact data."""
    where = f"providers.{prov['id']}"
    derived_same = False
    derived_one = False
    for plat, facts in prov["platforms"].items():
        if not artifacts_for(prov, plat):
            fail(f"{where}.platforms.{plat}: no artifacts")
        lp = artifacts_for(prov, plat, "lp64", "shared")
        il = artifacts_for(prov, plat, "ilp64", "shared")
        for a in lp:
            for b in il:
                if (a["c_prefix"], a["c_suffix"]) == (b["c_prefix"], b["c_suffix"]):
                    derived_same = True
                if (a["subdir"], a["files"]) == (b["subdir"], b["files"]):
                    derived_one = True
    # Facts are read per platform but the declared value is provider-wide here.
    for plat, facts in prov["platforms"].items():
        if facts["same_names_both_widths"] != derived_same:
            fail(f"{where}: same_names_both_widths = {facts['same_names_both_widths']} but the shared artifacts say {derived_same}")
        if facts["one_object_both_widths"] != derived_one:
            fail(f"{where}: one_object_both_widths = {facts['one_object_both_widths']} but the shared artifacts say {derived_one}")


def check_width_by(prov):
    """`width_by` must describe what the shared artifacts actually do."""
    where = f"providers.{prov['id']}"
    for plat, facts in prov["platforms"].items():
        how = facts["width_by"]
        lp = artifacts_for(prov, plat, "lp64", "shared")
        il = artifacts_for(prov, plat, "ilp64", "shared")
        if not lp or not il:
            continue
        lp_files = {f for a in lp for f in a["files"]}
        il_files = {f for a in il for f in a["files"]}
        pw = f"{where}.platforms.{plat}"
        if how == "directory":
            if {a["subdir"] for a in lp} & {a["subdir"] for a in il} or not all(a["subdir"] for a in lp + il):
                fail(f"{pw}: width_by = directory needs a distinct subdir per width")
        elif how == "suffix":
            if lp_files != il_files:
                fail(f"{pw}: width_by = suffix needs the same files in both widths")
            if {a["c_suffix"] for a in lp} & {a["c_suffix"] for a in il}:
                fail(f"{pw}: width_by = suffix needs a distinct C suffix per width")
        elif lp_files & il_files:
            fail(f"{pw}: width_by = {how} needs different files per width")


def check_threading(prov):
    """A `{threading}` placeholder needs the provider's threaded / serial pair."""
    where = f"providers.{prov['id']}"
    for plat, facts in prov["platforms"].items():
        used = [loc["path"] for loc in facts["discovery"]]
        used += [x for a in artifacts_for(prov, plat, kind="shared") for x in a["files"] + [a["subdir"]]]
        if any(THREADING_PLACEHOLDER in u for u in used) and not (facts["threaded"] or facts["serial"]):
            fail(f"{where}.platforms.{plat}: {THREADING_PLACEHOLDER} is used but 'threaded' / 'serial' are not set")
    for a in prov["artifacts"]:
        if a["kind"] == "static" and any(THREADING_PLACEHOLDER in f for f in a["files"]):
            fail(f"{where}: static artifacts are not discovered, so they name their files literally")


def check_exclusion(i, e, platforms, providers):
    where = f"exclusions[{i}]"
    check_keys(where, e, {"id": str, "scope": str, "match": dict, "reason": str}, ("id", "scope", "match", "reason"))
    check_enum(where, "scope", e["scope"], EXCLUSION_SCOPES)
    if not e["reason"].strip():
        fail(f"{where}: empty reason")
    match = e["match"]
    if e["scope"] == "cell":
        axes = {"platform": platforms, "provider": [p["id"] for p in providers], "width": CELL_WIDTHS, "kind": KINDS, "mode": MODES}
        norm = {}
        for key, val in match.items():
            if key not in axes:
                fail(f"{where}: unknown cell axis '{key}'")
            vals = [val] if isinstance(val, str) else list(val)
            for v in vals:
                if v not in axes[key]:
                    fail(f"{where}: '{v}' is not a valid {key}")
            norm[key] = vals
        match = norm
    elif e["scope"] == "width-pair":
        if set(match) != {"same_names_both_widths"} or not isinstance(match["same_names_both_widths"], bool):
            fail(f"{where}: width-pair match must be {{ same_names_both_widths = <bool> }}")
    else:
        fams = match.get("families")
        if set(match) != {"families"} or not isinstance(fams, list) or len(fams) != 2:
            fail(f"{where}: provider-pair match must be {{ families = [a, b] }}")
        for fam in fams:
            check_enum(where, "families", fam, OPENMP_FAMILY)
    return {"id": e["id"], "scope": e["scope"], "match": match, "reason": e["reason"]}


# ---------------------------------------------------------------------------
# Rules: cells
# ---------------------------------------------------------------------------


def cell_id(plat, prov, width, kind, mode):
    return "/".join((plat, prov, width, kind, mode))


def evaluate_cell(facts, prov, plat, width, kind, mode):
    """Return (violated rule ids, requires, unverified) for one cell."""
    pw = "lp64" if width == "lp64" else "ilp64"
    used_kind = "static" if mode == "static-link" else "shared"
    pf = prov["platforms"][plat]
    apple = facts["platforms"][plat]["apple"]
    violated = []

    any_art = artifacts_for(prov, plat, pw)
    used = artifacts_for(prov, plat, pw, used_kind)
    if not any_art:
        violated.append("no-width-on-platform")
    elif not used:
        violated.append("static-needs-archive" if used_kind == "static" else "needs-shared-artifact")

    if mode == "preload-global" and apple:
        violated.append("preload-global-not-apple")
    if kind == "direct":
        if mode not in ("static-link", "dynamic-link"):
            violated.append("direct-needs-link-time-binding")
        elif used:
            plain = any(a["c_prefix"] == "" and a["c_suffix"] == "" for a in used)
            if not plain and not pf["mangled_header"]:
                violated.append("mangled-bypass-needs-header")

    requires = []
    for fl in prov["floors"]:
        if plat not in fl["platforms"]:
            continue
        if fl["width"] is not None and fl["width"] != pw:
            continue
        if fl["artifact"] is not None and fl["artifact"] != used_kind:
            continue
        requires.append(f"{fl['component']}>={fl['version']}")

    unv = set(pf["unverified"])
    unverified = (
        "artifacts" in unv
        or f"artifacts.{pw}" in unv
        or f"artifacts.{pw}.{used_kind}" in unv
        or (kind == "direct" and "mangled_header" in unv)
        or "support" in unv
    )
    return violated, sorted(set(requires)), unverified


def exclusion_matches(excl, plat, prov, width, kind, mode):
    cell = {"platform": plat, "provider": prov, "width": width, "kind": kind, "mode": mode}
    return all(cell[k] in vals for k, vals in excl["match"].items())


def conflicts_of(kind):
    """Kinds that cannot share a link with `kind`."""
    return sorted(b if a == kind else a for a, b, _ in LINK_CONFLICTS if kind in (a, b))


def compute_cells(facts):
    cells = []
    cell_exclusions = [e for e in facts["exclusions"] if e["scope"] == "cell"]
    for plat in facts["platforms"]:
        for prov in facts["providers"]:
            if plat not in prov["platforms"]:
                continue
            pf = prov["platforms"][plat]
            for kind in KINDS:
                for width in KIND_WIDTHS[kind]:
                    for mode in MODES:
                        violated, requires, unverified = evaluate_cell(facts, prov, plat, width, kind, mode)
                        cell = {
                            "id": cell_id(plat, prov["id"], width, kind, mode),
                            "platform": plat,
                            "provider": prov["id"],
                            "width": width,
                            "kind": kind,
                            "mode": mode,
                        }
                        excl = [e for e in cell_exclusions if exclusion_matches(e, plat, prov["id"], width, kind, mode)]
                        if violated:
                            cell["status"] = "unsupported"
                            cell["rules"] = violated
                        elif excl:
                            cell["status"] = "excluded"
                            cell["exclusion"] = excl[0]["id"]
                        elif pf["support"] == "pending":
                            cell["status"] = "pending"
                            cell["support_reason"] = pf["support_reason"]
                        else:
                            cell["status"] = "supported"
                        if cell["status"] in ("supported", "pending", "excluded"):
                            if requires:
                                cell["requires"] = requires
                            if unverified:
                                cell["unverified"] = True
                        if conflicts_of(kind):
                            cell["conflicts_with"] = conflicts_of(kind)
                        cells.append(cell)
    return cells


def compute_refusals(facts):
    out = []
    for e in facts["exclusions"]:
        if e["scope"] == "cell":
            continue
        applies = {}
        for plat in facts["platforms"]:
            here = [p for p in facts["providers"] if plat in p["platforms"]]
            if e["scope"] == "width-pair":
                want = e["match"]["same_names_both_widths"]
                hit = [p["id"] for p in here if p["platforms"][plat]["same_names_both_widths"] == want]
                if hit:
                    applies[plat] = hit
            else:
                a, b = e["match"]["families"]
                pairs = []
                for i, p in enumerate(here):
                    for q in here[i + 1 :]:
                        fp = p["platforms"][plat]["openmp_families"]
                        fq = q["platforms"][plat]["openmp_families"]
                        if (a in fp and b in fq) or (b in fp and a in fq):
                            pairs.append(sorted([p["id"], q["id"]]))
                if pairs:
                    applies[plat] = pairs
        out.append(
            {
                "id": e["id"],
                "scope": e["scope"],
                "reason": e["reason"],
                "match": e["match"],
                "applies": applies,
            }
        )
    return out


def jdump(obj):
    return json.dumps(obj, sort_keys=True, ensure_ascii=True, separators=(",", ":"))


def emit_cells_json(facts):
    cells = compute_cells(facts)
    counts = {}
    for c in cells:
        counts[c["status"]] = counts.get(c["status"], 0) + 1
    by_status = {s: [c["id"] for c in cells if c["status"] == s] for s in ("supported", "pending")}

    lines = ["{"]
    lines.append('"spdx":"Apache-2.0",')
    lines.append('"generator":"tools/gen_presets.py from presets/providers.toml; do not edit",')
    lines.append(f'"schema_version":{SCHEMA_VERSION},')
    lines.append(f'"axes":{jdump({"platform": list(facts["platforms"]), "provider": [p["id"] for p in facts["providers"]], "width": list(CELL_WIDTHS), "kind": list(KINDS), "mode": list(MODES)})},')
    lines.append(f'"rules":{jdump(RULES)},')
    lines.append(f'"link_conflicts":{jdump([{"kinds": [a, b], "rule": r} for a, b, r in LINK_CONFLICTS])},')
    lines.append(f'"refusals":{jdump(compute_refusals(facts))},')
    lines.append(f'"counts":{jdump(counts)},')
    lines.append(f'"supported":{jdump(by_status["supported"])},')
    lines.append(f'"pending":{jdump(by_status["pending"])},')
    # Keyed by id so string(JSON ... GET cells <id>) is one lookup. Each id spells its
    # axes: platform/provider/width/kind/mode.
    lines.append('"cells":{')
    for i, c in enumerate(cells):
        body = {k: v for k, v in c.items() if k != "id"}
        lines.append(f"{json.dumps(c['id'])}:{jdump(body)}" + ("," if i + 1 < len(cells) else ""))
    lines.append("}")
    lines.append("}")
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# Registration objects (static link, ADR 0003)
# ---------------------------------------------------------------------------

# A C prefix is pasted in front of a routine name and a suffix after it, so both
# must be identifier pieces (Accelerate's `$NEWLAPACK` has no static artifact).
C_PREFIX_RE = r"(?:[A-Za-z_][A-Za-z0-9_]*)?"
C_SUFFIX_RE = r"[A-Za-z0-9_]*"


def registration_objects(facts):
    """One registration object per preset and width with a static artifact on
    some platform, with the platforms it is built for. The object holds the C
    Symbol mangling of the static artifact, so every platform's static
    artifacts for one preset and width must share it."""
    objects = []
    for prov in facts["providers"]:
        for width in WIDTHS:
            obj = None
            for plat in facts["platforms"]:
                if plat not in prov["platforms"]:
                    continue
                arts = artifacts_for(prov, plat, width, "static")
                if not arts:
                    continue
                where = f"providers.{prov['id']} {width} static on {plat}"
                manglings = sorted({(a["c_prefix"], a["c_suffix"]) for a in arts})
                if len(manglings) > 1:
                    fail(f"{where}: static artifacts with different C manglings cannot share one registration object")
                prefix, suffix = manglings[0]
                if not re.fullmatch(C_PREFIX_RE, prefix) or not re.fullmatch(C_SUFFIX_RE, suffix):
                    fail(f"{where}: c_prefix '{prefix}' / c_suffix '{suffix}' cannot be pasted into a C identifier")
                if obj is None:
                    obj = {"id": prov["id"], "word": prov["word"], "width": width, "prefix": prefix, "suffix": suffix, "platforms": []}
                    objects.append(obj)
                elif (obj["prefix"], obj["suffix"]) != (prefix, suffix):
                    fail(f"{where}: static C mangling differs from another platform's")
                obj["platforms"].append(plat)
    return objects


def registration_name(obj):
    return f"blasius_static_{obj['id']}_{obj['width']}"


def emit_registration_source(obj):
    width = "BLASIUS_WIDTH_ILP64" if obj["width"] == "ilp64" else "BLASIUS_WIDTH_LP64"
    lines = [
        "/* SPDX-" "License-Identifier: Apache-2.0 */",
        "/**",
        f" * @file {registration_name(obj)}.c",
        f" * @brief Prebuilt registration object for {obj['word']} {obj['width']} (static link, ADR 0003).",
        " *",
        " * GENERATED by tools/gen_presets.py from presets/providers.toml. Do not edit.",
        " * Regenerate with -DBLASIUS_REGENERATE=ON (Python >= 3.11).",
        " *",
        f" * CMake target BLASius::static_{obj['id']}_{obj['width']}, installed as",
        f" * {registration_name(obj)}.o. Link it with the provider archive linked",
        " * whole-archive; it makes the provider available by name and never Active.",
        f" * Platforms with a static artifact: {', '.join(obj['platforms'])}.",
        " */",
        f"#define BLASIUS_PROVIDER_NAME {json.dumps(obj['word'])}",
        f"#define BLASIUS_PROVIDER_WIDTH {width}",
        f"#define BLASIUS_PROVIDER_PREFIX {obj['prefix']}".rstrip(),
        f"#define BLASIUS_PROVIDER_SUFFIX {obj['suffix']}".rstrip(),
        '#include "blasius/register_provider.h"',
    ]
    return "\n".join(lines) + "\n"


def emit_registration_cmake(objects):
    lines = [
        "# SPDX-" "License-Identifier: Apache-2.0",
        "#",
        "# GENERATED by tools/gen_presets.py from presets/providers.toml. Do not edit.",
        "# Regenerate with -DBLASIUS_REGENERATE=ON (Python >= 3.11).",
        "#",
        "# One prebuilt registration object per preset and width that has a static",
        "# artifact (ADR 0003): blasius_registration_object(<preset> <width> <source>",
        "# PLATFORMS <platform>...), the platforms it is built for. The caller defines",
        "# the function (src/registration/CMakeLists.txt).",
        "",
    ]
    for obj in objects:
        lines.append(
            f"blasius_registration_object({obj['id']} {obj['width']} registration/{registration_name(obj)}.c "
            f"PLATFORMS {' '.join(obj['platforms'])})"
        )
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# C++ preset header
# ---------------------------------------------------------------------------


def camel(s):
    return "".join(part.capitalize() for part in re.split(r"[-_]", s))


def cstr(s):
    return json.dumps(s, ensure_ascii=True)


def cbool(b):
    return "true" if b else "false"


class Header:
    def __init__(self):
        self.detail = []
        self.counter = 0

    def sv_array(self, items, hint):
        """Emit a backing array, return the span expression."""
        if not items:
            return "{}"
        self.counter += 1
        name = f"k{hint}{self.counter}"
        body = ", ".join(cstr(x) for x in items)
        self.detail.append(f"inline constexpr std::string_view {name}[] = {{{body}}};")
        return f"detail::{name}"

    def location_array(self, locations, hint):
        """Emit a backing array of discovery locations, return the span expression."""
        if not locations:
            return "{}"
        self.counter += 1
        name = f"k{hint}{self.counter}"
        rows = [
            "{"
            + ", ".join(
                [f"LocationKind::{camel(loc['kind'])}", cstr(loc["name"]), cstr(loc["path"]), cstr(loc["source"]), cbool(loc["unverified"])]
            )
            + "}"
            for loc in locations
        ]
        self.detail.append(f"inline constexpr Location {name}[] = {{{', '.join(rows)}}};")
        return f"detail::{name}"

    def enum_array(self, enum, items, hint):
        if not items:
            return "{}"
        self.counter += 1
        name = f"k{hint}{self.counter}"
        body = ", ".join(f"{enum}::{camel(x)}" for x in items)
        self.detail.append(f"inline constexpr {enum} {name}[] = {{{body}}};")
        return f"detail::{name}"


def emit_header(facts):
    h = Header()
    plats = list(facts["platforms"])
    provs = facts["providers"]

    # Facts rows (provider x platform).
    fact_rows = []
    artifact_rows = []
    floor_rows = []
    for prov in provs:
        pe = f"Provider::{camel(prov['id'])}"
        for plat in plats:
            if plat not in prov["platforms"]:
                continue
            f = prov["platforms"][plat]
            pl = f"Platform::{camel(plat)}"
            disc = h.location_array(f["discovery"], "Discovery")
            unv = h.sv_array(f["unverified"], "Unverified")
            fams = h.enum_array("OpenMpFamily", f["openmp_families"], "Families")
            layers = h.sv_array(f["layers"], "Layers")
            fact_rows.append(
                "    {"
                + ", ".join(
                    [
                        pe,
                        pl,
                        f"Support::{camel(f['support'])}",
                        cstr(f["support_reason"]),
                        f"Lapacke::{camel(f['lapacke'])}",
                        f"Cblas::{camel(f['cblas'])}",
                        f"FortranReturns::{camel(f['fortran_returns'])}",
                        f"ThreadControl::{camel(f['thread_control'])}",
                        f"OpenMpFamily::{camel(f['openmp_family'])}",
                        fams,
                        cbool(f["one_object_both_widths"]),
                        cbool(f["same_names_both_widths"]),
                        cbool(f["mangled_header"]),
                        f"PrimeHook::{camel(f['prime'])}",
                        layers,
                        f"InitHook::{camel(f['init'])}",
                        cstr(f["tested_version"]),
                        cstr(f["ci_install"]),
                        disc,
                        f"WidthBy::{camel(f['width_by'])}",
                        cstr(f["threaded"]),
                        cstr(f["serial"]),
                        cbool(f["preload_runtime"]),
                        cbool(f["serial_fallback"]),
                        unv,
                    ]
                )
                + "},"
            )
            for a in artifacts_for(prov, plat):
                files = h.sv_array(a["files"], "Files")
                artifact_rows.append(
                    "    {"
                    + ", ".join(
                        [
                            pe,
                            pl,
                            f"Width::{camel(a['width'])}",
                            f"ArtifactKind::{camel(a['kind'])}",
                            cstr(a["subdir"]),
                            files,
                            "{" + ", ".join([cstr(a["c_prefix"]), cstr(a["c_suffix"]), cstr(a["f_prefix"]), cstr(a["f_suffix"]), cbool(a["f_underscore"])]) + "}",
                        ]
                    )
                    + "},"
                )
        for fl in prov["floors"]:
            for plat in fl["platforms"]:
                width = f"Width::{camel(fl['width'])}" if fl["width"] else "std::nullopt"
                kind = f"ArtifactKind::{camel(fl['artifact'])}" if fl["artifact"] else "std::nullopt"
                floor_rows.append(
                    "    {"
                    + ", ".join(
                        [pe, f"Platform::{camel(plat)}", width, kind, cstr(fl["component"]), cstr(fl["version"]), cstr(fl["reason"])]
                    )
                    + "},"
                )

    out = []
    w = out.append
    # The licence tag is split so `reuse lint` reads only this file's own tag.
    w("// SPDX-" "License-Identifier: Apache-2.0")
    w("/**")
    w(" * @file provider_presets.hpp")
    w(" * @brief Provider facts as constexpr data.")
    w(" *")
    w(" * GENERATED by tools/gen_presets.py from presets/providers.toml. Do not edit.")
    w(" * Regenerate with -DBLASIUS_REGENERATE=ON (Python >= 3.11).")
    w(" *")
    w(" * The configuration resolver fills a provider word from them, and discovery")
    w(" * (src/providers/discovery.hpp) finds a word's library from `discovery`.")
    w(" *")
    w(" * Symbol mangling:")
    w(" *   C symbol       = c_prefix + name + c_suffix")
    w(" *   Fortran symbol = f_prefix + name + (f_underscore ? \"_\" : \"\") + f_suffix")
    w(" *")
    w(" * Discovery (ADR 0007): a platform's locations are tried in order and the first")
    w(" * that holds a file of the artifact wins. A file or directory name may be a glob,")
    w(" * where the highest version wins, and may hold {threading}, replaced by the")
    w(" * provider's `threaded` or, under threading=serial, `serial` text.")
    w(" */")
    w("#pragma once")
    w("#include <cstddef>")
    w("#include <optional>")
    w("#include <span>")
    w("#include <string_view>")
    w("")
    w("namespace blasius::presets {")
    w("")
    w("/** @brief The platforms cells are computed for (`[platforms.<id>]`). */")
    w("enum class Platform : unsigned char { " + ", ".join(camel(p) for p in plats) + " };")
    w("/** @brief An index width: LP64 (32-bit integers) or ILP64 (64-bit). */")
    w("enum class Width : unsigned char { Lp64, Ilp64 };")
    w("/** @brief A shared library, or a static archive for a static link (ADR 0003). */")
    w("enum class ArtifactKind : unsigned char { Shared, Static };")
    w("/** @brief Supported, or Pending: not yet, with the reason in `support_reason`. */")
    w("enum class Support : unsigned char { Supported, Pending };")
    w("/** @brief The provider's default `lapacke` field: native LAPACKE only, the LAPACKE Adapter only, or per routine native, then Adapter, then Gap. */")
    w("enum class Lapacke : unsigned char { " + ", ".join(camel(x) for x in LAPACKE) + " };")
    w("/** @brief The provider's default `cblas` field (ADR 0012): native CBLAS only, the CBLAS Adapter only, or per routine native, then Adapter, then Gap. */")
    w("enum class Cblas : unsigned char { " + ", ".join(camel(x) for x in CBLAS) + " };")
    w("/** @brief How the provider's Fortran-style functions return REAL and COMPLEX results (ADR 0012); never probed. */")
    w("enum class FortranReturns : unsigned char { " + ", ".join(camel(x) for x in FORTRAN_RETURNS) + " };")
    w("/** @brief Which thread-count API the provider answers to, if any. */")
    w("enum class ThreadControl : unsigned char { " + ", ".join(camel(x) for x in THREAD_CONTROL) + " };")
    w("/** @brief The OpenMP runtime family a provider build links (None: no OpenMP). */")
    w("enum class OpenMpFamily : unsigned char { " + ", ".join(camel(x) for x in OPENMP_FAMILY) + " };")
    w("/** @brief The call the Swap makes before rebinding, so a provider that loads its layers lazily has them (MKL). */")
    w("enum class PrimeHook : unsigned char { " + ", ".join(camel(x) for x in PRIME) + " };")
    w("/** @brief The provider's own initialiser the Swap calls after rebinding (OpenBLAS). */")
    w("enum class InitHook : unsigned char { " + ", ".join(camel(x) for x in INIT) + " };")
    w("/** @brief Every provider in providers.toml, by id. */")
    w("enum class Provider : unsigned char { " + ", ".join(camel(p["id"]) for p in provs) + " };")
    w("/** @brief How a provider's two widths are told apart (ADR 0007 \"Width selected by\"). */")
    w("enum class WidthBy : unsigned char { " + ", ".join(camel(x) for x in WIDTH_BY) + " };")
    w("/** @brief The kinds of discovery location; see Location. */")
    w("enum class LocationKind : unsigned char { " + ", ".join(camel(x) for x in LOCATION_KINDS) + " };")
    w("")
    w("/**")
    w(" * @brief One place discovery looks for a provider's library.")
    w(" *")
    w(" *   Env         $<name>/<path>: a vendor environment variable naming a directory")
    w(" *   Dir         <path>: a standard install directory, absolute or under ~/; globs allowed")
    w(" *   Keg         the Homebrew keg of formula <name> (<brew prefix>/opt/<name>/lib)")
    w(" *   Binding     the lib dir BLASius's Python package hands in for the word")
    w(" *   Loader      each artifact file name with no glob, handed to dlopen as it is")
    w(" *   Libblasius  <directory of libblasius>/<path> (the Shipped baseline)")
    w(" */")
    w("struct Location {")
    w("    LocationKind kind;       /**< which kind of place */")
    w("    std::string_view name;   /**< the variable (Env) or formula (Keg); empty otherwise */")
    w("    std::string_view path;   /**< the path under it, or the directory (Dir) */")
    w("    std::string_view source; /**< how it was established: a vendor-doc URL, a measurement or a doc section */")
    w("    bool unverified;         /**< nothing established it: general knowledge only */")
    w("};")
    w("")
    w("/** @brief One provider's names for a width. See the mangling rule in the file comment. */")
    w("struct Mangling {")
    w("    std::string_view c_prefix; /**< before a C name (`scipy_`) */")
    w("    std::string_view c_suffix; /**< after a C name (`64_`) */")
    w("    std::string_view f_prefix; /**< before a Fortran name */")
    w("    std::string_view f_suffix; /**< after a Fortran name and its underscore */")
    w("    bool f_underscore;         /**< a Fortran name takes the trailing `_` */")
    w("};")
    w("")
    w("/** @brief One shared or static artifact variant for a provider, platform and width. */")
    w("struct Artifact {")
    w("    Provider provider;                       /**< whose artifact */")
    w("    Platform platform;                       /**< where it exists */")
    w("    Width width;                             /**< its index width */")
    w("    ArtifactKind kind;                       /**< shared library or static archive */")
    w("    std::string_view subdir;                 /**< tried inside a location before the files; may be empty */")
    w("    std::span<const std::string_view> files; /**< file names, tried in order; may be globs */")
    w("    Mangling mangling;                       /**< the names it exports */")
    w("};")
    w("")
    w("/** @brief A version floor that becomes a cell's `requires`. */")
    w("struct Floor {")
    w("    Provider provider;                    /**< the provider it applies to */")
    w("    Platform platform;                    /**< the platform it applies to */")
    w("    std::optional<Width> width;           /**< one width only, or both */")
    w("    std::optional<ArtifactKind> artifact; /**< one artifact kind only, or both */")
    w("    std::string_view component;           /**< what needs the version (`libgfortran`) */")
    w("    std::string_view version;             /**< the lowest version that works */")
    w("    std::string_view reason;              /**< why older versions do not work */")
    w("};")
    w("")
    w("/**")
    w(" * @brief Everything about one provider on one platform.")
    w(" *")
    w(" * `unverified` names facts that no measurement or vendor documentation established.")
    w(" */")
    w("struct ProviderFacts {")
    w("    Provider provider;                              /**< the provider */")
    w("    Platform platform;                              /**< the platform */")
    w("    Support support;                                /**< supported here, or pending */")
    w("    std::string_view support_reason;                /**< why a Pending cell is not supported yet */")
    w("    Lapacke lapacke;                                /**< default `lapacke` field */")
    w("    Cblas cblas;                                    /**< default `cblas` field (ADR 0012) */")
    w("    FortranReturns fortran_returns;                 /**< Fortran return convention (ADR 0012) */")
    w("    ThreadControl thread_control;                   /**< the thread-count API it answers to */")
    w("    OpenMpFamily openmp_family;                     /**< the OpenMP family of the preset build */")
    w("    std::span<const OpenMpFamily> openmp_families;  /**< every family its builds are known to use */")
    w("    bool one_object_both_widths;                    /**< one shared object serves both widths */")
    w("    bool same_names_both_widths;                    /**< both widths export the same C names */")
    w("    bool mangled_header;                            /**< it ships a header for its mangled names */")
    w("    PrimeHook prime;                                /**< the call made before rebinding */")
    w("    std::span<const std::string_view> layers;       /**< file names (globs) of the layers it loads itself: owned by rebinding (docs/PROVIDERS.md 1.3) */")
    w("    InitHook init;                                  /**< the initialiser called after rebinding */")
    w("    std::string_view tested_version;                /**< the version the facts were checked on */")
    w("    std::string_view ci_install;                    /**< how a test machine installs it */")
    w("    std::span<const Location> discovery;            /**< where discovery looks, in order */")
    w("    WidthBy width_by;                               /**< how its two widths are told apart */")
    w("    std::string_view threaded;                      /**< {threading} by default */")
    w("    std::string_view serial;                        /**< {threading} under threading=serial */")
    w("    bool preload_runtime;                           /**< its threaded file has no DT_NEEDED on its OpenMP runtime: preload it */")
    w("    bool serial_fallback;                           /**< a threaded file that cannot get its runtime falls back to the serial file */")
    w("    std::span<const std::string_view> unverified;   /**< the facts nothing established */")
    w("};")
    w("")
    w("/** @brief A provider's names: its id in providers.toml, its one-word name and its title. */")
    w("struct ProviderInfo {")
    w("    Provider provider;      /**< the enumerator */")
    w("    std::string_view id;    /**< the id in providers.toml (`shipped_baseline`) */")
    w("    std::string_view word;  /**< the one-word name configuration uses (`openblas`) */")
    w("    std::string_view title; /**< a human-readable name */")
    w("};")
    w("")
    w("/** @brief The arrays the rows below point into (file lists, discovery locations, ...). */")
    w("namespace detail {")
    out.extend(h.detail)
    w("} // namespace detail")
    w("")
    w("/** @brief Every provider's names. */")
    w("inline constexpr ProviderInfo kProviders[] = {")
    for p in provs:
        w(f"    {{Provider::{camel(p['id'])}, {cstr(p['id'])}, {cstr(p['word'])}, {cstr(p['title'])}}},")
    w("};")
    w("")
    w("/** @brief One facts row per (provider, platform) the provider exists on. */")
    w("inline constexpr ProviderFacts kFacts[] = {")
    out.extend(fact_rows)
    w("};")
    w("")
    w("/** @brief Every artifact variant of every provider. */")
    w("inline constexpr Artifact kArtifacts[] = {")
    out.extend(artifact_rows)
    w("};")
    w("")
    w("/** @brief Every version floor. */")
    w("inline constexpr Floor kFloors[] = {")
    out.extend(floor_rows)
    w("};")
    w("")
    w("/** @brief The facts row for a provider on a platform, or nullptr when the provider is not offered there. */")
    w("constexpr const ProviderFacts* find_facts(Provider provider, Platform platform) {")
    w("    for (const auto& row : kFacts) {")
    w("        if (row.provider == provider && row.platform == platform) { return &row; }")
    w("    }")
    w("    return nullptr;")
    w("}")
    w("")
    w("/** @brief Number of artifact variants for a provider, platform, width and kind. */")
    w("constexpr std::size_t count_artifacts(Provider provider, Platform platform, Width width, ArtifactKind kind) {")
    w("    std::size_t n = 0;")
    w("    for (const auto& row : kArtifacts) {")
    w("        if (row.provider == provider && row.platform == platform && row.width == width && row.kind == kind) { ++n; }")
    w("    }")
    w("    return n;")
    w("}")
    w("")
    w("/** @brief The i-th artifact variant for a provider, platform, width and kind, or nullptr. */")
    w("constexpr const Artifact* find_artifact(Provider provider, Platform platform, Width width, ArtifactKind kind, std::size_t index = 0) {")
    w("    for (const auto& row : kArtifacts) {")
    w("        if (row.provider == provider && row.platform == platform && row.width == width && row.kind == kind) {")
    w("            if (index == 0) { return &row; }")
    w("            --index;")
    w("        }")
    w("    }")
    w("    return nullptr;")
    w("}")
    w("")
    w("} // namespace blasius::presets")
    return "\n".join(out) + "\n"


# ---------------------------------------------------------------------------


def write_if_changed(path, text):
    data = text.encode("utf-8")
    if path.exists() and path.read_bytes() == data:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return True


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--facts", type=Path, default=DEFAULT_FACTS)
    ap.add_argument("--output-dir", type=Path, default=DEFAULT_OUT)
    args = ap.parse_args(argv)
    try:
        facts = load_facts(args.facts)
    except FactsError as err:
        print(f"gen_presets: {args.facts}: {err}", file=sys.stderr)
        return 1
    try:
        objects = registration_objects(facts)
    except FactsError as err:
        print(f"gen_presets: {args.facts}: {err}", file=sys.stderr)
        return 1
    outputs = {
        "provider_presets.hpp": emit_header(facts),
        "cells.json": emit_cells_json(facts),
        "registration_objects.cmake": emit_registration_cmake(objects),
    }
    for obj in objects:
        outputs[f"registration/{registration_name(obj)}.c"] = emit_registration_source(obj)
    changed = [write_if_changed(args.output_dir / name, text) for name, text in outputs.items()]
    print(f"gen_presets: python {sys.version_info.major}.{sys.version_info.minor}, wrote {sum(changed)} of {len(outputs)} files to {args.output_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
