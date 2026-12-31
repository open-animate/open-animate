"""The selected stretch, one for the key header, the timeline's rows, the timing chart and the Path Timing panel: with the
Motion Path tool, the stretch the picks are in (a dot's; a key's on the side of the playhead, arriving with the playhead
on it), teal on the row of the channel moving the picked dot (the row it is folded into when that is folded away);
picks in different stretches each teal, the active one (shown in Path Timing, the last picked on) lighter (the header
teal, "N stretches", editing them all; the panel's arrows stepping through them); with one stretch picked the panel's arrows pick the stretch beside. Alt click
between keys in a timeline row picks that row's dots on the frame (on a key, the key) and goes there; without the tool
it selects the stretch's end key.

Run with:  OpenAnimate --background --python tests/test_selected_stretch.py
"""

import oanim
oanim.data.document.path_show_all = True  # these tests look at several paths at once

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm

ops.wm.read_homefile()
oanim.data.document.path_show_all = True
doc.auto_key = True
doc.frame_current = 0
ops.layer.new_bone()
rig = layers.active
ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
for f, x, a in ((10, 1.0, 0.3), (20, 2.0, 0.6), (30, 3.0, 0.2)):
    doc.frame_current = f
    rig.bone_set("arm", position=(x, 0.5 * x), angle=a)
assert ops.anim.keyframe_insert() == {'FINISHED'}, "an undo step holding the keys"
doc.frame_current = 15
doc.path_all = True
assert ops.wm.tool_motion_path() == {'FINISHED'}
doc.motion_paths = False  # the tool shows the paths with the overlay off too: the stretch is there all the same
rig.select_bone("arm")
HEAD = dict(layer=str(rig.id), bone="arm", head="1")
TIP = dict(layer=str(rig.id), bone="arm")


def open_layer_rows():
    """Opens every folded Layer row (a layer's own properties), so its property rows show."""
    while True:
        rs = wm.timeline_row_details(True)
        i = next((i for i, r in enumerate(rs) if r["name"] == "Layer" and not r["open"]), None)
        if i is None:
            return
        assert wm.timeline_row_fold(i, True)


def rows():
    open_layer_rows()
    return wm.timeline_row_details(True)


def row(label):
    return next(i for i, r in enumerate(rows()) if r["label"] == label)


def teal():
    return {r["label"]: r["teal"] for r in rows() if r["teal"]}


def dots():
    return sorted((d["head"], d["frame"]) for d in wm.motion_path_dots())


def pos_keys():
    return {k["frame"]: k for k in rig.keyframes('bones["arm"].position')}


def selected():
    return [f for f, k in pos_keys().items() if k["selected"]]


def none():
    ops.anim.motion_path_select(none="1")


none()

# --- Nothing picked: the stretch under the playhead, teal on the moving channel's row alone ---------------------------
h = wm.timeline_key_header()
assert h["mode"] == "PATH" and not h["picked"] and tuple(h["span"]) == (10, 20), h
ARM = h["targets"][0][1]
# The arm's head: a tip has no path of its own (only free places do).
assert h["targets"] == [(rig.id, ARM, True, 0)], ("the arm's head", h)
assert teal() == {"Transform": (10, 20)}, ("the head moves: its Transform row, not Summary, Bones or the bone's", teal())

# The overlay on: the same.
doc.motion_paths = True
assert teal() == {"Transform": (10, 20)}, teal()
doc.motion_paths = False

# --- A picked dot: its stretch, on its channel's row; the panel shows it ---------------------------------------------
assert ops.anim.motion_path_select(frame="25", **HEAD) == {'FINISHED'}
h = wm.timeline_key_header()
assert h["mode"] == "PATH" and h["picked"] and tuple(h["span"]) == (20, 30), ("the dot's stretch, teal", h)
assert h["targets"] == [(rig.id, ARM, True, 0)], h
assert teal() == {"Transform": (20, 30)}, ("the head moves: its Transform row alone", teal())
p = wm.motion_path_timing_panel()
assert (p["head"], p["start"], p["end"], p["of"]) == (True, 20, 30, None), ("the panel shows it too", p)
# Folded away: the row it is folded into.
assert wm.timeline_row_fold(row("arm"), False)
assert teal() == {"arm": (20, 30)}, ("the bone's row, as its channels are folded into it", teal())
assert wm.timeline_row_fold(row("arm"), True)
assert teal() == {"Transform": (20, 30)}

