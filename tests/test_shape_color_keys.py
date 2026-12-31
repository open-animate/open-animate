"""Shape colours keyed: Fill Color and Line Color each as one property of four numbers (r, g, b, a) on a shape. Keyed by
hand first, then as any other: a change on a later frame is keyed, between keys the colour goes from one to the other,
frame 0 keeps the setup. Saved exactly, undone, in actions, copied and pasted with the shape, mirrored, followed by a
reference, let go of when the shape is linked to a material, and never drawn past 0 to 1.

Run with:  OpenAnimate --background --python tests/test_shape_color_keys.py
In a window too, it checks the pictures.
"""
import json
import pathlib
import tempfile
import zipfile

import oanim
from oanim import _oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
DONE, NOT = {"FINISHED"}, {"CANCELLED"}
FILL, LINE = "shapes[0].fill_color", "shapes[0].line_color"
RED, BLUE, GREEN = (1.0, 0.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0), (0.0, 1.0, 0.0, 1.0)
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_shape_color_keys_"))


def close(a, b, eps=1e-4):
    return len(a) == len(b) and all(abs(x - y) < eps for x, y in zip(a, b))


def fresh(name="Art", fill=RED):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    layer = layers.active
    layer.name = name
    layer.add_curve([(-.5, -.5), (.5, -.5), (.5, .5), (-.5, .5)], closed=True, fill=True)
    layer.set_shape_style(0, fill=fill, line=(0, 0, 0, 1))
    # (An undo step, so undoing goes back to here.)
    ops.mesh.select_none()
    ops.mesh.select_all()
    return layer


def fill(layer, shape=0):
    return layer.shape_style(shape)["fill"]


def line(layer, shape=0):
    return layer.shape_style(shape)["line"]


def frames(layer, path=FILL):
    return [k["frame"] for k in layer.keyframes(path)]


def toggle(layer, path=FILL):
    return ops.anim.keyframe_toggle(layer=str(layer.id), paths=path)


def red_to_blue(path=FILL, **kind):
    """A square whose colour goes from red on frame 0 to blue on frame 10."""
    layer = fresh()
    setting = "fill" if path == FILL else "line"
    layer.set_shape_style(0, **{setting: RED})
    doc.frame_current = 10
    layer.set_shape_style(0, **{setting: BLUE})
    assert toggle(layer, path) == DONE
    layer.keyframe_set(path, 10, interp="LINEAR", **kind)
    return layer


# --- By hand first: a colour never keyed is a plain setting, on every frame ---------------------------
layer = fresh()
doc.frame_current = 10
layer.set_shape_style(0, fill=GREEN)
doc.frame_current = 0
assert close(fill(layer), GREEN) and layer.keyframes(FILL) == [] and layer.key_frames == [], layer.keyframes(FILL)
assert layer.field_state(FILL)[0] == "NONE"
# Nor by I, which keys the layer's own properties.
layer.keyframe_insert(frame=10)
assert layer.keyframes(FILL) == [] and layer.keyframes("position") != []

# --- Its key button: a key here and the setup on frame 0, all four numbers, the line's left alone ------
layer = red_to_blue()
assert frames(layer) == [0, 10] and layer.keyframes(LINE) == []
assert [k["value"] for k in layer.keyframes(FILL)] == [RED, BLUE], layer.keyframes(FILL)
for part in "rgba":
    assert frames(layer, FILL + "." + part) == [0, 10], part
assert layer.field_state(FILL)[0] == "KEYED"
doc.frame_current = 5
assert close(fill(layer), (.5, 0, .5, 1)), fill(layer)
assert layer.field_state(FILL)[0] == "ANIMATED"
doc.frame_current = 0
assert close(fill(layer), RED), "frame 0 keeps the setup"
doc.frame_current = 30
assert close(fill(layer), BLUE)

# --- From then on a change is keyed, its four numbers together though one changed --------------------
layer.set_shape_style(0, fill=(0, 0, 1, .5))
doc.frame_current = 31
assert frames(layer) == [0, 10, 30], frames(layer)
for part in "rgba":
    assert frames(layer, FILL + "." + part) == [0, 10, 30], part
