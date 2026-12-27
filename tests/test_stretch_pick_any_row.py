"""Alt click with the Motion Path tool in a timeline row that has no motion path (a layer's opacity, a bone's Dynamics
settings, the camera's zoom, a drawing keyed whole): its stretch is picked and shown in Path Timing, named after its row,
and its curve edited there as a path's is, while the path shown stays as it was and nothing of the row's is drawn. Shift
adds stretches of other rows. A row that only holds its values, and one of several timings, say why nothing was picked.

Run with:  OpenAnimate --background --python tests/test_stretch_pick_any_row.py
"""

import oanim

ops, layers, wm = oanim.ops, oanim.data.layers, oanim.wm

DONE, NOT = {'FINISHED'}, {'CANCELLED'}
assert ops.wm.read_homefile() == DONE
doc = oanim.data.document
doc.auto_key = True
doc.auto_freeze_keys = False
doc.motion_paths = True
doc.timeline_only_selected = False

# A moving, fading box; an arm with a Dynamics spring keyed.
assert ops.layer.new() == DONE
box = layers.active
box.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0)])
box.name = "Box"
box.key_whole_drawing = False
box_id = box.id
for f, x, o in ((10, 1.0, 0.5), (30, 3.0, 1.0)):
    doc.frame_current = f
    box.location_x = x
    box.opacity = o
doc.frame_current = 40
box.keyframe_insert("opacity")
doc.frame_current = 5
assert ops.wm.tool_motion_path() == DONE
assert ops.anim.motion_path_brush_set(brush="EDIT_TIMING") in (DONE, NOT)
box = layers.active


def pick(path, frame, layer=None, **more):
    return ops.anim.timeline_stretch_pick(frame=str(frame), layers=str(layer or box_id), path=path, **more)


def key(path, frame, layer=None):
    owner = next(l for l in layers if l.id == (layer or box_id))
    return next(k for k in owner.keyframes(path) if k["frame"] == frame)


def channels():
    return sorted((d["channel"], d["frame"]) for d in wm.motion_path_dots())


shown = [p["label"] for p in wm.motion_paths()]

# --- Its stretch picked, named, and nothing more drawn -------------------------------------------------------------------
assert pick("opacity", 20) == DONE
panel = wm.motion_path_timing_panel()
assert (panel["channel"], panel["start"], panel["end"]) == ("opacity", 10, 30), panel
assert panel["label"] == "Box \u203a Opacity", panel["label"]
assert not panel["still"]
assert channels() == [("opacity", 20)] and doc.frame_current == 20
assert [p["label"] for p in wm.motion_paths()] == shown, "the path shown stays"
h = wm.timeline_key_header()
assert h["mode"] == "PATH" and h["label"] == "Box \u203a Opacity  10-30", h
teal = {r["name"]: r["teal_spans"] for r in wm.timeline_row_details(as_shown=False) if r["teal_spans"]}
assert teal == {"Opacity": [(10, 30, True)]}, teal

# --- Its curve edited as a path's: presets, points, copy and paste, decimate; undone in one step -------------------------
at = dict(layer=str(box_id), channel="opacity", frame="20")
# (The keys made from Python go in with the first operator's step.)
assert ops.anim.motion_path_stretch_shape(layer=str(box_id), channel="opacity", frame="35", shape="EASE_IN") == DONE
steps = wm.undo_history()[1]
assert ops.anim.motion_path_stretch_shape(shape="EASE_IN", **at) == DONE
assert wm.undo_history()[1] == steps + 1
k = key("opacity", 30)
assert k["interp"] == "CUSTOM", k
assert key("position", 30)["interp"] != "CUSTOM", "the other rows keep their timing"
doc.frame_current = 20
eased = layers.active.opacity
assert 0.5 < eased < 0.74, ("slow at first, under halfway there", eased)
assert ops.ed.undo() == DONE
assert key("opacity", 30)["interp"] != "CUSTOM"
assert pick("opacity", 20) == DONE
assert ops.anim.timing_point_add(x="0.5", y="0.9", **at) == DONE
doc.frame_current = 20
assert abs(layers.active.opacity - (0.5 + 0.5 * 0.9)) < 0.02, layers.active.opacity
assert ops.anim.timing_interpolation_copy(**at) == DONE
curve = key("opacity", 30)["timing"]
assert ops.anim.timing_interpolation_paste(layer=str(box_id), channel="rotation", frame="20") == NOT, "no keys there"
doc.frame_current = 30
layers.active.rotation = 1.0
doc.frame_current = 20
assert ops.anim.timing_interpolation_paste(layer=str(box_id), channel="rotation", frame="20") == DONE
assert key("rotation", 30)["timing"] == curve
# On the path's own timing, and back: one curve for both kinds.
assert ops.anim.timing_interpolation_paste(layer=str(box_id), frame="20") == DONE
assert key("position", 30)["timing"] == curve