# --- A picked key: the stretch on the playhead's side -----------------------------------------------------------------
none()
assert ops.anim.motion_path_select(frame="20", **HEAD) == {'FINISHED'}
for frame, span in ((15, (10, 20)), (20, (10, 20)), (25, (20, 30))):
    doc.frame_current = frame
    h = wm.timeline_key_header()
    assert h["mode"] == "PATH" and tuple(h["span"]) == span, ("playhead %d" % frame, h)
    # The key is the head path's: its row.
    assert teal() == {"Transform": span}, (frame, teal())
# The playhead after it: the header edits the stretch leaving it (the next key), the key itself kept as picked.
before = {f: k["interp"] for f, k in pos_keys().items()}
assert wm.timeline_key_header_call("anim.keys_interpolation_set", interp="LINEAR")
after = {f: k["interp"] for f, k in pos_keys().items()}
assert after[30] == "LINEAR" and after[20] == before[20], ("the stretch leaving the key", before, after)
assert selected() == [20], ("the picked key stays picked, the next isn't left selected", selected())
ops.ed.undo()
ops.ed.redo()
assert selected() == [20], ("the undo step holds the user's pick alone", selected())
doc.frame_current = 15

# --- Picks in different stretches: each teal, the active one lighter; "2 stretches", editing both; the panel steps ------
none()
assert ops.anim.motion_path_select(frame="15", **HEAD) == {'FINISHED'}
assert ops.anim.motion_path_select(frame="25", extend="1", **HEAD) == {'FINISHED'}
h = wm.timeline_key_header()
assert h["mode"] == "STRETCHES" and h["editing"] and h["label"] == "2 stretches", h
r, g, b = h["color"]
assert g > r + 40 and b > r + 40, ("teal", h["color"])
assert teal() == {"Transform": (20, 30)}, ("the active one, the last picked on", teal())
spans = {r["label"]: r["teal_spans"] for r in rows() if r["teal_spans"]}
assert spans == {"Transform": [(10, 20, False), (20, 30, True)]}, ("both, the active one marked", spans)
p = wm.motion_path_timing_panel()
assert (p["start"], p["of"]) == (20, (2, 2)), ("the last picked, 2 of 2", p)
assert ops.anim.motion_path_timing_step(step="1") == {'FINISHED'}
p = wm.motion_path_timing_panel()
assert (p["start"], p["of"]) == (10, (1, 2)), ("round to the first", p)
assert dots() == [(True, 15), (True, 25)], ("stepping keeps the picks", dots())
assert ops.anim.motion_path_timing_step(step="-1") == {'FINISHED'}
assert wm.motion_path_timing_panel()["of"] == (2, 2)
assert wm.timeline_key_header_call("anim.keys_interpolation_set", interp="STEP")
after = {f: k["interp"] for f, k in pos_keys().items()}
assert after[20] == "STEP" and after[30] == "STEP" and after[10] != "STEP", ("both stretches' keys", after)
ops.ed.undo()

# --- Other keys selected as well (not the paths' own): red, as before ------------------------------------------------
none()
assert ops.anim.motion_path_select(frame="15", **HEAD) == {'FINISHED'}
assert wm.timeline_key_press(row("Position"), rows()[row("Position")]["frames"][-1], shift=True)
h = wm.timeline_key_header()
assert h["mode"] == "SELECTED", ("the layer's own key too: red", h)
assert teal() == {}, teal()

# --- A dot on a path that isn't there (the tip's) is refused, the picks kept (two paths: test_stretch_pick_hidden_path) --
none()
assert ops.anim.motion_path_select(frame="15", **HEAD) == {'FINISHED'}
assert ops.anim.motion_path_select(frame="12", extend="1", **TIP) == {'CANCELLED'}, "the tip has no path"
assert ops.anim.motion_path_select(frame="12", **TIP) == {'CANCELLED'}
assert dots() == [(True, 15)], dots()
h = wm.timeline_key_header()
assert h["mode"] == "PATH" and h["label"] == "arm head  10-20" and len(h["targets"]) == 1, h

