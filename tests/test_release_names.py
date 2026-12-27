"""Every file that ships with Open Animate is its own: no other program is named in it, nor any of their file formats or
files, so nothing reads as taken from them. Blender is named only where code or art ported from it is credited (a line
saying "ported from Blender", and the third-party notices), as its licence asks. Platforms, libraries and the pen APIs
(Windows Ink, WinTab, Safari, Emscripten, Ruwa's credited stroke code) are not programs this means. Text files are read as they are, and the
documents and brushes kept as zips (.oanim, .oabrush) have each of their entries read too. The words are put together
here from their parts so this file doesn't find itself.

Only the files that ship are read (tools/release_files.py: what git tracks, and new files not yet committed,
less the private folder, the assistant's own files and the mutation checks), and this file itself is skipped.

Run with:  OpenAnimate --background --python tests/test_release_names.py
"""

import os
import re
import sys
import zipfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))
from release_files import ROOT, is_shipped, new_files, shipped_files  # noqa: E402


def _w(*parts):
    return "".join(parts)


BANNED = [
    _w("clip", r"\s*", "studio"),
    _w(r"\bC", "SP", r"\b"),
    _w("cel", "sys"),
    _w(r"\.s", r"ut\b"),
    _w("mo", "ho"),
    _w("lost", r"\s*", "marble"),
    _w("smith", r"\s*", "micro"),
    _w("anime", r"\s*", "studio"),
    _w("toon", r"\s*", "boom"),
    _w("harm", "ony"),
    _w("Deform", "Transform", "Out"),
    _w("GR", "_Deform"),
    _w("decoded from ", "its plugin"),
    _w(r"\b0x14", r"[0-9a-f]{7}\b"),
    _w("photo", "shop"),
    _w("pro", "create"),
    _w(r"\bkri", r"ta\b"),
    _w("illus", "trator"),
    _w(r"\bfig", r"ma\b"),
    _w(r"\bgi", r"mp\b"),
    _w("casca", "deur"),
    _w("my", r"\s*", "paint"),
    _w("houd", "ini"),
    _w("live", r"\s*", "2d"),
    _w("after", r"\s*", "effects"),
    _w("esoteric", r"\s*", "software"),
    _w("visual", r"\s*", "studio", r"\s*", "code"),
    _w(r"\bvs", r"\s*", r"code\b"),
]
# Names that are also ordinary words (or, Flash, our own app's): only as the program, in capitals.
CASED = [
    _w(r"\bCSP", r"\b"),
    _w(r"\bFla", r"sh\b"),
    # The company, not the XFL format's own namespace (ns.adobe.com/xfl), which the importer has to read.
    _w(r"\bAdo", r"be\b"),
    _w(r"\bAnimate ", r"CC\b"),
    _w(r"\bMa", r"ya\b"),
    _w(r"\bUn", r"real\b"),
    _w(r"\bUni", r"ty\b"),
    _w(r"\bAffi", r"nity\b"),
    _w(r"\bSub", r"stance\s+(3D|Painter|Designer)"),
    _w(r"\bRi", r"ve\b"),
    _w(r"\bChro", r"me\b"),
    _w(r"\bFre", r"sco\b"),
    _w(r"\bSpine\s+", r"(Pro|2D|Essential)"),
]
PATTERNS = [re.compile(p, re.IGNORECASE) for p in BANNED if not p.startswith(r"\bC")] + [re.compile(p) for p in CASED]
# Blender is credited where its code or art was ported, and only there.
# In capitals, or in a name (a_blender, x.blender); "the blender" is the GPU's blending unit, and a credit's Blender
# source path (source/blender/...) may run on to the next line.
BLENDER = re.compile(_w(r"\bBlen", r"der\b|[._]blen", r"der\b|\bblen", r"der[._]"))
BLENDER_CREDIT = re.compile(_w("ported from ", "blen", "der"), re.IGNORECASE)
BLENDER_FILES = {"THIRD_PARTY_NOTICES.md", "LICENSE"}
# The Python docs have one page for people who know its Python API, which has to name it, and the card that opens the page.
BLENDER_PAGE = {"tools/python_docs/pages/blender.md", "tools/python_docs/make_docs.py", "tests/test_python_docs.py"}
# Projects whose formulas the brush engine follows are credited in the notices, and only there.
NOTICE_ONLY = {_w(r"\bgi", r"mp\b"), _w(r"\bkri", r"ta\b"), _w("my", r"\s*", "paint")}
NOTICE_PATTERNS = [p for p in PATTERNS if p.pattern not in NOTICE_ONLY]

