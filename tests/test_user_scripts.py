"""The user's own scripts folder (%LOCALAPPDATA%/OpenAnimate/<version>/scripts): its modules importable, its
startup scripts run after the app's, each one's register() called. A background run leaves it out at launch, so this
calls the loader itself with the folder pointed somewhere new.

Run with:  OpenAnimate --background --python tests/test_user_scripts.py
"""
import os
import pathlib
import sys
import tempfile

import _oanim
from oanim import _startup

base = pathlib.Path(tempfile.mkdtemp(prefix="oanim_user_scripts_"))
os.environ["LOCALAPPDATA"] = os.environ["XDG_DATA_HOME"] = str(base)
assert _startup.load_user_scripts() is True, "no folder: nothing to do"

scripts = pathlib.Path(_oanim.settings_dir()) / "scripts"
assert scripts.parent.parent == base / "OpenAnimate", scripts
(scripts / "modules").mkdir(parents=True)
(scripts / "startup").mkdir()
(scripts / "modules" / "user_helper.py").write_text("VALUE = 7\n")
(scripts / "startup" / "a_user_tool.py").write_text(
    "import user_helper\n"
    "ran = []\n"
    "def register():\n"
    "    ran.append(user_helper.VALUE)\n")
assert _startup.load_user_scripts() is True
assert str(scripts / "modules") in sys.path, "its modules can be imported"
assert sys.modules["a_user_tool"].ran == [7], "its startup script ran and registered"

# A broken one is reported and the others still load.
(scripts / "startup" / "b_broken.py").write_text("raise RuntimeError('broken')\n")
(scripts / "startup" / "c_after.py").write_text("ok = True\n")
assert _startup.load_user_scripts() is False
assert sys.modules["c_after"].ok

print("user scripts: ok")
