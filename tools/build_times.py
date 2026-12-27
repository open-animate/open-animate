"""Lets a build kept from another checkout be carried on with: a fresh checkout dates every file now, so everything would
be built again. `save` notes what each source file held and when it was dated; `restore` gives the files that still hold
the same their old dates back. Run in the source tree, before the configure (restore) and after the build (save)."""

import hashlib
import json
import os
import subprocess
import sys

NOTES = os.path.join("build", "source_times.json")


def main():
    files = subprocess.run(["git", "ls-files"], capture_output=True, text=True, check=True).stdout.splitlines()
    notes = {}
    if sys.argv[1] == "restore":
        if not os.path.isfile(NOTES):
            return
        with open(NOTES, encoding="utf-8") as f:
            notes = json.load(f)
    same = 0
    for path in files:
        if not os.path.isfile(path):
            continue
        with open(path, "rb") as f:
            holds = hashlib.sha256(f.read()).hexdigest()
        if sys.argv[1] == "save":
            notes[path] = [holds, os.stat(path).st_mtime_ns]
        elif path in notes and notes[path][0] == holds:
            os.utime(path, ns=(notes[path][1], notes[path][1]))
            same += 1
    if sys.argv[1] == "save":
        os.makedirs("build", exist_ok=True)
        with open(NOTES, "w", encoding="utf-8") as f:
            json.dump(notes, f)
    else:
        print("%d of %d files are as they were built" % (same, len(files)))


if __name__ == "__main__":
    main()
