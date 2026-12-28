"""What is done to a frame-by-frame layer reaches every drawing it has, not only the one shown: applied modifiers, a new
rest pose, bones moved to another rig, mirroring, brushes and materials. Its timing is the timeline's being edited alone:
an action leaves the main one as it was. And copies, separated pieces and switches made of it show what it did.

Run with:  OpenAnimate --background --python tests/test_frames_every_drawing.py
"""

import json
import os
import tempfile
import zipfile

import oanim
import _oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {'FINISHED'}, {'CANCELLED'}
TMP = tempfile.mkdtemp()


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_freeze_keys = False
    doc.auto_key = True
    doc.frame_current = 0
    ops.draw.preset_load(name="Ink")


def go(frame):
    doc.frame_current = frame


def named(name):
    return [l for l in layers.all() if l.name == name][0]


def act(name):
    layers.active = named(name)


def edit():
    wm.set_edit_mode("EDIT_FRAME_0")


def blocks(name):
    return [(b["start"], b["length"], b["drawing"]) for b in named(name).exposures]


def stroke(y, x=0.0):
    rows = ["%f,%f,0.6,%f" % (x - 0.3 + 0.6 * i / 39, y, i / 100) for i in range(40)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=2.0 / 1080) == FIN


def height(name):
    layer = named(name)
    return round(layer.points[0][1], 2) if layer.point_count else None


def shown(name, frames=(1, 3, 5)):
    out = []
    for f in frames:
        go(f)
        out.append(height(name))
    return out


def drawings(name, ys=(0.1, 0.2, 0.3)):
    """The layer's drawings 1, 2, 3 on frames 1, 3, 5, each a line at its own height."""
    go(1)
    for i, y in enumerate(ys):
        if i:
            assert ops.fbf.drawing_new(step="2") == FIN
        act(name)
        edit()
        stroke(y)


def fbf(name, ys=(0.1, 0.2, 0.3)):
    assert ops.layer.new_fbf_vector() == FIN
    layers.active.name = name
    drawings(name, ys)


def rig(bones=(("arm", -0.5, 0.0),)):
    ops.layer.new_bone()
    layers.active.name = "Rig"
    for n, a, b in bones:
        ops.armature.bone_add(name=n, head_x=str(a), head_y="0", tail_x=str(b), tail_y="0", parent="")


def into(name, group):
    act(name)
    go(0)
    assert ops.layer.move_to_group(group=str(named(group).id) if group else "0") == FIN


def saved():
    path = os.path.join(TMP, "saved.oanim")
    assert ops.wm.save_copy(filepath=path) == FIN
    with zipfile.ZipFile(path) as z:
        return json.loads(z.read("document.json"))["document"]


def saved_layer(name):
    def walk(ls):
        for l in ls:
            yield l
            yield from walk(l.get("children", []))
    return [l for l in walk(saved()["layers"]) if l["name"] == name][0]


# --- An action's timing: placing a drawing in it leaves the main timeline as it was ------------------------------------
fresh()
rig()
ops.layer.new_fbf_vector()
layers.active.name = "F"
into("F", "Rig")
assert ops.fbf.drawing_new() == FIN
stroke(0.1)
assert ops.fbf.drawing_duplicate() == FIN
main = blocks("F")
act("Rig")
go(0)
assert ops.anim.action_new(name="Walk") == FIN
act("F")
go(5)
assert ops.fbf.drawing_place(drawing="2") == FIN
walk = blocks("F")
assert walk != main and walk[-1][2] == 2, (walk, main)
act("Rig")
assert ops.anim.action_set(name="") == FIN
assert blocks("F") == main, (blocks("F"), main)
assert ops.anim.action_set(name="Walk") == FIN
assert blocks("F") == walk, (blocks("F"), walk)

# --- In an action, one that shows nothing says so, and frame 0 stays every timeline's ----------------------------------
fresh()
rig()
fbf("F")
into("F", "Rig")
main, main_shown = blocks("F"), shown("F", (0, 1, 3, 5))
act("Rig")
go(0)
assert ops.anim.action_new(name="Walk") == FIN
act("F")
go(0)
assert ops.fbf.drawing_place(drawing="3") == FIN
assert shown("F", (0, 1, 9)) == [main_shown[0], 0.3, 0.3], shown("F", (0, 1, 9))
for f in (1, 3, 5):
    go(f)
    act("F")
    ops.fbf.block_clear(frame=str(f))
