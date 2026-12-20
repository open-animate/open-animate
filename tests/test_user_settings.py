"""Each version of Open Animate keeps its own settings (%LOCALAPPDATA%/OpenAnimate/<version>): the first one takes over
what versions shared before, and a later one's first run offers the older version's, on the splash and as an operator.

Run with:  OpenAnimate --background --python tests/test_user_settings.py
"""
import os
import pathlib
import stat
import tempfile

import _oanim
import oanim


def fresh():
    """A new, empty settings place; returns (the shared folder, this version's own)."""
    base = pathlib.Path(tempfile.mkdtemp(prefix="oanim_user_settings_"))
    os.environ["LOCALAPPDATA"] = os.environ["XDG_DATA_HOME"] = str(base)
    shared = base / "OpenAnimate"
    shared.mkdir()
    own = pathlib.Path(_oanim.settings_dir())
    assert own.parent == shared, own
    return shared, own


def starts():
    return [row["label"] for row in _oanim.splash_items([])["start"]]


# --- Nothing anywhere: an empty folder, nothing offered.
shared, own = fresh()
_oanim.settings_dir_prepare()
assert own.is_dir() and not list(own.iterdir())
assert _oanim.settings_offered() == ""
assert starts()[0] == "New File", starts()

# --- What versions shared before they kept their own goes to the first that does, and stays where it was.
shared, own = fresh()
(shared / "preferences.json").write_text('{"a": 1}')
(shared / "recent-files.txt").write_text("one\n")
(shared / "scripts" / "startup").mkdir(parents=True)
(shared / "scripts" / "startup" / "mine.py").write_text("x = 1\n")
(shared / "quit.oanim").write_text("the last session is every version's")
_oanim.settings_dir_prepare()
assert (own / "preferences.json").read_text() == '{"a": 1}'
assert (own / "recent-files.txt").read_text() == "one\n"
assert (own / "scripts" / "startup" / "mine.py").read_text() == "x = 1\n"
assert not (own / "quit.oanim").exists()
assert (shared / "preferences.json").exists()
assert _oanim.settings_offered() == ""

# --- Once it has settings, starting again changes nothing.
(own / "preferences.json").write_text('{"a": 2}')
_oanim.settings_dir_prepare()
assert (own / "preferences.json").read_text() == '{"a": 2}'

# --- A new version beside an older one: offered, not taken. A newer one's, and a folder that is no version's, aren't.
shared, own = fresh()
(shared / "preferences.json").write_text('{"a": "shared"}')
for name in ("0.0", "0.9", "0.0.1", "remote"):
    (shared / name).mkdir()
    (shared / name / "preferences.json").write_text('{"a": "%s"}' % name)
(shared / "0.0" / "scripts" / "modules").mkdir(parents=True)
(shared / "0.0" / "scripts" / "modules" / "tool.py").write_text("y = 1\n")
_oanim.settings_dir_prepare()
assert not (own / "preferences.json").exists()
assert _oanim.settings_offered() == "0.0", _oanim.settings_offered()
assert starts()[0] == "Import 0.0 Settings", starts()
assert starts()[1] == "New File", starts()

# --- Picked: the older version's settings copied, and no longer offered.
assert "FINISHED" in oanim.ops.preferences.import_previous()
assert (own / "preferences.json").read_text() == '{"a": "0.0"}'
assert (own / "scripts" / "modules" / "tool.py").read_text() == "y = 1\n"
assert (shared / "0.0" / "preferences.json").exists()
assert _oanim.settings_offered() == ""
assert starts()[0] == "New File", starts()

# --- A version with settings of its own isn't offered the older one's again, the next time it starts.
shared, own = fresh()
own.mkdir()
(own / "preferences.json").write_text('{"mine": 1}')
(shared / "0.0").mkdir()
(shared / "0.0" / "preferences.json").write_text('{"previous": 1}')
_oanim.settings_dir_prepare()
assert _oanim.settings_offered() == "", _oanim.settings_offered()
assert (own / "preferences.json").read_text() == '{"mine": 1}'

# --- A file saved half-way isn't brought over this version's good one, and it says which stayed; the rest are.
shared, own = fresh()
own.mkdir()
(own / "preferences.json").write_text('{"mine": 1}')
(shared / "0.0").mkdir()
(shared / "0.0" / "preferences.json").write_text('{"ui_scale": 1.')
(shared / "0.0" / "recent-files.txt").write_text("two\n")
assert "FINISHED" in oanim.ops.preferences.import_previous()
assert (own / "preferences.json").read_text() == '{"mine": 1}'
assert (own / "recent-files.txt").read_text() == "two\n"
assert "preferences.json" in _oanim.banner_link()[0], _oanim.banner_link()

# --- Nor does it say it brought over what couldn't be written here.
shared, own = fresh()
own.mkdir()
(own / "preferences.json").write_text('{"mine": 1}')
os.chmod(own / "preferences.json", stat.S_IREAD)
(shared / "0.0").mkdir()
(shared / "0.0" / "preferences.json").write_text('{"previous": 1}')
assert "FINISHED" in oanim.ops.preferences.import_previous()
assert "Couldn't" in _oanim.banner_link()[0], _oanim.banner_link()
os.chmod(own / "preferences.json", stat.S_IWRITE)

# --- A read-only one brought over can be written here.
shared, own = fresh()
(shared / "0.0").mkdir()
(shared / "0.0" / "preferences.json").write_text("{}")
os.chmod(shared / "0.0" / "preferences.json", stat.S_IREAD)
assert "FINISHED" in oanim.ops.preferences.import_previous()
assert os.access(own / "preferences.json", os.W_OK)
os.chmod(shared / "0.0" / "preferences.json", stat.S_IWRITE)

print("user settings: ok")