# --- One stretch picked: the panel's arrows pick the one beside, the frame going there ---------------------------------
none()
assert ops.anim.motion_path_select(frame="15", **HEAD) == {'FINISHED'}
assert ops.anim.motion_path_timing_step(step="1") == {'FINISHED'}
assert dots() == [(True, 25)] and doc.frame_current == 25, ("the next stretch picked", dots(), doc.frame_current)
assert tuple(wm.timeline_key_header()["span"]) == (20, 30)
p = wm.motion_path_timing_panel()
assert (p["head"], p["start"]) == (True, 20), p
assert ops.anim.motion_path_timing_step(step="-1") == {'FINISHED'}
assert dots() == [(True, 15)] and doc.frame_current == 15, (dots(), doc.frame_current)

# --- Alt click in a row: its dots on that frame, the frame going there; not an undo step -------------------------------
none()
steps = len(wm.undo_history()[0])
assert wm.timeline_row_alt_click(row("Transform"), 17)
assert dots() == [(True, 17)] and doc.frame_current == 17, ("the head's dot", dots(), doc.frame_current)
assert teal() == {"Transform": (10, 20)}
assert wm.timeline_row_alt_click(row("Transform"), 25, shift=True)
assert dots() == [(True, 17), (True, 25)] and doc.frame_current == 25, ("Shift adds another", dots())
# Only a single channel's row (or a chained one) picks a stretch: a bone's row, a folder, the Summary don't.
assert not wm.timeline_row_alt_click(row("arm"), 22), "a bone's row: its channels pick, not it"
assert dots() == [(True, 17), (True, 25)], ("nothing changed", dots())
summary = next(i for i, r in enumerate(rows()) if r["summary"])
assert not wm.timeline_row_alt_click(summary, 12), "the Summary"
assert not wm.timeline_row_alt_click(row(rig.name), 13), "the rig's row open: a heading, nothing to pick"
assert not wm.timeline_row_alt_click(row("Bones"), 12), "a folder"
assert [r["stretch_pickable"] for r in rows() if r["name"] in ("arm", "Bones", "Transform")] == [False, False, True]
assert wm.timeline_row_alt_click(row("Transform"), 20)
assert dots() == [] and selected() == [20] and doc.frame_current == 20, ("on a key: the key", dots(), selected())
assert len(wm.undo_history()[0]) == steps, "no undo step"
# Two quick Alt clicks are two picks: never a double-click keying the row.
assert wm.timeline_double_click_keys(True) and not wm.timeline_double_click_keys(False)
assert not wm.timeline_double_click_keys(True, alt=True), "an Alt double-click adds no keys"

# A row with no path traced (the bone layer's own position with Edit Layer off, the arm's turn: its tip has no path) picks
# its own timing, the path shown left as it was (test_stretch_pick_any_row).
none()
shown = [p["label"] for p in wm.motion_paths()]
for name, channel in (("Position", "position"), ("Angle", 'bones["arm"].angle')):
    assert wm.timeline_row_alt_click(row(name), 15), name
    assert [d["channel"] for d in wm.motion_path_dots()] == [channel] and selected() == [], wm.motion_path_dots()
    assert [p["label"] for p in wm.motion_paths()] == shown, wm.motion_paths()
none()
assert dots() == [] and selected() == []

# --- Without the Motion Path tool: the stretch's end key, the frame going there ----------------------------------------
assert ops.wm.tool_select() == {'FINISHED'}
assert wm.timeline_row_alt_click(row("Transform"), 23)
assert selected() == [30] and doc.frame_current == 23, (selected(), doc.frame_current)

# --- A key that isn't on the path (a turn, for a bone's head or a layer) ends no stretch of it ------------------------------
def kept_keys(layer, path):
    return {k["frame"]: k for k in layer.keyframes(path)}


