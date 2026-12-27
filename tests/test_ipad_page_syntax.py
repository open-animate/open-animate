"""The iPad drawing page's scripts parse. A syntax error stops app.js before it connects, so the iPad stays at
"Connecting to Open Animate" for good. Checked with Node.js (`node --check`); CMake leaves this test out without it.

Run with:  OpenAnimate --background --python tests/test_ipad_page_syntax.py
"""

import glob
import os
import shutil
import subprocess

node = shutil.which("node")
assert node, "Node.js isn't on the PATH"
here = os.path.dirname(os.path.abspath(__file__))
scripts = sorted(glob.glob(os.path.join(here, "..", "scripts", "ipad", "*.js")))
assert scripts, "no scripts in scripts/ipad"
for path in scripts:
    r = subprocess.run([node, "--check", path], capture_output=True, text=True)
    assert r.returncode == 0, "%s doesn't parse:\n%s" % (os.path.basename(path), (r.stderr or r.stdout).strip())
print("ipad_page_syntax: ok (%d scripts)" % len(scripts))
