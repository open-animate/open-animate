"""Help > Report a Bug and Suggest a Feature: the pages' links with this computer filled in, what a report holds, and
the zip (only the details unless a copy of the open file is asked for).

Run with:  OpenAnimate --background --python tests/test_bug_report.py
"""

import os
import re
import shutil
import tempfile
import zipfile

import _oanim
import oanim

# Report a Bug opens its window; Suggest a Feature opens no browser in a background run.
assert not _oanim.bug_report_is_open()
assert oanim.ops.wm.report_bug() == {'FINISHED'}
assert _oanim.bug_report_is_open()
_oanim.bug_report_close()
assert oanim.ops.wm.suggest_feature() == {'FINISHED'}

# Manual and Python API Reference: links too, no browser here.
assert oanim.ops.wm.manual() == {'FINISHED'}
assert oanim.ops.wm.python_docs() == {'FINISHED'}

# Links: safe for a query, the version, system and graphics card filled in, the report page asking for the zip.
assert _oanim.url_query_encode("a b&c=d/\u00e9~_.-") == "a%20b%26c%3Dd%2F%C3%A9~_.-", _oanim.url_query_encode("a b&c=d/\u00e9")
system = _oanim.bug_report_system()
assert (system["os"].startswith("Windows ") if os.name == "nt" else "(kernel " in system["os"]), system
assert system["gpu"] == "", "no window, no graphics card"
assert "gpu=" not in _oanim.bug_report_url(), "an unknown card left out"
_oanim.bug_report_system_set("0.1.0", "Test Card 9000, OpenGL 4.6.0 Driver 1.2")
url = _oanim.bug_report_url()
assert url.startswith("https://openanimate.org/report.html?version=0.1.0&os=" + _oanim.url_query_encode(system["os"]) + "&gpu="), url
assert url.endswith("&gpu=Test%20Card%209000%2C%20OpenGL%204.6.0%20Driver%201.2&zip=1"), url
assert _oanim.idea_url() == "https://openanimate.org/idea.html?version=0.1.0", _oanim.idea_url()

# The details: this computer, then the Info log's newest 200 lines.
for _ in range(240):
    oanim.ops.wm.suggest_feature()
details = _oanim.bug_report_details()
head = details.split("\n")
assert head[0] == "Open Animate 0.1.0" and head[1] == system["os"] and head[2].startswith("Test Card 9000"), head[:3]
log = [line for line in head if re.match(r"\[(Info|Operator|Warning|Error)\] ", line)]
assert len(log) == 200, len(log)
assert "Info log (the newest 200 lines):" in details

# The zip: details alone unless asked; the open file's copy opens again as it was.
oanim.ops.layer.new()
layer = oanim.data.layers.active
layer.add_curve([(0.0, 0.0), (1.0, 0.5)])
layers = len(list(oanim.data.layers))
folder = tempfile.mkdtemp(prefix="oanim bug \u00e9 ")
path = _oanim.bug_report_make(folder)
assert os.path.dirname(path) == folder and re.fullmatch(r"Open Animate bug report \d{4}-\d\d-\d\d \d{6}\.zip",
                                                         os.path.basename(path)), path
with zipfile.ZipFile(path) as z:
    assert z.namelist() == ["details.txt"], z.namelist()
    assert z.read("details.txt").decode().startswith("Open Animate 0.1.0\n")
path = _oanim.bug_report_make(folder, include_file=True, include_screenshot=True)
with zipfile.ZipFile(path) as z:
    names = z.namelist()
    assert names == ["details.txt", "Untitled.oanim"], ("no picture without a window", names)
    copy = os.path.join(folder, "copy.oanim")
    with open(copy, "wb") as f:
        f.write(z.read("Untitled.oanim"))
assert not [n for n in os.listdir(folder) if n.startswith("copy ")], "the copy made on the way is gone"
assert oanim.ops.wm.open_mainfile(filepath=copy, confirmed="1") == {'FINISHED'}
assert len(list(oanim.data.layers)) == layers, "the copy holds the open file"

# After a crash: the zip holds its report and dump under their own names, the details its text; the offer waits till
# the app shows it, and Report a Bug from the menu afterwards is an ordinary report.
crashes = os.path.join(folder, "crashes")
os.makedirs(crashes)
crash_txt = os.path.join(crashes, "crash_20261218-120000.txt")
with open(crash_txt, "w", encoding="utf-8", newline="") as f:
    f.write("Open Animate crashed on 2026-12-18 at 12:00:00\nCall stack (most recent first):\n   0  here\n")
with open(crash_txt[:-4] + ".dmp", "wb") as f:
    f.write(b"MDMP" + bytes(1000))
path = _oanim.bug_report_make(folder, crash_report=crash_txt)
with zipfile.ZipFile(path) as z:
    assert z.namelist() == ["details.txt", "crash_20261218-120000.txt", "crash_20261218-120000.dmp"], z.namelist()
    assert z.read("crash_20261218-120000.dmp") == b"MDMP" + bytes(1000)
    assert z.read("crash_20261218-120000.txt").decode().startswith("Open Animate crashed on")
path = _oanim.bug_report_make(folder, crash_report=crash_txt, include_dump=False)
with zipfile.ZipFile(path) as z:
    assert z.namelist() == ["details.txt", "crash_20261218-120000.txt"], ("the dump only when asked", z.namelist())
shown = _oanim.bug_report_details(crash_report=crash_txt)
assert shown.startswith(_oanim.bug_report_details().split("Info log")[0]), "the same details first"
assert "Crash report (crash_20261218-120000.txt):\nOpen Animate crashed on" in shown, shown[-200:]
try:
    _oanim.bug_report_make(folder, crash_report=os.path.join(crashes, "gone.txt"))
    raise AssertionError("a crash report that isn't there is said, not left out")
except ValueError as e:
    assert "gone.txt" in str(e), e

assert not _oanim.bug_report_crash_waiting() and not _oanim.bug_report_is_open()
_oanim.bug_report_crash_offer(crash_txt)
assert _oanim.bug_report_crash_waiting() and not _oanim.bug_report_is_open(), "it waits for the app"
_oanim.bug_report_crash_show()
assert _oanim.bug_report_is_open() and not _oanim.bug_report_crash_waiting()
assert _oanim.bug_report_crash() == crash_txt and not _oanim.bug_report_has_screenshot()
_oanim.bug_report_close()
assert oanim.ops.wm.report_bug() == {'FINISHED'}
assert _oanim.bug_report_is_open() and _oanim.bug_report_crash() == "", "the menu's report is about no crash"
_oanim.bug_report_close()
_oanim.bug_report_crash_show()
assert not _oanim.bug_report_is_open(), "shown once"

# Preferences: Ask After a Crash on and the pointer to Help > Report a Bug not shown yet, both kept through the JSON.
import json
prefs = json.loads(_oanim.preferences_json())
assert prefs["ask_after_crash"] is True and prefs["report_hint_shown"] is False, prefs
prefs["ask_after_crash"] = False
prefs["report_hint_shown"] = True
assert _oanim.preferences_load_json(json.dumps(prefs))
back = json.loads(_oanim.preferences_json())
assert back["ask_after_crash"] is False and back["report_hint_shown"] is True
_oanim.preferences_factory()
assert "Ask to Report It" in _oanim.preferences_search_rows("bug report crash"), _oanim.preferences_search_rows("crash")

shutil.rmtree(folder, ignore_errors=True)

print("bug report: ok")