nothing = shown("F", (1, 3, 5, 9))
assert nothing == [None] * 4, nothing
act("Rig")
assert ops.anim.action_set(name="") == FIN
assert blocks("F") == main and shown("F", (0, 1, 3, 5)) == main_shown, (blocks("F"), main)

# --- An edit made on frame 0 in an action is for the first frame it plays, however often it is made ---------------------
fresh()
rig()
fbf("F")
into("F", "Rig")
act("Rig")
go(0)
assert ops.anim.action_new(name="Walk") == FIN
act("F")
for drawing, y in ((3, 0.3), (2, 0.2)):
    go(0)
    assert ops.fbf.drawing_place(drawing=str(drawing)) == FIN
    assert shown("F", (0, 1)) == [None, y], (drawing, shown("F", (0, 1)))

# --- One cleared in an action where frame 0 shows nothing either: nothing there, not the main timeline's ----------------
fresh()
rig()
fbf("F")
into("F", "Rig")
assert shown("F", (0,)) == [None]
main_shown = shown("F")
act("Rig")
go(0)
assert ops.anim.action_new(name="Walk") == FIN
act("F")
for f in (1, 3, 5):
    go(f)
    ops.fbf.drawing_place(drawing="3")
for f in (1, 3, 5):
    go(f)
    ops.fbf.block_clear(frame=str(f))
assert shown("F") == [None] * 3, shown("F")
act("Rig")
assert ops.anim.action_set(name="") == FIN
assert shown("F") == main_shown, shown("F")
assert ops.anim.action_set(name="Walk") == FIN
assert shown("F") == [None] * 3, (shown("F"), blocks("F"))
# (Saved so too: an action without a key of its own past frame 0 would play as if it left the layer alone.)
act("Rig")
assert ops.anim.action_set(name="") == FIN
keys = saved_layer("F").get("frame_keys_actions", {}).get("Walk", [])
assert [(k["frame"], k["value"]) for k in keys] == [(1, 0)], keys

# --- Deleting a drawing in an action takes it out of every timeline, and gives the action no keys of its own -----------
fresh()
rig()
fbf("F")
into("F", "Rig")
act("Rig")
go(0)
assert ops.anim.action_new(name="Walk") == FIN
act("F")
go(1)
assert ops.fbf.drawing_delete(drawing="2") == FIN
act("Rig")
assert ops.anim.action_set(name="") == FIN
assert [d["id"] for d in named("F").drawings] == [1, 3]
assert shown("F") == [0.1, None, 0.3], shown("F")
assert not any(saved_layer("F").get("frame_keys_actions", {}).values()), saved_layer("F")["frame_keys_actions"]

# --- Out of a Frame by Frame Group while an action is open: the main timeline and the action's both go along -----------
for out_of in ("Rig", ""):
    fresh()
    rig()
    ops.layer.new_fbf_group()
    layers.active.name = "G"
    ops.layer.new_fbf_vector()
    layers.active.name = "Line"
    drawings("Line")
    into("G", "Rig")
    before = shown("Line")
    act("Rig")
    go(0)
    assert ops.anim.action_new(name="W") == FIN
    act("Line")
    go(1)
    assert ops.fbf.drawing_place(drawing="3") == FIN
    in_action = shown("Line")
    act("Line")
    assert ops.layer.move_to_group(group=str(named("Rig").id) if out_of else "0") == FIN
    if out_of:
        assert shown("Line") == in_action, (shown("Line"), in_action)
    act("Rig")
    assert ops.anim.action_set(name="") == FIN
    assert shown("Line") == before, (out_of, shown("Line"), before)

# --- Into a group with the same main timing but another in an action: refused, saying which ---------------------------
fresh()
rig()
fbf("A")
into("A", "Rig")
act("Rig")
go(0)
assert ops.anim.action_new(name="W") == FIN
act("A")
go(1)
assert ops.fbf.drawing_place(drawing="3") == FIN
in_action = blocks("A")
act("Rig")
assert ops.anim.action_set(name="") == FIN
act("Rig")
ops.layer.new_fbf_group()
layers.active.name = "G"
if named("G").parent is None:
    into("G", "Rig")
