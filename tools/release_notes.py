"""Prints a release's description: the version's part of CHANGELOG.md, then its downloads and how to check them.

    python tools/release_notes.py             of the version in CMakeLists.txt
    python tools/release_notes.py --version   that version: "0.2.0", or a test build's "0.2.0 Beta 1"
    python tools/release_notes.py --tag       its tag: "v0.2.0", "v0.2.0-beta.1"

Stops when the version has no part there, or an empty one, so nothing is released undescribed. The release action
(.github/workflows/release.yml) runs it, before it builds anything and again for the release itself. On GitHub it also
names the commit and the run.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SITE = "https://github.com/open-animate/open-animate"

DOWNLOADS = """## Downloads

- **Windows** 10 or 11: `OpenAnimate-Setup.exe`
- **Linux**, as new as Ubuntu 26.04: `OpenAnimate-x86_64.AppImage`
- **Mac** with Apple silicon, macOS 15 or later: `OpenAnimate-Mac.dmg`

**The first start on a Mac:** open the `.dmg` and drag Open Animate onto Applications. macOS blocks new apps it doesn't know yet, so:

1. Start Open Animate from Applications, and close the warning.
2. Go to System Settings > Privacy & Security, scroll down, and click **Open Anyway**.
3. Click it again when macOS asks, and enter your password.

It is only needed once.
"""


def app_version(text=None):
    """The version in CMakeLists.txt, and what a test build is of it ("Beta 1"; "" for the release)."""
    if text is None:
        with open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8") as f:
            text = f.read()
    number = re.search(r"^project\(OpenAnimate VERSION (\d+\.\d+\.\d+) ", text, re.M)[1]
    label = re.search(r'^set\(OANIM_VERSION_LABEL "(.*)"\)', text, re.M)[1]
    if label and not re.fullmatch(r"(Alpha|Beta|Release Candidate) [1-9]\d*", label):
        sys.exit('A test build is "Alpha 1", "Beta 1" or "Release Candidate 1", and so on, not "%s"' % label)
    return number, label


def tag(number, label):
    """(A dash after the number makes it a test build of it, before the release, to whatever sorts versions.)"""
    return "v" + number + ("-" + label.lower().replace("release candidate", "rc").replace(" ", ".") if label else "")


def changes(version, text):
    """The version's part of the changelog, or None. A line cut to fit the file is one line again: GitHub breaks a
    release's description where its lines break."""
    m = re.search(r"^## %s[ \t]*\n(.*?)(?=^## |\Z)" % re.escape(version), text, re.M | re.S)
    if not m or not m[1].strip():
        return None
    return re.sub(r"(?<=\S)\n[ \t]*(?=[^\s-])", " ", m[1].strip())


def notes(version, text, env=os.environ):
    part = changes(version, text)
    if part is None:
        sys.exit("CHANGELOG.md says nothing about %s: write its part first" % version)
    out = part + "\n\n" + DOWNLOADS
    if env.get("GITHUB_RUN_ID"):
        repo = env["GITHUB_REPOSITORY"]
        out += ("\nBuilt by [this run](%s/%s/actions/runs/%s) from commit %s. To check that a download is what it made, with "
                "[GitHub's command line tool](https://cli.github.com):\n\n"
                "```\ngh attestation verify OpenAnimate-Setup.exe --repo %s\n```\n"
                % (env.get("GITHUB_SERVER_URL", SITE[:18]), repo, env["GITHUB_RUN_ID"], env["GITHUB_SHA"], repo))
    return out


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    now = app_version()
    if sys.argv[1:] == ["--version"]:
        print(" ".join(now).strip())
    elif sys.argv[1:] == ["--tag"]:
        print(tag(*now))
    elif sys.argv[1:]:
        sys.exit(__doc__)
    else:
        with open(os.path.join(ROOT, "CHANGELOG.md"), encoding="utf-8") as f:
            print(notes(" ".join(now).strip(), f.read()))