doc.frame_current = 20
assert close(fill(layer), (0, 0, 1, .75), .01) or 0.5 < fill(layer)[3] < 1.0, fill(layer)
# Only looking at frames keys nothing.
for f in (3, 7, 0, 25):
    doc.frame_current = f
assert frames(layer) == [0, 10, 30]

# --- Its keys taken off, one frame at a time, then the last with the setup's --------------------------
doc.frame_current = 30
assert toggle(layer) == DONE and frames(layer) == [0, 10]
assert layer.keyframe_delete(FILL, 10) and layer.keyframes(FILL) == []
doc.frame_current = 0
assert close(fill(layer), RED), fill(layer)
assert not layer.keyframe_delete(FILL, 10)
# Unkeyed again, it is a plain setting again.
doc.frame_current = 10
layer.set_shape_style(0, fill=GREEN)
doc.frame_current = 12
assert layer.keyframes(FILL) == [] and close(fill(layer), GREEN)

# --- Python: by the whole colour or one number, all four are keyed -----------------------------------
layer = fresh()
layer.keyframe_insert(LINE + ".g", frame=4)
assert frames(layer, LINE) == [0, 4] and frames(layer, LINE + ".a") == [0, 4] and layer.keyframes(FILL) == []
for bad in ("shapes[7].fill_color", "shapes[0].fill_color.x"):
    try:
        layer.keyframe_insert(bad, frame=4)
        raise SystemExit("keyed " + bad)
    except KeyError:
        pass

# --- Undo -------------------------------------------------------------------------------------------
layer = fresh()
doc.frame_current = 10
assert toggle(layer) == DONE
layers["Art"].set_shape_style(0, fill=BLUE)
assert ops.mesh.select_none() == DONE
assert frames(layers["Art"]) == [0, 10] and close(fill(layers["Art"]), BLUE)
assert ops.ed.undo() == DONE and close(fill(layers["Art"]), RED), fill(layers["Art"])
assert ops.ed.undo() == DONE and layers["Art"].keyframes(FILL) == [], layers["Art"].keyframes(FILL)
assert ops.ed.redo() == DONE and frames(layers["Art"]) == [0, 10]

