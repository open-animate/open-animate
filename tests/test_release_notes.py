"""A release's description (tools/release_notes.py): this version has its part of CHANGELOG.md, only its own part is
taken, lines cut to fit the file are whole again, a version with no part, or an empty one, stops, and a test build ("0.2.0
Beta 1") has a version, a tag and a part of its own.

Run with:  OpenAnimate --background --python tests/test_release_notes.py
"""

import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import release_notes  # noqa: E402

LOG = """# What's new

## 1.2.1

**New**

- A thing that takes
  two lines.
- Another.

Words after.

## 1.2.10

- Ten.

## 1.2.0
"""
assert release_notes.changes("1.2.1", LOG) == "**New**\n\n- A thing that takes two lines.\n- Another.\n\nWords after."
assert release_notes.changes("1.2.10", LOG) == "- Ten."
for missing in ("1.2.0", "1.2", "9.9.9"):
    assert release_notes.changes(missing, LOG) is None, missing
    try:
        release_notes.notes(missing, LOG)
        raise AssertionError(missing + " was let through")
    except SystemExit as stop:
        assert missing in str(stop)

run = {"GITHUB_RUN_ID": "7", "GITHUB_REPOSITORY": "a/b", "GITHUB_SHA": "c0ffee", "GITHUB_SERVER_URL": "https://github.com"}
said = release_notes.notes("1.2.10", LOG, run)
assert said.startswith("- Ten.\n\n## Downloads"), said
assert "https://github.com/a/b/actions/runs/7" in said and "c0ffee" in said and "--repo a/b" in said, said
assert "OpenAnimate-Mac.dmg" in said and "Open Anyway" in said, said
assert "actions/runs" not in release_notes.notes("1.2.10", LOG, {})

# A test build's version, its tag and its own part of the changelog
CMAKE = 'project(OpenAnimate VERSION 0.2.0 LANGUAGES C CXX)\nset(OANIM_VERSION_LABEL "%s")\n'
for label, tag in (("", "v0.2.0"), ("Beta 1", "v0.2.0-beta.1"), ("Alpha 12", "v0.2.0-alpha.12"),
                   ("Release Candidate 2", "v0.2.0-rc.2")):
    assert release_notes.app_version(CMAKE % label) == ("0.2.0", label)
    assert release_notes.tag("0.2.0", label) == tag
for label in ("beta 1", "Beta", "Beta 0", "Beta 1 "):
    try:
        release_notes.app_version(CMAKE % label)
        raise AssertionError(label + " was let through")
    except SystemExit:
        pass
BETAS = "## 0.2.0\n\n- All.\n\n## 0.2.0 Beta 1\n\n- One.\n"
assert release_notes.changes("0.2.0", BETAS) == "- All." and release_notes.changes("0.2.0 Beta 1", BETAS) == "- One."

version = " ".join(release_notes.app_version()).strip()
with open(os.path.join(ROOT, "CHANGELOG.md"), encoding="utf-8") as f:
    assert release_notes.changes(version, f.read()), "CHANGELOG.md says nothing about this version, " + version

print("release notes: ok")
