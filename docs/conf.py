# SPDX-License-Identifier: Apache-2.0
"""Sphinx configuration for the BLASius documentation site.

Builds the same way locally (`cmake --build <dir> --target blasius_docs`) and on Read
the Docs (`.readthedocs.yaml`): no CMake configure and no compiler are needed.
Doxygen parses the public headers and the sources under src/ into XML at the
start of each build, and Breathe renders that XML into the API reference and
the Internals pages. The Python reference is sphinx-autoapi over python/blasius/,
which parses the sources and the compiled extension's committed typing stub
without importing either.
"""

import ast
import builtins
import html
import os
import re
import shutil
import subprocess
import sys
import warnings
from pathlib import Path

from docutils import nodes
from sphinx import addnodes
from sphinx.transforms.post_transforms import SphinxPostTransform
from sphinx.util import logging

logger = logging.getLogger(__name__)

DOCS = Path(__file__).resolve().parent
ROOT = DOCS.parent

sys.path.insert(0, str(ROOT / "tools"))
import set_version  # noqa: E402

_version = set_version.stated((ROOT / "CMakeLists.txt").read_text())

project = "BLASius"
author = "The BLASius contributors"
copyright = "Lee James O'Riordan and the BLASius contributors"
release = str(_version)
version = _version.series

extensions = [
    "myst_parser",
    "breathe",
    "sphinx_copybutton",
    "sphinx.ext.autodoc",
    "sphinx.ext.napoleon",
    "autoapi.extension",
]

source_suffix = {".md": "markdown"}
root_doc = "index"
exclude_patterns = [
    "_build",
    "README.md",          # the GitHub-browsing index; the site uses index.md
    "research.md",        # raw research notes; docs/findings/ has the condensed results
    "research/**",
    "requirements.txt",
    "logo/README.md",     # what each logo file is for
]

# GitHub-style heading anchors, so the existing `file.md#section` links resolve.
myst_heading_anchors = 4
myst_enable_extensions = ["colon_fence", "deflist"]

html_theme = "furo"
html_title = f"BLASius {release}"
# Only the files the pages use; docs/logo/README.md says what the others are for.
html_static_path = ["logo/blasius-logo.svg", "logo/blasius-logo-dark.svg", "logo/favicon.ico",
                    "logo/png/blasius-avatar.png", "logo/png/blasius-social-preview.png"]
html_theme_options = {"light_logo": "blasius-logo.svg", "dark_logo": "blasius-logo-dark.svg"}
html_favicon = "logo/favicon.svg"  # follows light and dark mode by itself
# The site's address, which Read the Docs gives. A link preview needs it.
html_baseurl = os.environ.get("READTHEDOCS_CANONICAL_URL", "")

breathe_default_project = "blasius"
breathe_projects = {}            # filled in by _run_doxygen
breathe_domain_by_extension = {"h": "c", "c": "c", "hpp": "cpp", "cpp": "cpp"}
breathe_default_members = ("members", "undoc-members")
# Doxygen 1.18 marks thread_local variables with an attribute Breathe 5.1's XML
# parser does not know; it reads the rest of the declaration and says so on
# stderr. The rendered page is unaffected, so keep the build output quiet.
warnings.filterwarnings("ignore", message='.*unexpected attribute "thread_local"')

# Breathe emits `typedef enum X {...} X;` as an enum and a typedef of one name,
# and a macro defined in several #if branches once per branch; the C and C++
# domains report each pair as a duplicate. The pages are right either way.
suppress_warnings = [
    "duplicate_declaration.c",
    "duplicate_declaration.cpp",
    # blasius._layout is generated at build time (it names the library file) and
    # exports nothing public; every exported name is still checked by
    # _check_python_names.
    "autoapi.python_import_resolution",
]

# The Python reference (api/python.md). sphinx-autoapi parses python/blasius/
# statically: the nanobind extension blasius._blasius, which only a compiler can
# make, is read from its committed stub _blasius.pyi (tools/gen_python_stub.py,
# kept equal to the built extension by the python.stub CTest test). No import
# happens, so neither the extension nor the build-time blasius._layout is
# needed. api/python.md places the objects with autoapi's directives, so no
# pages are generated. Signatures show the stub's annotations as written;
# members follow the source order of the stub.
PYTHON_PACKAGE = ROOT / "python" / "blasius"
autoapi_type = "python"
autoapi_dirs = [str(PYTHON_PACKAGE)]
autoapi_file_patterns = ["*.pyi", "*.py"]
autoapi_generate_api_docs = False
autoapi_add_toctree_entry = False
autoapi_keep_files = False
autoapi_member_order = "bysource"
autoapi_python_class_content = "both"
autoapi_options = ["members", "undoc-members", "imported-members", "special-members"]
autodoc_typehints = "signature"
# autoapi turns on autosummary, which would warn that it writes .rst sources
# (this site is Markdown only); nothing here uses autosummary.
autosummary_generate = False
napoleon_numpy_docstring = True
napoleon_google_docstring = False
# The docstrings put names in single backticks, Markdown style; in reST that is
# the default role, so make it a Python cross-reference (code when unresolved).
default_role = "py:obj"

