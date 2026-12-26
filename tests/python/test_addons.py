# SPDX-License-Identifier: Apache-2.0
"""blasius._addons, the import hook for optional packages, with a made-up one. Needs no build.

dropin_check.py (addon, late_addon) has the same behind the real `import blasius.dropin`.
"""

from __future__ import annotations

import importlib
import importlib.util
import inspect
import sys
from pathlib import Path

import pytest

SOURCE = Path(__file__).resolve().parents[2] / "python" / "blasius" / "_addons.py"

# Each part of the made-up packages appends to this module's list what happened.
FILES = {
    "fake_log.py": "events = []\n",
    "fake_target/__init__.py": "",
    "fake_target/inner.py": "import fake_log\nfake_log.events.append('trigger')\nvalue = 1\n",
    "fake_addon.py": """
import fake_log
fake_log.events.append('add-on imported')
def before():
    fake_log.events.append('before')
def after(module):
    fake_log.events.append(f'after {module.__name__} {module.value}')
    module.value = 2
""",
    "fake_addon-1.0.dist-info/METADATA": "Metadata-Version: 2.1\nName: fake-addon\nVersion: 1.0\n",
    "fake_addon-1.0.dist-info/entry_points.txt": "[blasius.dropin]\nfake_target.inner = fake_addon\n",
}
SERVED = ["add-on imported", "before", "trigger", "after fake_target.inner 1"]


@pytest.fixture
def addons(tmp_path, monkeypatch):
    """The module under test, with FILES importable. Import state is put back afterwards."""
    for name, text in FILES.items():
        (tmp_path / name).parent.mkdir(exist_ok=True)
        (tmp_path / name).write_text(text)
    monkeypatch.syspath_prepend(tmp_path)
    monkeypatch.setattr(sys, "meta_path", list(sys.meta_path))
    before = set(sys.modules)
    spec = importlib.util.spec_from_file_location("addons_under_test", SOURCE)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    yield module
    for name in set(sys.modules) - before:
        if name.startswith("fake_"):
            del sys.modules[name]


def events() -> list[str]:
    return importlib.import_module("fake_log").events


def test_acts_around_the_trigger(addons) -> None:
    addons.install()
    assert not {"fake_addon", "fake_target"} & set(sys.modules), "install() imported something"
    importlib.import_module("fake_target")
    assert events() == []
    module = importlib.import_module("fake_target.inner")
    assert events() == SERVED
    assert module.value == 2
    # Nothing of the hook is left in the module, and a reload is the program's own affair.
    assert type(module.__loader__).__module__ == type(module.__spec__.loader).__module__ == "_frozen_importlib_external"
    assert "value = 1" in inspect.getsource(module)
    importlib.reload(module)
    assert events() == [*SERVED, "trigger"]


def test_looking_for_the_trigger_is_not_importing_it(addons) -> None:
    addons.install()
    for _ in range(2):
        spec = importlib.util.find_spec("fake_target.inner")
        assert spec.origin.endswith("inner.py") and spec.loader.get_filename("fake_target.inner") == spec.origin
    assert events() == []
    importlib.import_module("fake_target.inner")
    assert events() == SERVED


def test_an_error_reaches_the_import_and_the_next_try_is_served(addons, tmp_path) -> None:
    addons.install()
    addon = tmp_path / "fake_addon.py"
    addon.write_text("def before():\n    raise RuntimeError('not with this version')\n")
    with pytest.raises(RuntimeError, match="not with this version"):
        importlib.import_module("fake_target.inner")
    assert "fake_target.inner" not in sys.modules and events() == []
    del sys.modules["fake_addon"]
    addon.write_text(FILES["fake_addon.py"] + "# another size, so that no cached bytecode is used\n")
    importlib.import_module("fake_target.inner")
    assert events() == SERVED


def test_both_functions_are_optional_and_two_addons_share_a_trigger(addons, tmp_path) -> None:
    info = tmp_path / "other-1.0.dist-info"
    info.mkdir()
    (info / "METADATA").write_text("Metadata-Version: 2.1\nName: other\nVersion: 1.0\n")
    (info / "entry_points.txt").write_text("[blasius.dropin]\nfake_target.inner = fake_other:hooks\n")
    (tmp_path / "fake_other.py").write_text("class hooks: pass\n")
    addons.install()
    importlib.import_module("fake_target.inner")
    assert sorted(events()) == sorted(SERVED)
    assert "fake_other" in sys.modules


def test_a_trigger_that_is_not_installed(addons, tmp_path) -> None:
    (tmp_path / "fake_target" / "inner.py").unlink()
    addons.install()
    with pytest.raises(ModuleNotFoundError):
        importlib.import_module("fake_target.inner")
    assert events() == [] and "fake_addon" not in sys.modules


def test_late(addons) -> None:
    assert addons.late() == []
    importlib.import_module("fake_target.inner")
    assert addons.late() == ["fake_target.inner"]
    assert "fake_addon" not in sys.modules


def test_without_an_addon_there_is_no_hook(addons, tmp_path) -> None:
    (tmp_path / "fake_addon-1.0.dist-info" / "entry_points.txt").write_text("")
    finders = list(sys.meta_path)
    addons.install()
    assert sys.meta_path == finders and addons.late() == []