act("G")
ops.layer.new_fbf_vector()
layers.active.name = "M"
drawings("M", (-0.1, -0.2, -0.3))
act("A")
ops.layer.move_to_group(group=str(named("G").id))
assert named("A").parent.name == "Rig", named("A").parent.name
act("Rig")
go(0)
assert ops.anim.action_set(name="W") == FIN
assert blocks("A") == in_action, (blocks("A"), in_action)

# --- Numbers past every frame there is are refused or held to what fits -------------------------------------------------
fresh()
fbf("F")
go(5)
act("F")
before = blocks("F")
assert ops.fbf.drawing_new(step="2147483647") == NO
assert ops.fbf.drawing_new(step="0") == NO
assert blocks("F") == before
ops.fbf.drawing_new(frame="2147483647", step="2")
ops.fbf.hold_set(frame="1", length="2147483647", push="1")
assert all(0 <= s < 3 << 20 and (n is None or n > 0) for s, n, _ in blocks("F")), blocks("F")

# --- Apply Modifier: every drawing keeps what it showed ------------------------------------------------------------------
fresh()
fbf("F")
go(0)
act("F")
assert ops.object.modifier_add(type="RESAMPLE") == FIN


def counts():
    out = []
    for f in (1, 3, 5):
        go(f)
        out.append(len(named("F").evaluated()[0]))
    return out


before = counts()
go(0)
act("F")
assert ops.object.modifier_apply(index="0") == FIN
assert counts() == before, (before, counts())

# --- A Boolean can't be applied where a drawing has nothing for what it adds to join: it would be gone from those frames --------------------
def outlines():
    """What shows of the target, or of the layer it is taken into, on each frame."""
    out = []
    for f in (0, 1, 2, 3, 5):
        go(f)
        out.append([sorted(tuple(round(v, 3) for v in p[:2]) for p in l.shown()[0]) for l in layers.all() if l.name in ("Target", "F")])
    go(0)
    return out


for operation in ("UNION", "SUBTRACT"):
    for second in ("shape", "line", "nothing", "gap"):
        fresh()
        assert ops.layer.new() == FIN
        layers.active.name = "Target"
        named("Target").add_primitive("CIRCLE", [(.5, -.2), (.9, .2)], fill=True)
        named("Target").set_shape_style(0, fill=(1, 0, 0, 1), has_outline=False)
        assert ops.layer.new_fbf_vector() == FIN
        layers.active.name = "F"
        for f in (1, 3):
            go(f)
            edit()
            if f > 1:
                assert ops.fbf.drawing_new(step="2") == FIN
            if f == 1 or second in ("shape", "gap"):
                named("F").add_primitive("BOX", [(-.6, -.5), (.1, .5)], fill=True)
                named("F").set_shape_style(0, fill=(.5, .6, .7, 1), has_outline=False)
            elif second == "line":
                named("F").add_curve([(-.6, -.5), (-.2, .3), (.1, -.4)], closed=False, fill=False)
        go(0)
        act("F")
        if second == "gap":
            go(1)
            assert ops.fbf.block_clear() == FIN
            assert [b[0] for b in blocks("F")] == [3], blocks("F")
            go(0)
        assert ops.object.modifier_add(type="BOOLEAN", targets="Target", operation=operation) == FIN
        before = outlines()
        act("F")
        said = ops.object.modifier_apply(index="0")
        assert said == (FIN if second == "shape" else NO), (operation, second, said)
        assert second == "shape" or (outlines() == before and len(named("F").modifiers) == 1), (operation, second)

# --- Apply Pose as Rest Pose with Keep Animation: drawings stay where they showed ---------------------------------------
fresh()
rig()
fbf("F")
into("F", "Rig")
assert ops.layer.parent_bone_set(bone="arm") == FIN
act("Rig")
go(1)
named("Rig").bone_set("arm", angle=0.5)