TEXT_EXT = {".cc", ".hh", ".h", ".c", ".cpp", ".py", ".js", ".html", ".css", ".json", ".md", ".txt", ".cmake",
            ".glsl", ".svg", ".ps1", ".bat", ".yml", ".yaml", ".toml", ".ini", ".cfg", ".xml", ".in"}
ZIP_EXT = {".oanim", ".oabrush", ".zip"}
# Nothing personal either: a folder under someone's user folder, an email address, or a place in the private folder.
PERSONAL = re.compile(r"[a-z]:[\\/]+users[\\/]+\w|/c/users/\w|/home/\w|[\w.+-]+@[\w-]+\.(?:com|net|org|io)\b", re.IGNORECASE)
PRIVATE = re.compile(r"\bprivate/\w|_mockup\.html")
PRIVATE_NAMED = {".gitignore", "tools/release_files.py"}


def hits_in(text, where, found):
    credits = where in BLENDER_FILES
    patterns = NOTICE_PATTERNS if credits else PATTERNS
    for number, line in enumerate(text.splitlines(), 1):
        if any(p.search(line) for p in patterns) or (
                not credits and where.removeprefix("(name) ") not in BLENDER_PAGE and BLENDER.search(line) and not BLENDER_CREDIT.search(line)) or PERSONAL.search(line) or (
                where not in PRIVATE_NAMED and PRIVATE.search(line)):
            found.append(f"{where}:{number}: {line.strip()[:120]}")


found = []
checked = 0
for rel in ("private/docs/SPEC.md", "private/reports/plan.md", "docs/SPEC.md", "CLAUDE.md", ".claude/skills/x/SKILL.md"):
    assert not is_shipped(rel), (rel, "stays private")
assert is_shipped("src/data/layer.hh")
for rel in shipped_files() + new_files():
    # (The iPad engine is made by a compiler, and in git only on the branch the Mac app is built from.)
    if rel in ("tests/test_release_names.py", "scripts/ipad/oa_engine.js"):
        continue
    path = os.path.join(ROOT, rel)
    # The file's own name and folders, whatever it holds.
    hits_in(rel, "(name) " + rel, found)
    ext = os.path.splitext(rel)[1].lower()
    if ext in TEXT_EXT or rel.endswith("CMakeLists.txt") or "." not in os.path.basename(rel):
        try:
            with open(path, encoding="utf-8") as f:
                hits_in(f.read(), rel, found)
            checked += 1
        except UnicodeDecodeError:
            pass
    elif ext in ZIP_EXT and not zipfile.is_zipfile(path):
        with open(path, encoding="utf-8", errors="replace") as f:
            hits_in(f.read(), rel, found)
        checked += 1
    elif ext in ZIP_EXT:
        with zipfile.ZipFile(path) as z:
            for entry in z.namelist():
                hits_in(entry, f"(name) {rel}!{entry}", found)
                if os.path.splitext(entry)[1].lower() in TEXT_EXT | {""}:
                    hits_in(z.read(entry).decode("utf-8", "replace"), f"{rel}!{entry}", found)
        checked += 1

assert checked > 100, ("too few files checked: is this the source tree?", checked)
assert not found, "names of other programs, or private things, in shipped files:\n" + "\n".join(found[:200])
print("release names: ok,", checked, "files")