# --- Saved and opened exactly, and only where there are any ------------------------------------------
layer = red_to_blue()
doc.frame_current = 7
odd = (.1234567, .7654321, .3333333, .9)
layer.set_shape_style(0, fill=odd)
doc.frame_current = 8
wanted, shown = layer.keyframes(FILL), fill(layer)
path = str(folder / "colors.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == DONE
with zipfile.ZipFile(path) as z:
    name = next(n for n in z.namelist() if n.endswith(".json"))
    text = z.read(name).decode("utf-8")
assert '"fill_color_r_keys"' in text and '"fill_color_a_keys"' in text and "line_color_r_keys" not in text
assert ops.wm.open_mainfile(filepath=path) == DONE
layer = layers["Art"]
assert layer.keyframes(FILL) == wanted and doc.frame_current == 8 and fill(layer) == shown, (fill(layer), shown)
doc.frame_current = 9
assert frames(layer) == [0, 7, 10], "opening it keyed nothing"

# --- An overshooting curve never leaves 0 to 1, nor reads as an edit --------------------------------
layer = fresh(fill=(.1, .9, .5, 1))
doc.frame_current = 20
layer.set_shape_style(0, fill=(1, 0, .5, 1))
assert toggle(layer) == DONE
layer.keyframe_set(FILL, 20, interp="BACK", ease="SINE", overshoot=4.0)
past = False
for f in range(21):
    doc.frame_current = f
    got = fill(layer)
    assert all(0.0 <= v <= 1.0 for v in got), (f, got)
    past = past or 0 < f < 20 and (got[0] == 1.0 or got[1] == 0.0)
assert past and frames(layer) == [0, 20], frames(layer)

# --- The timeline: one row each, its keys moved, copied and taken off as one ------------------------
layer = red_to_blue()
layer.keyframe_insert(LINE, frame=10)
rows = [r[1] for r in wm.timeline_rows()]
assert sum("Fill Color" in r for r in rows) == 1 and sum("Line Color" in r for r in rows) == 1, rows
assert ops.anim.keys_select(frame_start="10", layers=str(layer.id), path=FILL) == DONE
assert [k["frame"] for k in layer.keyframes(FILL + ".b") if k["selected"]] == [10]
assert not any(k["selected"] for k in layer.keyframes(LINE))
assert _oanim.timeline_key_header()["count"] == 1, "one key, though it is four numbers'"
assert ops.anim.keys_offset(frames="5") == DONE
assert frames(layer) == [0, 15] and frames(layer, FILL + ".a") == [0, 15] and frames(layer, LINE) == [0, 10]
assert ops.anim.keys_interpolation_set(interp="STEP") == DONE
assert "1 key" in " ".join(map(str, wm.banner_report())), wm.banner_report()
assert [_oanim.layer_keyframes(layer.id, FILL + "." + p)[1]["interp"] for p in "rgba"] == ["STEP"] * 4
assert ops.anim.keys_copy() == DONE
assert "Copied 1 key" in " ".join(map(str, wm.banner_report())), wm.banner_report()
doc.frame_current = 25
assert ops.anim.keys_paste() == DONE and frames(layer) == [0, 15, 25], frames(layer)
assert layer.keyframes(FILL)[2]["value"] == BLUE
assert ops.anim.keys_delete() == DONE and frames(layer) == [0, 15] and frames(layer, FILL + ".g") == [0, 15]
# Pinned, its row is there once under Pinned too.
layer.pin_channel(FILL)
assert layer.channel_pinned(FILL)
rows = wm.timeline_rows()
assert sum("Fill Color" in r[1] and r[3] for r in rows) >= 1 and sum("Fill Color" in r[1] for r in rows) == 2, rows
layer.pin_channel(FILL, False)
assert not layer.channel_pinned(FILL)

# --- Actions: a colour in one plays there, the main timeline's is as it was ---------------------------
assert ops.wm.read_homefile(confirmed="1") == DONE
doc.frame_current = 0
assert ops.layer.new_bone() == DONE
rig = layers.active
ops.armature.bone_add(name="dial", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
assert ops.layer.new() == DONE
face = layers.active
face.add_curve([(-.5, -.5), (.5, -.5), (.5, .5), (-.5, .5)], closed=True, fill=True)
face.set_shape_style(0, fill=RED)
assert ops.layer.move_to_group(group=str(rig.id)) == DONE
layers.active = rig
rig.select_bone("dial")
assert ops.anim.action_new(name="dial", action_bone="1") == DONE
doc.frame_current = 10
rig.bone_set("dial", angle=1.0)
face.set_shape_style(0, fill=BLUE)
assert toggle(face) == DONE and frames(face) == [0, 10]
doc.frame_current = 0
assert ops.anim.action_set(name="") == DONE
assert face.keyframes(FILL) == [] and close(fill(face), RED), (face.keyframes(FILL), fill(face))
# Turning the bone plays it that far: the colour is what the action makes it, and isn't taken for an edit.
doc.frame_current = 20
rig.bone_set("dial", angle=1.0)
doc.frame_current = 21
doc.frame_current = 20
assert close(fill(face), BLUE, 1e-3), fill(face)
assert face.keyframes(FILL) == [], face.keyframes(FILL)
doc.frame_current = 0
assert close(fill(face), RED), fill(face)

# --- Materials: linked, a shape's colours are its material's ----------------------------------------
layer = red_to_blue()
doc.frame_current = 5
ops.mesh.select_all()
assert ops.material.new(name="Skin") == DONE
assert layer.keyframes(FILL) == [] and close(fill(layer), (.5, 0, .5, 1)), fill(layer)
for f in (0, 10, 5):
    doc.frame_current = f
    assert close(oanim.data.materials[0]["fill"], (.5, 0, .5, 1)) and close(fill(layer), (.5, 0, .5, 1)), f
assert toggle(layer) == NOT and layer.keyframes(FILL) == []
try:
    layer.keyframe_insert(FILL, frame=5)
    raise SystemExit("a linked shape's colour was keyed")
except ValueError as why:
    assert "material" in str(why), why
ops.mesh.select_all()
assert ops.material.unlink() == DONE and toggle(layer) == DONE and frames(layer) == [0, 5]
# Linking one that is keyed: the material stays as it is, the shape takes its look on every frame.
layer.add_curve([(1, 1), (2, 1), (2, 2), (1, 2)], closed=True, fill=True)
layer.set_shape_style(1, fill=GREEN)
doc.frame_current = 9
layer.keyframe_insert("shapes[1].fill_color", frame=9)
ops.mesh.select_none()
layer.select_points([4, 5, 6, 7])
assert ops.material.assign(material="Skin") == DONE and layer.keyframes("shapes[1].fill_color") == []
assert close(oanim.data.materials[0]["fill"], (.5, 0, .5, 1)) and close(fill(layer, 1), (.5, 0, .5, 1))

# A file that has both (made by a script): the material's look, and nothing goes into it as frames go by.
path = str(folder / "linked.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == DONE
with zipfile.ZipFile(path) as z:
    data = json.loads(z.read("document.json"))
shape = next(l for l in data.get("document", data)["layers"] if "drawing" in l)["drawing"]["shapes"][1]
assert shape["material"], shape
for part, (a, b) in zip("rgba", zip(RED, BLUE)):
    shape["fill_color_%s_keys" % part] = [{"frame": 0, "value": a}, {"frame": 10, "value": b}]
with zipfile.ZipFile(path, "w") as z:
    z.writestr("document.json", json.dumps(data))
assert ops.wm.open_mainfile(filepath=path) == DONE
layer = layers["Art"]
for f in (0, 10, 5, 9):
    doc.frame_current = f
    ops.mesh.select_all()
    assert close(oanim.data.materials[0]["fill"], (.5, 0, .5, 1)), (f, oanim.data.materials[0]["fill"])
    assert close(fill(layers["Art"], 1), (.5, 0, .5, 1)), (f, fill(layers["Art"], 1))
assert layers["Art"].keyframes("shapes[1].fill_color") == []

# --- Sides: a layer symmetrized plays its colour on the other one, and with Mirror X on a change to one goes to both -----
layer = fresh("Ear_L")
doc.frame_current = 10
layer.set_shape_style(0, fill=BLUE)
assert toggle(layer) == DONE
layer.keyframe_set(FILL, 10, interp="LINEAR")
doc.frame_current = 0
layer.location_x = -1.0
ops.mesh.select_all()
assert ops.layer.symmetrize() == DONE
other = layers["Ear_R"]
assert frames(other) == [0, 10], other.keyframes(FILL)
doc.frame_current = 5
assert close(fill(other), (.5, 0, .5, 1)), fill(other)
layer = layers["Ear_L"]
layers.active = layer
assert ops.layer.mirror_x_set(on="1") == DONE
# (The first change on a frame just gone to, not a key of it yet when the other side is looked at.)
doc.frame_current = 20
layer.set_shape_style(0, fill=GREEN)
assert ops.mesh.select_none() == DONE
assert close(fill(layers["Ear_L"]), GREEN) and close(fill(layers["Ear_R"]), GREEN), fill(layers["Ear_R"])
assert frames(layers["Ear_L"]) == frames(layers["Ear_R"]) == [0, 10, 20], frames(layers["Ear_R"])
# With keys of their own on each side, going to another frame isn't a change to either, and a change still goes over.
assert ops.layer.mirror_x_set(on="0") == DONE
doc.frame_current = 15
layers["Ear_R"].set_shape_style(0, fill=RED)
ops.mesh.select_all()
assert frames(layers["Ear_R"]) == [0, 10, 15, 20] and frames(layers["Ear_L"]) == [0, 10, 20]
assert ops.layer.mirror_x_set(on="1") == DONE
wanted = layers["Ear_R"].keyframes(FILL), layers["Ear_L"].keyframes(FILL)
for f in (3, 20, 0, 12, 15):
    doc.frame_current = f
    ops.mesh.select_all()
    ops.mesh.select_none()
    assert (layers["Ear_R"].keyframes(FILL), layers["Ear_L"].keyframes(FILL)) == wanted, f
doc.frame_current = 30
layers["Ear_L"].set_shape_style(0, fill=BLUE)
ops.mesh.select_all()
ops.mesh.select_none()
assert close(fill(layers["Ear_R"]), BLUE) and frames(layers["Ear_R"]) == [0, 10, 15, 20, 30], layers["Ear_R"].keyframes(FILL)
assert frames(layers["Ear_L"]) == [0, 10, 20, 30], frames(layers["Ear_L"])

# --- A reference shows its original's colour as it plays; recoloured, it keeps its own -----------------
layer = red_to_blue()
layer.name = "Original"
doc.frame_current = 0
assert ops.layer.make_reference() == DONE
copy = layers.active
for f, color in ((0, RED), (5, (.5, 0, .5, 1)), (10, BLUE)):
    doc.frame_current = f
    assert close(fill(copy), color) and copy.reference_overrides()["looks"] == {}, (f, fill(copy))
assert toggle(copy) == NOT and copy.keyframes(FILL) == []
assert "original" in " ".join(map(str, wm.banner_report())), wm.banner_report()
assert ops.layer.reference_swap_color(**{"from": "1,0,0,1", "to": "0,1,0,1", "line": "0"}) == DONE
for f in (0, 5, 10):
    doc.frame_current = f
    assert close(fill(copy), GREEN), (f, fill(copy))
    assert not close(fill(layer), GREEN), "the original keeps its own"
# Broken, one that follows keeps the motion as its own.
doc.frame_current = 0
ops.layer.select_none()
layers.active = layer
assert ops.layer.make_reference() == DONE
loose = layers.active
assert ops.layer.break_reference() == DONE
doc.frame_current = 5
assert close(fill(loose), (.5, 0, .5, 1)) and frames(loose) == [0, 10], (fill(loose), loose.keyframes(FILL))

# --- Copied with the shape: Keyframes on, its colours' come; off, the look it had -------------------
for keys in ("1", "0"):
    layer = red_to_blue()
    doc.frame_current = 5
    ops.mesh.select_all()
    assert wm.event_simulate("C", ctrl=True, area="Viewport")
    assert ops.layer.new() == DONE
    layers.active.name = "Other"
    doc.frame_current = 5
    assert ops.mesh.paste(keyframes=keys) == DONE, keys
    other = layers["Other"]
    if keys == "1":
        assert frames(other) == [0, 10], other.keyframes(FILL)
        doc.frame_current = 10
        assert close(fill(other), BLUE)
    else:
        assert other.keyframes(FILL) == [], other.keyframes(FILL)
        for f in (0, 5, 10):
            doc.frame_current = f
            assert close(fill(other), (.5, 0, .5, 1)), (f, fill(other))

# Duplicated, both play it.
layer = red_to_blue()
doc.frame_current = 0
assert ops.layer.duplicate() == DONE
twin = layers.active
doc.frame_current = 5
assert twin.id != layers["Art"].id and close(fill(twin), (.5, 0, .5, 1)) and frames(twin) == [0, 10]

# --- What is drawn: the file exported, and in a window the picture --------------------------------------
W, H = 480, 270


def drawn(f):
    doc.frame_current = f
    path = folder / ("frame%d.svg" % f)
    assert ops.export.svg(filepath=str(path)) == DONE
    return path.read_text(encoding="utf-8").lower()


layer = red_to_blue()
layer.set_shape_style(0, has_outline=False)
for f, code in ((0, "#ff0000"), (5, "#800080"), (10, "#0000ff")):
    assert code in drawn(f) or (f == 5 and "#7f007f" in drawn(f)), (f, code)
pictures = False
for f, want in ((0, (255, 0, 0)), (5, (128, 0, 128)), (10, (0, 0, 255)), (5, (128, 0, 128))):
    doc.frame_current = f
    # (`fresh` off: the canvas kept from the last frame is drawn over where something changed.)
    got = _oanim.render_kept(W, H, 90.0, 0.0, 0.0, fresh=False, touch=True, final=True)
    if got:
        at = (H // 2 * W + W // 2) * 4
        assert max(abs(a - b) for a, b in zip(got[0][at:at + 3], want)) <= 2, (f, tuple(got[0][at:at + 3]), want)
        pictures = True
print("shape color keys: ok" + ("" if pictures else " (no GL, the pictures weren't checked)"))