# --- Sculpt, Decimate, a tick slid and Alt S's scaling work on it too ----------------------------------------------------
def changes(name, **args):
    before = key("opacity", 30)
    assert getattr(ops.anim, name)(**{**at, **args}) == DONE, name
    assert key("opacity", 30) != before, name
    assert key("position", 30)["timing"] == curve, (name, "the path's timing kept")


changes("timing_sculpt", brush="GRAB", path="20,0.5;20,0.2", radius="6")
changes("motion_path_slide", progress="0.8", proportional="1", size="5")
changes("motion_path_scale_spacing", factor="0.5")
changes("timing_decimate", ratio="0.3")
changes("motion_path_key_interp", frame="30", interp="LINEAR")

# --- Shift adds another row's stretch: both teal, an edit to the active one reaches the other; Shift again lets go -------
assert pick("opacity", 20) == DONE
assert pick("rotation", 15, extend="1") == DONE
assert channels() == [("opacity", 20), ("rotation", 15)]
assert wm.motion_path_timing_panel()["channel"] == "rotation"
assert ops.anim.motion_path_stretch_shape(layer=str(box_id), channel="rotation", frame="15", shape="EASE_OUT") == DONE
assert key("rotation", 30)["interp"] == "CUSTOM"

# --- Two keys the same: the panel says the curve changes nothing --------------------------------------------------------
assert pick("opacity", 35) == DONE
panel = wm.motion_path_timing_panel()
assert (panel["start"], panel["end"], panel["still"]) == (30, 40, True), panel

# --- A key clicked: selected, its stretch shown; frame 0 the stretch after it; past the last key nothing changes ---------
assert pick("opacity", 30) == DONE
assert key("opacity", 30)["selected"] and not key("position", 30)["selected"]
assert wm.motion_path_timing_panel()["end"] == 30
assert pick("opacity", 0) == DONE
panel = wm.motion_path_timing_panel()
assert (panel["channel"], panel["start"], panel["end"]) == ("opacity", 0, 10), panel
assert not key("opacity", 30)["selected"]
assert pick("opacity", 60) == NOT
assert wm.motion_path_timing_panel()["end"] == 10

# --- The arrows go along the row's stretches ------------------------------------------------------------------------------
assert ops.anim.motion_path_timing_step(step="1") == DONE
panel = wm.motion_path_timing_panel()
assert (panel["channel"], panel["start"], panel["end"]) == ("opacity", 10, 30), panel

# --- Rows that only hold their values, and rows of several timings, say so -------------------------------------------------
doc.frame_current = 20
layers.active.keyframe_insert("visible")
doc.frame_current = 5
dots = channels()
assert layers.active.keyframes("visible"), "keyed"
assert pick("visible", 10) == NOT and channels() == dots and doc.frame_current == 5
assert ops.anim.motion_path_stretch_shape(layer=str(box_id), channel="visible", frame="10", shape="EVEN") == NOT
assert ops.anim.motion_path_stretch_shape(layer=str(box_id), channel="nonsense", frame="10", shape="EVEN") == NOT

# --- What needs a path refuses a channel -----------------------------------------------------------------------------------
before = key("opacity", 30)
assert ops.anim.motion_path_smooth_arc(layer=str(box_id), channel="opacity") == NOT
assert ops.anim.motion_path_slide(layer=str(box_id), channel="opacity", frame="20", x="1", y="1") == NOT
assert key("opacity", 30) == before

