"""Ctrl Tab's pie of tools: eight slots for each kind of layer, clockwise from the top, each a tool or nothing, kept for
every project. It opens on the tool used before the current one with that kind of layer (letting go of Ctrl in its middle, or a click there, picks it).
The menu itself needs a window: here its slots, what it opens on, and the operators it calls.

Run with:  OpenAnimate --background --python tests/test_tool_pie.py
"""

import json
import os
import tempfile

import oanim

wm, ops = oanim.wm, oanim.ops
doc, L = oanim.data.document, oanim.data.layers


def frame():
    """What the viewport does each frame."""
    wm.tool_follow_layer()


def use(tool):
    assert getattr(ops.wm, "tool_" + tool)() == {'FINISHED'}, tool
    frame()


def slots():
    return [s["tool"] for s in wm.tool_pie()["slots"]]


ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
ops.layer.new()
frame()

# --- A drawing's slots, clockwise from the top ------------------------------------------------------------------------
VECTOR = ["SELECT", "TRANSFORM_LAYER", "MOTION_PATH", "ANNOTATE", "SCULPT", "TRANSFORM_POINTS", "DRAW", "SHAPE"]
assert slots() == VECTOR, slots()
assert [s["label"] for s in wm.tool_pie()["slots"]] == \
    ["Select Box", "Transform Layer", "Motion Path", "Annotate", "Sculpt", "Transform Points", "Draw", "Shape"]
assert all(s["usable"] for s in wm.tool_pie()["slots"])

# --- The tool used before this one: lit to begin with, and what a click in the middle picks --------------------------
use("draw")
assert wm.tool_pie()["last"] == "SELECT" and wm.tool_pie()["lit"] == 0, wm.tool_pie()
use("sculpt")
assert wm.tool_pie()["last"] == "DRAW" and wm.tool_pie()["lit"] == 6, wm.tool_pie()
assert ops.wm.tool_last() == {'FINISHED'} and wm.tool() == "DRAW", "back to the last one"
frame()
assert wm.tool_pie()["last"] == "SCULPT"
assert ops.wm.tool_last() == {'FINISHED'} and wm.tool() == "SCULPT", "and forth"
frame()

# The same tool picked again is no change; nor is the Knife (K), which goes back.
use("sculpt")
assert wm.tool_pie()["last"] == "DRAW"
assert ops.mesh.knife() == {'FINISHED'}
frame()
assert wm.tool() == "KNIFE" and wm.tool_pie()["last"] == "DRAW", wm.tool_pie()
assert ops.wm.tool_pie_pick(slot="4") == {'FINISHED'}
frame()
assert wm.tool() == "SCULPT" and wm.tool_pie()["last"] == "DRAW", (wm.tool(), wm.tool_pie())

# The tools used for one go (the Knife, Select Layer) are kept in no slot.
for name in ("KNIFE", "SELECT_LAYER"):
    assert ops.wm.tool_pie_assign(slot="0", tool=name) == {'CANCELLED'}, name
assert wm.tool_pie()["slots"][0]["tool"] == "SELECT", wm.tool_pie()

# One that is in no slot is still the last one; no slot is lit.
use("cursor")
use("shape")
assert wm.tool_pie()["last"] == "CURSOR" and wm.tool_pie()["lit"] == -1, wm.tool_pie()
assert ops.wm.tool_last() == {'FINISHED'} and wm.tool() == "CURSOR"
frame()

# Away from frame 0 the drawing tools can't be used: the last one that can.
use("sculpt")
use("draw")
use("select")
doc.frame_current = 10
frame()
pie = wm.tool_pie()
assert pie["last"] == "SCULPT", pie
assert [s["usable"] for s in pie["slots"]] == [True] * 6 + [False] * 2, pie
assert ops.wm.tool_pie_pick(slot="6") == {'CANCELLED'} and wm.tool() == "SELECT", "Draw: the setup frame only"
assert ops.wm.tool_pie_pick(slot="5") == {'FINISHED'} and wm.tool() == "TRANSFORM_POINTS"
doc.frame_current = 0
frame()