# Where links to repository files outside docs/ point: the public repository,
# at the commit Read the Docs is building, or `main` for a local build.
blasius_source_url = "https://github.com/mlxd/blasius"
blasius_source_ref = os.environ.get("READTHEDOCS_GIT_COMMIT_HASH", "main")

# Repository files that the site renders as pages of their own.
_PAGE_FOR = {
    "README.md": "index",
    "docs/README.md": "index",
    "GLOSSARY.md": "glossary",
    "CHANGELOG.md": "changelog",
    "examples/README.md": "examples",
    "examples/internal": "examples/internal",
    "examples/external": "examples/external",
    "examples/bench": "examples/bench",
}

# Shell prompts, and the Python prompts of the ```pycon examples.
copybutton_prompt_text = r"\$ |>>> |\.\.\. "
copybutton_prompt_is_regexp = True


# The Breathe projects: the public headers (the API reference, docs/api/) and
# the first-party sources under src/ (the Internals section, docs/internals/).
_DOXYGEN_PROJECTS = {
    "blasius": ("Doxyfile", "doxygen"),
    "blasius-internals": ("Doxyfile-internals", "doxygen-internals"),
}


def _run_doxygen(app):
    """Parse the public headers and the sources into XML under the build directory."""
    doxygen = os.environ.get("DOXYGEN") or shutil.which("doxygen")
    if doxygen is None:
        raise RuntimeError(
            "doxygen not found on PATH; the API reference needs it "
            "(apt/pacman/brew install doxygen)")
    # redirect.h is generated; the site builds without CMake, so generate it here.
    generated = Path(app.outdir).parent / "generated"
    subprocess.run([sys.executable, "-B", str(ROOT / "tools" / "generate_sources.py"), "--out", str(generated)],
                   check=True, stdout=subprocess.DEVNULL)
    include = generated / "include"
    redirect = (f'\nINPUT += "{include}/blasius/redirect.h"\n'
                f'STRIP_FROM_PATH += "{include}"\nSTRIP_FROM_INC_PATH += "{include}"\n')
    projects = {}
    for name, (doxyfile, subdir) in _DOXYGEN_PROJECTS.items():
        out = Path(app.outdir).parent / subdir  # beside the site, not in it
        out.mkdir(parents=True, exist_ok=True)
        cfg = (DOCS / doxyfile).read_text() + (redirect if name == "blasius" else "") + f'\nOUTPUT_DIRECTORY = "{out}"\n'
        subprocess.run([doxygen, "-"], input=cfg, text=True, cwd=ROOT, check=True)
        for xml in (out / "xml").glob("*.xml"):
            _fix_xml(xml)
        projects[name] = str(out / "xml")
    app.config.breathe_projects = projects


# Doxygen writes `void (*fn)(void)` as type `void(*)` and args `(void)`, which
# Breathe joins into `void(*) fn (void)`, not valid C. Move the `)` back after
# the name: type `void(*`, args `)(void)`.
_FN_PTR = re.compile(
    r"(<type>(?:(?!</type>).)*?\(\*+)\)(</type>(?:(?!</memberdef>).)*?<argsstring>)(\()",
    re.DOTALL)


# Doxygen names an anonymous namespace `anonymous_namespace{file.cpp}`, which
# the C++ domain can't parse. It spells an anonymous entity `@id` (shown as
# "[anonymous]"), so name each one `@<file>`, unique per file.
_ANON_NS = re.compile(r"anonymous_namespace\{([^}]*)\}")


def _fix_xml(xml):
    text = xml.read_text()
    fixed = _FN_PTR.sub(r"\1\2)\3", text)
    fixed = _ANON_NS.sub(lambda m: "@" + re.sub(r"\W", "_", m.group(1)), fixed)
    if fixed != text:
        xml.write_text(fixed)


class _RepoLinks(SphinxPostTransform):
    """Resolve Markdown links that leave docs/ before MyST tries to.

    The Markdown files are written for browsing the repository, so they link to
    README.md, GLOSSARY.md, example sources and so on by relative path. A link
    to a file the site renders as a page becomes a link to that page; a link to
    any other file or directory in the repository becomes a link to it in the
    source browser. Links to missing paths are left for MyST to warn about.
    """

    default_priority = 8  # before MyST's resolver (9)

    def run(self, **kwargs):
        for node in list(self.document.findall(addnodes.pending_xref)):
            if node.get("reftype") != "myst":
                continue
            if node.get("refdomain") == "doc":
                self._doc(node)
            elif not node.get("refdomain"):
                self._path(node)

    def _doc(self, node):
        target = node["reftarget"]
        path = Path(target) if target.startswith("/") else DOCS / target
        page = _PAGE_FOR.get(self._rel(path.with_suffix(".md")))
        if page:
            node["reftarget"] = page

    def _path(self, node):
        target, _, anchor = node["reftarget"].partition("#")
        if not target or "://" in target:
            return
        base = Path(node.source).parent if node.source else DOCS
        path = (base / target).resolve()
        rel = self._rel(path)
        if rel is None or not path.exists():
            return
        page = _PAGE_FOR.get(rel)
        if page:
            node["refdomain"] = "doc"
            node["reftarget"] = page
            node["reftargetid"] = anchor or None
            return
        kind = "tree" if path.is_dir() else "blob"
        uri = f"{blasius_source_url}/{kind}/{blasius_source_ref}/{rel}"
        if anchor:
            uri += f"#{anchor}"
        ref = nodes.reference("", "", internal=False, refuri=uri)
        ref += node.children
        node.replace_self(ref)

    @staticmethod
    def _rel(path):
        try:
            return path.resolve().relative_to(ROOT).as_posix()
        except ValueError:
            return None


