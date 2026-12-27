"""--python with a file that isn't there: said, and the app ends as for a script that failed (it broke off).

Run with:  OpenAnimate --background --python tests/test_script_missing.py
"""

import os
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, "not_there.py")
    run = subprocess.run([sys.executable, "--background", "--python", path], capture_output=True, text=True, timeout=60)
    assert run.returncode == 1, (path, run.returncode, run.stderr[-400:])
    assert path in run.stdout + run.stderr, run.stdout + run.stderr

print("script missing: ok")