# --- Other kinds of layer: their own slots and their own last tool --------------------------------------------------
vector = L.active
use("draw")
use("annotate")
use("sculpt")
use("annotate")
assert ops.layer.new_bone() == {'FINISHED'}
frame()
assert slots() == ["SELECT", "TRANSFORM_LAYER", "MOTION_PATH", "ANNOTATE", "SCULPT", "TRANSFORM_POINTS", None, None], slots()
assert wm.tool_pie()["slots"][6]["label"] == "", "an empty slot has no words"
assert ops.wm.tool_pie_pick(slot="6") == {'CANCELLED'}, "nothing in it"
frame()
assert wm.tool_pie()["last"] is None, ("only its own tool used yet, none of the drawing's", wm.tool_pie())
use("transform_bones")
L.active = vector
frame()
assert wm.tool() == "ANNOTATE" and wm.tool_pie()["last"] == "SCULPT", ("what was used with drawings", wm.tool_pie())

# --- A slot's tool changed, or taken out: for that kind of layer, whatever the project -----------------------------
assert ops.wm.tool_pie_assign(slot="2", tool="CURSOR") == {'FINISHED'}
assert ops.wm.tool_pie_assign(slot="7", tool="NONE") == {'FINISHED'}
want = VECTOR[:2] + ["CURSOR"] + VECTOR[3:7] + [None]
assert slots() == want, slots()
for bad in ({"slot": "8", "tool": "DRAW"}, {"slot": "-1", "tool": "DRAW"}, {"slot": "0", "tool": "PENCIL"},
            {"slot": "0", "tool": ""}):
    assert ops.wm.tool_pie_assign(**bad) == {'CANCELLED'}, bad
assert ops.wm.tool_pie_pick(slot="9") == {'CANCELLED'}
assert slots() == want, slots()
ops.wm.read_homefile(confirmed="1")
ops.layer.new()
frame()
assert slots() == want, ("another project", slots())
ops.layer.new_bone()
frame()
assert slots()[2] == "MOTION_PATH", ("a bone layer's are its own", slots())

# --- Written to a file and read back; what a file doesn't have is as the app comes ---------------------------------
ops.layer.new()
frame()
path = os.path.join(tempfile.mkdtemp(), "tool_pie.json")
assert oanim.wm._oanim.tool_pie_save(path)
saved = json.load(open(path, encoding="utf-8"))
assert saved["VECTOR"] == want and saved["BONE"][6] is None, saved
assert ops.wm.tool_pie_assign(slot="2", tool="SCULPT") == {'FINISHED'}
oanim.wm._oanim.tool_pie_load(path)
assert slots() == want, slots()
with open(path, "w", encoding="utf-8") as f:
    json.dump({"VECTOR": ["DRAW", "A_TOOL_TO_COME", 3, None, "SELECT", "SELECT", "CURSOR", "SHAPE"], "BONE": ["DRAW"]}, f)
oanim.wm._oanim.tool_pie_load(path)
assert slots() == ["DRAW", None, None, None, "SELECT", "SELECT", "CURSOR", "SHAPE"], slots()
with open(path, "w", encoding="utf-8") as f:
    f.write("not json")
oanim.wm._oanim.tool_pie_load(path)
assert slots() == VECTOR, ("a broken file: as the app comes", slots())

# --- Ctrl Tab is the pie's now, over the viewport; plain Tab still the setup frame's ----------------------------------
use("select")
doc.frame_current = 10
wm.event_simulate("TAB", ctrl=True, area="Viewport")
assert wm.tool() == "SELECT" and doc.frame_current == 10, (wm.tool(), doc.frame_current)
wm.event_simulate("TAB", area="Viewport")
assert doc.frame_current == 0, doc.frame_current

# --- Letting go of Ctrl ends it: the last tool in the middle, the slot pointed at out of it --------------------------
go = oanim.wm._oanim.pie_let_go
assert go(True, False, False, 3, False, True) == "MIDDLE", "not moved: the tool used before"
assert go(True, False, False, -1, False, True) == "MIDDLE", "in no slot too"
assert go(True, False, False, -1, False, False) == "CANCEL", "none used before: it closes"
assert go(True, True, True, 2, False, True) == "PICK", "the slot pointed at"
assert go(True, True, True, 2, True, True) == "CANCEL", "an empty slot: it closes"
assert go(True, False, True, -1, False, True) == "CANCEL", "back in the middle: it closes"
# The other pies stay open after a tap.
assert go(False, False, False, 3, False, True) == ""
assert go(False, True, True, 2, False, True) == "PICK" and go(False, True, True, 2, True, True) == ""
print("tool pie: ok")