def places():
    out = []
    for f in (1, 3, 5):
        go(f)
        out.append([round(v, 3) for v in named("F").evaluated()[0][0][:2]])
    return out


before = places()
go(1)
act("Rig")
assert ops.armature.apply_pose_as_rest(keep_animation="1") == FIN
after = places()
assert all(abs(a - b) < 2e-3 for p, q in zip(before, after) for a, b in zip(p, q)), (before, after)

# --- A bone moved to a new rig takes along a layer weighted to it only in a drawing not shown ----------------------------
fresh()
rig((("arm", -0.5, 0.0), ("hand", 0.5, 1.0)))
ops.layer.new_fbf_vector()
layers.active.name = "Art"
into("Art", "Rig")
go(5)
stroke(0.0, 0.7)
ops.mesh.select_all()
assert ops.weight.automatic(points="ALL") == FIN
go(0)
act("Rig")
ops.armature.select_none()
named("Rig").select_bone("hand")
assert ops.armature.move_to_group(target="NEW") == FIN
assert named("Art").parent.name != "Rig", named("Art").parent.name
go(5)
held = {n for w in named("Art").weights for n, v in w.items() if v > 0}
assert held == {"hand"}, held

# --- Separate: the new layer holds only what was separated ---------------------------------------------------------------
fresh()
fbf("F")
go(3)
act("F")
edit()
ops.mesh.select_all()
assert ops.mesh.separate() == FIN
assert shown("F 1") == [None, 0.2, None], shown("F 1")
assert shown("F") == [0.1, None, 0.3], shown("F")

# --- Symmetrize across the middle mirrors every drawing --------------------------------------------------------------------
fresh()
ops.layer.new()
layers.active.name = "F"
named("F").add_curve([(-0.4, 0.1), (0.0, 0.3), (0.5, 0.1)])
assert ops.layer.convert_to_fbf() == FIN
go(3)
assert ops.fbf.drawing_new(mode="DUPLICATE", here="1") == FIN
go(0)
act("F")
assert ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == FIN
ends = []
for f in (0, 3):
    go(f)
    ends.append(round(min(p[0] for p in named("F").points), 2))
assert ends == [-0.5, -0.5], ends

# --- Copy and Paste into another file brings the materials of the drawings not shown ----------------------------------------
fresh()
fbf("F")
go(1)
act("F")
edit()
ops.mesh.select_all()
assert ops.material.new(name="Skin") == FIN


def linked(name):
    first = [d for d in saved_layer(name)["frame_drawings"] if d["id"] == 1][0]
    return [bool(s.get("material")) for s in first["drawing"]["shapes"]]


assert linked("F") == [True]
go(5)
act("F")
assert ops.layer.copy() == FIN
assert ops.wm.read_homefile(confirmed="1") == FIN
assert ops.layer.paste() == FIN
assert linked("F") == [True] and [m.get("name") for m in saved()["materials"]] == ["Skin"]

# --- Renaming a brush reaches the lines in every drawing, and in groups --------------------------------------------------------
fresh()
assert ops.brush.preset_add(name="Mine", target="TOOL") == FIN
assert ops.brush.preset_load(preset="Mine", target="TOOL") == FIN
ops.layer.new_group()
layers.active.name = "Group"
ops.layer.new()
layers.active.name = "In"
into("In", "Group")
act("In")
stroke(0.2)
fbf("F")
assert ops.brush.preset_edit(preset="Mine", name="Yours") == FIN
text = json.dumps(saved()["layers"])
assert '"Mine"' not in text and text.count('"Yours"') >= 4, text.count('"Yours"')

# --- Timing pasted on frame 0 in Pose: what shows is what shows when the frame is come back to -----------------------------
fresh()
fbf("A")
act("Layer 1")
go(0)
fbf("B", (-0.1,))
act("A")
ops.anim.keys_deselect_all()
assert ops.anim.keys_select(frame_start="1", frame_end="9", layers=str(named("A").id)) == FIN
assert ops.anim.keys_copy() == FIN
act("B")
for mode in ("POSE", "EDIT"):
    go(0)
    oanim.wm.set_edit_mode(mode)
    assert ops.anim.keys_paste() == FIN
    pasted = (named("B").point_count, blocks("B"))
    go(7)
    go(0)
    oanim.wm.set_edit_mode(mode)
    assert (named("B").point_count, blocks("B")) == pasted, (mode, pasted, named("B").point_count, blocks("B"))
    ops.ed.undo()