# --- Another layer made active lets the pick go ---------------------------------------------------------------------------
assert pick("opacity", 20) == DONE
assert ops.layer.new_bone() == DONE
panel = wm.motion_path_timing_panel()
assert not panel or panel["channel"] == "", panel
assert channels() == []
assert not [r for r in wm.timeline_row_details(as_shown=False) if r["name"] == "Opacity" and r["teal_spans"]]

# --- A bone's Dynamics setting: named by its bone and constraint ------------------------------------------------------------
rig = layers.active
rig_id = rig.id
doc.frame_current = 0
assert ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="0", tail_y="1", parent="") == DONE
assert ops.armature.constraint_add(type="DYNAMICS", bone="arm") == DONE
spring = 'bones["arm"].constraints[0].angle_spring.bounce'
doc.frame_current = 5
assert ops.anim.keyframe_toggle(layer=str(rig_id), paths=spring) == DONE
for f, b in ((10, 0.2), (30, 0.8)):
    doc.frame_current = f
    layers.active.bone_constraint_set("arm", 0, angle_spring={"bounce": b})
assert pick(spring, 20, rig_id) == DONE
panel = wm.motion_path_timing_panel()
assert (panel["channel"], panel["start"], panel["end"]) == (spring, 10, 30), panel
assert panel["label"].startswith("arm \u203a Dynamics: Angle"), panel["label"]
assert ops.anim.motion_path_stretch_shape(layer=str(rig_id), channel=spring, frame="20", shape="EASE_IN") == DONE
assert key(spring, 30, rig_id)["interp"] == "CUSTOM"
# Shift from there to a row of another layer: both picked.
assert pick("opacity", 35, extend="1") == DONE
assert channels() == [(spring, 20), ("opacity", 35)]
assert wm.timeline_key_header()["label"] == "2 stretches", wm.timeline_key_header()
assert pick("opacity", 37, extend="1") == DONE and channels() == [(spring, 20)], "Shift on the active one lets it go"

# --- The camera's zoom, let go of by a plain pick elsewhere as any row's ----------------------------------------------------
camera = oanim.data.camera
for f, z in ((10, 1.0), (30, 2.0)):
    doc.frame_current = f
    camera.zoom = z
    camera.keyframe_insert("zoom")
assert ops.anim.motion_path_brush_set(brush="EDIT_TIMING") in (DONE, NOT)
camera.selected = True
assert pick("zoom", 30, camera.id) == DONE
assert wm.motion_path_timing_panel()["channel"] == "zoom"
assert next(k for k in camera.keyframes("zoom") if k["frame"] == 30)["selected"]
assert pick("opacity", 20) == DONE
assert not next(k for k in camera.keyframes("zoom") if k["frame"] == 30)["selected"]
assert channels() == [("opacity", 20)]

# --- A drawing keyed whole, its layer not the active one: its Drawing row's one timing --------------------------------------
layers.active = box = next(l for l in layers if l.id == box_id)
box.key_whole_drawing = True
for f, dx in ((10, 0.3), (30, 0.9)):
    doc.frame_current = f
    box.set_point(0, (dx, 0.0))
layers.active = next(l for l in layers if l.id == rig_id)
doc.frame_current = 5
rows = wm.timeline_row_details(as_shown=False)
drawing = [i for i, r in enumerate(rows) if r["name"] == "Drawing" and r["stretch_pickable"]]
assert len(drawing) == 1, [r["name"] for r in rows]
assert ops.anim.timeline_stretch_pick(frame="20", layers=str(box_id), kinds="64") == DONE
panel = wm.motion_path_timing_panel()
assert panel and (panel["layer"], panel["start"], panel["end"]) == (box_id, 10, 30), panel

# --- A row of several timings asks for one of those inside -------------------------------------------------------------------
assert ops.anim.timeline_stretch_pick(frame="20", layers=str(box_id), kinds="1023") == NOT
panel = wm.motion_path_timing_panel()
assert panel and panel["layer"] == box_id, "what was picked stays"

print("stretch pick any row: ok")