# ---- Python: annotations name the enclosing scope's types -------------------
#
# Python evaluates an annotation in the scope around the function or class
# body, so in the stub's `def set_provider(slot: slot, ...)` the annotation is
# the class `slot`. sphinx-autoapi 3.9 looks the name up inside the function
# instead, finds the parameter, and renders `set_provider.slot` (likewise a
# class attribute `slot: slot`). This wraps its resolver, which it uses only
# for annotations: a name that resolves to a parameter, or to the attribute
# being annotated, is looked up again one scope out. autoapi is pinned in
# docs/requirements.txt, so the private name is stable.

def _patch_autoapi_annotation_scope():
    import astroid
    from autoapi import _astroid_utils

    resolve = _astroid_utils.resolve_qualname

    def shadows(assignment):
        return (isinstance(assignment, astroid.nodes.AssignName)
                and isinstance(assignment.parent, (astroid.nodes.Arguments,
                                                   astroid.nodes.AnnAssign)))

    def resolve_in_enclosing_scope(node, basename):
        if not isinstance(node, astroid.nodes.LocalsDictNodeNG):
            scope = node.scope()
            top = re.sub(r"\(.*\)", "", basename).split(".", 1)[0]
            found = scope.lookup(top)[1]
            if found and scope.parent is not None and all(shadows(a) for a in found):
                return resolve(scope.parent.scope(), basename)
        return resolve(node, basename)

    _astroid_utils.resolve_qualname = resolve_in_enclosing_scope


_patch_autoapi_annotation_scope()


# ---- Python: every exported name is on the page ------------------------------

def _python_all():
    """blasius.__all__, read from __init__.py without importing the package."""
    tree = ast.parse((PYTHON_PACKAGE / "__init__.py").read_text())
    for node in tree.body:
        if (isinstance(node, (ast.Assign, ast.AnnAssign))
                and any(getattr(t, "id", None) == "__all__"
                        for t in (node.targets if isinstance(node, ast.Assign) else [node.target]))):
            return ast.literal_eval(node.value)
    raise RuntimeError(f"no __all__ in {PYTHON_PACKAGE / '__init__.py'}")


def _check_python_names(app, env):
    """Every name in blasius.__all__ is documented on the Python page."""
    documented = env.domains["py"].objects
    for name in _python_all():
        if f"blasius.{name}" not in documented:
            logger.warning("blasius.%s (in blasius.__all__) is not documented on api/python",
                           name, type="blasius", subtype="python_names")


class _BuiltinTypes(SphinxPostTransform):
    """Leave builtin type names in Python signatures as plain text.

    The build is offline (no intersphinx), so `object`, `int`, `str` and the
    rest have no page to link to. Left as references, `object` would be
    matched to the `object` attributes of `bypass` and `caller` instead.
    """

    default_priority = 8  # before the resolver (10)

    def run(self, **kwargs):
        for node in list(self.document.findall(addnodes.pending_xref)):
            if (node.get("refdomain") == "py" and node.get("reftype") in ("class", "obj")
                    and isinstance(getattr(builtins, node["reftarget"], None), type)):
                node.replace_self(node.children)


def _logo_tags(app, pagename, templatename, context, doctree):
    """The icons for browsers without SVG icons and for home screens, and the picture of a link preview."""
    static = context["pathto"]("_static", resource=True)
    tags = [f'<link rel="alternate icon" type="image/x-icon" href="{static}/favicon.ico">',
            f'<link rel="apple-touch-icon" href="{static}/blasius-avatar.png">']
    if app.config.html_baseurl:
        title = html.escape(html.unescape(re.sub(r"<[^>]+>", "", context.get("title") or "BLASius")))  # it is HTML
        image = f"{app.config.html_baseurl.rstrip('/')}/_static/blasius-social-preview.png"
        tags += [f'<meta property="og:title" content="{title}">',
                 '<meta property="og:type" content="website">',
                 f'<meta property="og:image" content="{image}">',
                 '<meta property="og:image:width" content="1280">',
                 '<meta property="og:image:height" content="640">',
                 '<meta name="twitter:card" content="summary_large_image">']
    context["metatags"] = (context.get("metatags") or "") + "\n".join(tags)


def setup(app):
    app.connect("html-page-context", _logo_tags)
    app.add_post_transform(_BuiltinTypes)
    app.connect("builder-inited", _run_doxygen)
    app.connect("env-check-consistency", _check_python_names)
    app.add_post_transform(_RepoLinks)
