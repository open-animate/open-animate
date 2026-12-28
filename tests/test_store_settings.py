"""The Microsoft Store's copy keeps its settings in its package's own folder, where Explorer finds them too, and starts
with those of a copy installed from elsewhere. Any other copy keeps them where it did, one started by another packaged
app included.

Run with:  OpenAnimate --background --python tests/test_store_settings.py
"""
import os
import pathlib
import sys
import tempfile

import _oanim

if sys.platform != "win32":
    print("store settings: skipped (Windows alone)")
    sys.exit(0)

FAMILY = "OpenAnimate.OpenAnimate_test"
SERIES = pathlib.Path(_oanim.settings_dir()).name


def fresh(family):
    """A new, empty place; returns (what is shared outside the Store, this copy's own settings folder)."""
    base = pathlib.Path(tempfile.mkdtemp(prefix="oanim_store_"))
    os.environ["LOCALAPPDATA"] = str(base)
    _oanim.store_package_simulate(family)
    return base / "OpenAnimate", pathlib.Path(_oanim.settings_dir())


def write(folder, name, text):
    folder.mkdir(parents=True, exist_ok=True)
    (folder / name).write_text(text)


# --- Not the Store's: where it always was, whatever package the app that started this one is in.
for family in ("", "Other_123"):
    outside, own = fresh(family)
    assert own == outside / SERIES, own

# --- The Store's: in the package's own folder, nothing outside made.
outside, own = fresh(FAMILY)
assert own == outside.parent / "Packages" / FAMILY / "LocalState" / "OpenAnimate" / SERIES, own
_oanim.settings_dir_prepare()
assert own.is_dir() and not list(own.iterdir()) and not outside.exists()

# --- The settings of a copy from elsewhere are taken, and stay where they were; the rest of its folder isn't.
outside, own = fresh(FAMILY)
write(outside / SERIES, "preferences.json", '{"a": 1}')
write(outside / SERIES / "scripts" / "startup", "mine.py", "x = 1\n")
write(outside / "99.0", "preferences.json", '{"a": "newer"}')
write(outside / "autosave", "one.oanim", "drawing")
_oanim.settings_dir_prepare()
assert (own / "preferences.json").read_text() == '{"a": 1}'
assert (own / "scripts" / "startup" / "mine.py").read_text() == "x = 1\n"
assert (outside / SERIES / "preferences.json").exists()
assert sorted(p.name for p in own.parent.iterdir()) == [SERIES]
assert _oanim.settings_offered() == ""

# --- Only the first time: what is changed here later stays.
(own / "preferences.json").write_text('{"a": 2}')
(outside / SERIES / "preferences.json").write_text('{"a": 3}')
_oanim.settings_dir_prepare()
assert (own / "preferences.json").read_text() == '{"a": 2}'

# --- With an older version's alone outside, the splash offers them as it does anywhere.
outside, own = fresh(FAMILY)
write(outside / "0.0", "preferences.json", '{"a": "older"}')
_oanim.settings_dir_prepare()
assert not (own / "preferences.json").exists()
assert _oanim.settings_offered() == "0.0", _oanim.settings_offered()

print("store settings: ok")