# --- Timing pasted from another layer: drawings this one hasn't show nothing, and drawing there makes one --------------------
fresh()
fbf("A")
act("Layer 1")
go(0)
fbf("B", (-0.1,))
act("A")
go(1)
ops.anim.keys_deselect_all()
assert ops.anim.keys_select(frame_start="1", frame_end="9", layers=str(named("A").id)) == FIN
assert ops.anim.keys_copy() == FIN
act("B")
go(10)
assert ops.anim.keys_paste() == FIN
have = [d["id"] for d in named("B").drawings]
assert all(d in have for _, _, d in blocks("B")), (blocks("B"), have)
go(12)
act("B")
stroke(0.4)
assert all(n is None or n > 0 for _, n, _ in blocks("B")), blocks("B")

# --- To a switch: driven once, not by the switch and its drawing both; a reference of it stops it ----------------------------
fresh()
named("Layer 1").opacity = 0.5
fbf("F")
go(0)
act("F")
source = [{"name": "a", "layer": named("Layer 1").id, "path": "opacity"}]
assert ops.anim.driver_add(layer=str(named("F").id), path="opacity", type="AVERAGE", vars=json.dumps(source)) == FIN
go(3)
assert abs(named("F").opacity - 0.5) < 1e-4
act("F")
assert ops.layer.convert_to_switch() == FIN
go(3)
assert abs(named("F").opacity * named("Drawing 2").opacity - 0.5) < 1e-4, (named("F").opacity, named("Drawing 2").opacity)
go(0)
named("Layer 1").opacity = 0.25
go(3)
assert abs(named("F").opacity * named("Drawing 2").opacity - 0.25) < 1e-4, (named("F").opacity, named("Drawing 2").opacity)
fresh()
fbf("F")
act("F")
go(0)
assert ops.layer.make_reference() == FIN
layers.active.name = "R"
before = shown("R")
act("F")
assert ops.layer.convert_to_switch() == NO
assert shown("R") == before

# --- One picked with its switch as that becomes frame by frame: its drawing, not a layer any more ---------------------------
fresh()
ops.layer.new_switch()
switch = layers.active
switch.name = "Sw"
for n in ("A", "B"):
    act("Sw")
    ops.layer.new()
    layers.active.name = n
    layers.active.add_curve([(0, 0), (1, 0), (1, 1)])
    ops.layer.move_to_group(group=str(named("Sw").id))
act("Sw")
for l in layers.all():
    l.select = l.name in ("Sw", "A", "B")
assert ops.layer.convert_to_fbf() == FIN
assert len(named("Sw").drawings) == 2

# --- A group converted to a switch while one of its layers is the active one: the switch is active then -------------------------
fresh()
assert ops.layer.new_fbf_group() == FIN
layers.active.name = "G"
assert ops.layer.new_fbf_vector() == FIN
layers.active.name = "Colour"
go(1)
stroke(0.1)
named("G").select = True
assert ops.layer.convert_to_switch() == FIN
assert layers.active.name == "G", layers.active.name

# --- Its drawings have no keys to be keyed whole ------------------------------------------------------------------------------------
fresh()
fbf("F")
assert ops.anim.key_whole_drawing_set(layer=str(named("F").id), on="1") == NO
assert not named("F").key_whole_drawing