ops.wm.read_homefile(confirmed="1")
doc.frame_current, doc.auto_key, doc.path_all = 0, True, True
still = layers.active
still.add_curve([(0, 0), (.3, 0), (.3, .3)], closed=True)
ops.layer.new_bone()
rig = layers.active
ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
for f in (8, 16, 24, 28, 40):
    doc.frame_current = f
    if f != 24:
        rig.bone_set("arm", position=(.01 * f, .02 * f))
        still.location_x = .02 * f
    if f in (8, 24, 40):
        rig.bone_set("arm", angle=.01 * f)
        still.rotation = float(f)
    assert ops.anim.keyframe_insert() in ({"FINISHED"}, {"CANCELLED"})
for layer, move, turn in ((rig, 'bones["arm"].position', 'bones["arm"].angle'), (still, "position", "rotation")):
    for path in (move, turn):
        layer.keyframe_delete(path, 16 if path == turn else 24)
        if path == turn:
            layer.keyframe_delete(path, 28)
    assert sorted(kept_keys(layer, move)) == [0, 8, 16, 28, 40], (layer.name, sorted(kept_keys(layer, move)))
    assert sorted(kept_keys(layer, turn)) == [0, 8, 24, 40], (layer.name, sorted(kept_keys(layer, turn)))
    ops.layer.select_none()
    layers.active = layer
    if layer is rig:
        layer.select_bone("arm")
    assert ops.wm.tool_motion_path() == {"FINISHED"}
    assert ops.anim.motion_path_brush_set(edit_layer="0" if layer is rig else "1") == {"FINISHED"}
    doc.frame_current = 22
    none()
    h, p = wm.timeline_key_header(), wm.motion_path_timing_panel()
    assert (p["start"], p["end"]) == (16, 28) and tuple(h["span"]) == (16, 28), (layer.name, h, p)
    was = kept_keys(layer, turn)
    assert wm.timeline_key_header_call("anim.keys_interpolation_set", interp="STEP")
    assert kept_keys(layer, move)[28]["interp"] == "STEP", (layer.name, kept_keys(layer, move)[28])
    assert kept_keys(layer, turn) == was, (layer.name, was, kept_keys(layer, turn))

assert ops.anim.motion_path_brush_set(edit_layer="0") == {"FINISHED"}

# --- Picked keys two paths share (a forearm's, its IK End's) stay picked through what the header does ------------------------
ops.wm.read_homefile(confirmed="1")
doc.frame_current, doc.auto_key, doc.path_all, doc.path_show_all = 0, True, True, True
ops.layer.new_bone()
rig = layers.active
ops.armature.bone_add(name="up", head_x="0", head_y=".6", tail_x=".1", tail_y="0")
ops.armature.bone_add(name="lo", head_x=".1", head_y="0", tail_x="0", tail_y="-.6", parent="up")
ops.armature.select_none()
assert ops.armature.ik_base_add(bone="up") == {"FINISHED"}
assert ops.armature.ik_end_add(bone="lo") == {"FINISHED"}
assert ops.armature.ik_pin_set(bone="lo", to="SCENE") == {"FINISHED"}
rig.select_bone("lo")
rest = rig.bones[1]["angle"]
for f, a in ((8, .2), (14, -.1), (20, .3), (30, .1)):
    doc.frame_current = f
    rig.bone_set("up", position=(.1 * a, .2 * a))
    rig.bone_set("lo", angle=rest + a)
    assert ops.anim.keyframe_insert() == {"FINISHED"}
assert ops.wm.tool_motion_path() == {"FINISHED"}
rig.select_bone("lo")
at = [r["name"] for r in wm.timeline_row_details(True)].index("Angle")
for frame in (25, 40):
    for key in (8, 14):
        doc.frame_current = frame
        assert wm.timeline_key_press(at, key)
        assert wm.timeline_key_header_call("anim.keys_interpolation_set", interp="LINEAR")
        picked = [f for f, k in kept_keys(rig, 'bones["lo"].angle').items() if k["selected"]]
        assert picked == [key], ("let go of by the header", frame, key, picked)

print("Selected stretch tests passed")
