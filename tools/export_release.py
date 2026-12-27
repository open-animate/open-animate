"""Copies the files that ship (tools/release_files.py) into the public repository's folder, so it can be committed
there. Files in the folder that no longer ship are removed, except its own .git.

    python tools/export_release.py <public repository folder>

Run tests/test_release_names.py first: it fails if a shipped file names another program.
"""

import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from release_files import ROOT, shipped_files  # noqa: E402


def main(target):
    target = os.path.abspath(target)
    if os.path.commonpath([target, ROOT]) == ROOT:
        sys.exit("the public repository's folder must be outside this one")
    os.makedirs(target, exist_ok=True)
    files = shipped_files()
    keep = set(files)
    for base, dirs, names in os.walk(target):
        dirs[:] = [d for d in dirs if d != ".git"]
        for n in names:
            rel = os.path.relpath(os.path.join(base, n), target).replace("\\", "/")
            if rel not in keep:
                os.remove(os.path.join(base, n))
    for rel in files:
        dst = os.path.join(target, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(os.path.join(ROOT, rel), dst)
    print(len(files), "files copied to", target)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