# --- Duplicated layers share their drawings until one is changed: both are saved whole -----------------------------------------
fresh()
fbf("F")
go(0)
act("F")
assert ops.layer.duplicate() == FIN
copy = layers.active.name
assert copy != "F"
path = os.path.join(TMP, "two.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path) == FIN
doc, layers = oanim.data.document, oanim.data.layers
assert shown("F") == shown(copy) == [0.1, 0.2, 0.3], (shown("F"), shown(copy))

# --- Its shapes copied paste in another layer and in itself; keyed ones pasted or moved into it leave their keys ---------------
fresh()
A = layers.active
A.name = "A"
A.add_curve([(-0.3, 0.0), (0.0, 0.1), (0.3, 0.0)])
fbf("F")
go(3)
act("F")
ops.mesh.select_all()
assert ops.mesh.copy() == FIN
had = named("F").point_count
assert ops.mesh.paste() == FIN
assert named("F").point_count == 2 * had
act("A")
go(0)
ops.mesh.select_all()
assert ops.mesh.copy() == FIN
assert ops.mesh.paste() == FIN
act("F")
go(3)
ops.mesh.select_all()
assert ops.mesh.copy() == FIN
act("A")
had = A.point_count
assert ops.mesh.paste() == FIN
assert A.point_count == had + named("F").point_count


def near_place(name, i, place):
    p = named(name).points[i]
    return abs(p[0] - place[0]) + abs(p[1] - place[1]) < 1e-4


for how in ("paste", "move"):
    fresh()
    A = layers.active
    A.name = "A"
    A.add_curve([(-0.3, 0.0), (0.0, 0.1), (0.3, 0.0)])
    fbf("F")
    go(5)
    act("A")
    wm.set_edit_mode("POSE")
    A.set_point(0, (-0.3, 0.4))
    ops.mesh.select_all()
    go(1)
    go(5)
    assert A.keyframes("points[0].pos")
    had = named("F").point_count
    if how == "paste":
        assert ops.mesh.copy() == FIN
        act("F")
        assert ops.mesh.paste(keyframes="1") == FIN
    else:
        assert ops.mesh.move_to_layer(target=str(named("F").id)) == FIN
    F = named("F")
    assert F.point_count == had + 3
    assert not any(F.keyframes("points[%d].pos" % i) for i in range(F.point_count)), how
    assert near_place("F", had, (-0.3, 0.4)), (how, F.points[had])
    go(1)
    go(9)
    assert near_place("F", had, (-0.3, 0.4)), (how, F.points[had])

# --- A file whose timing names a drawing it hasn't: nothing shows there ----------------------------------------------------------------
fresh()
fbf("F")
path = os.path.join(TMP, "named.oanim")
assert ops.wm.save_copy(filepath=path) == FIN
with zipfile.ZipFile(path) as z:
    entries = [(i, z.read(i)) for i in z.infolist()]


def renamed(node):
    if isinstance(node, dict):
        if node.get("frame_by_frame"):
            for key in node["frame_keys"]:
                key["value"] = 9 if key["value"] == 3 else key["value"]
        for v in node.values():
            renamed(v)
    elif isinstance(node, list):
        for v in node:
            renamed(v)


broken = os.path.join(TMP, "broken.oanim")
with zipfile.ZipFile(broken, "w") as z:
    for info, data in entries:
        if info.filename == "document.json":
            whole = json.loads(data)
            renamed(whole)
            assert json.dumps(whole) != json.dumps(json.loads(data))
            data = json.dumps(whole)
        z.writestr(info.filename, data)
assert ops.wm.open_mainfile(filepath=broken, confirmed="1") == FIN
doc, layers = oanim.data.document, oanim.data.layers
assert {d for _, _, d in blocks("F")} == {1, 2}, blocks("F")

# --- The iPad is sent the drawing shown, with its picture ---------------------------------------------------------------------------
fresh()
assert ops.layer.new_fbf_raster() == FIN
stroke(0.1)
_oanim.ipad_view_reset()
text, blob, _ = _oanim.ipad_engine_view_message(1600, 900, 1 << 30)
sent = sorted(json.loads(text)["raster"])
assert sent and all(e.count("/") == 2 for e in sent), sent
assert b"/d1/" not in blob
wm.set_edit_mode("POSE")
assert json.loads(_oanim.ipad_engine_view_message(1600, 900, 1 << 30)[0])["frame"] == -1

# --- Key Whole Drawing set by a script on a drawing with no keys isn't kept, as a file reads it -------------------------------------
fresh()
assert ops.layer.new_fbf_vector() == FIN
layers.active.key_whole_drawing = True
assert ops.wm.save_copy(filepath=broken) == FIN
assert not layers.active.key_whole_drawing

print("test_frames_every_drawing: ok")
