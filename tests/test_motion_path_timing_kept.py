"""The Motion Path tool asks what the timing chart and the Path Timing editor show several times a frame, and each ask
looked a big drawing over whole to say whether it is keyed (40 ms a frame on a 6000-point drawing). What a drawing's
channels say as a whole is kept between frames for the app's document and worked out again once it may have changed:
its keys, an undo step, its keying settings or its points. What shows is the same as worked out anew each time.

Run with:  OpenAnimate --background --python tests/test_motion_path_timing_kept.py
"""

import oanim

ops, doc, L, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm


def walks():
    return wm.motion_path_places()["drawing_walks"]


def shown():
    """The timing chart's rows (each label and its stretches) and the Path Timing editor's."""
    panel = wm.motion_path_timing_panel()
    return ([(t["label"], [(s["start"], s["end"], s["progress"]) for s in t["stretches"]])
             for t in wm.motion_path_timing()], panel and panel["label"])


def labels():
    """The chart's labels as kept, checked against what working everything out anew shows."""
    kept = shown()
    wm.motion_path_drawings_kept(False)
    anew = shown()
    wm.motion_path_drawings_kept(True)
    assert kept == anew, ("kept the same as worked out anew", kept, anew)
    rows, panel = kept
    assert panel == (rows[0][0] if rows else None), ("the Path Timing editor shows the chart's first row", kept)
    return [label for label, _ in rows]


def asked(times=20):
    """Asked as the frames go by with nothing changed: the drawings looked over whole for it."""
    first = shown()
    wm.motion_path_places_clear()
    for _ in range(times):
        assert shown() == first, (shown(), first)
        wm.profile_frame_end()
    return walks()


ops.wm.read_homefile()
doc.auto_key = True
lay = L.active
lay.add_curve([(i * 0.001, 0.0) for i in range(1000)])
for other in L:
    other.selected = other.id == lay.id
assert lay.key_whole_drawing, "on for new vector layers"
assert ops.wm.tool_motion_path() == {'FINISHED'}

# --- Unkeyed: looked over once, not on every ask -------------------------------------------------------------------
assert labels() == [], labels()
assert asked() == 0, "kept while nothing changes"
for f in (1, 2, 3):
    doc.frame_current = f
    assert labels() == []
doc.frame_current = 0
wm.motion_path_drawings_kept(False)
assert asked() >= 20, "(worked out anew, looked over on every ask)"
wm.motion_path_drawings_kept(True)

# --- Keyed: the drawing's row shows at once (keys changed), then is kept -------------------------------------------
doc.frame_current = 10
lay.set_point(5, (0.005, 1.0))
doc.frame_current = 0
wm.motion_path_places_clear()
assert shown()[0][0][0] == lay.name + " drawing", shown()
assert walks() >= 1, "keys changed: looked over again"
assert labels() == [lay.name + " drawing"], labels()
assert [(s[0], s[1]) for s in shown()[0][0][1]] == [(0, 10)], shown()
assert asked() == 0, "kept while nothing changes"

# --- Its frame 10 keys deleted (Alt I): unkeyed past the setup at once; undone, keyed again -------------------------
assert ops.anim.keyframe_insert() == {'FINISHED'}  # (an undo step holding the keys made above)
assert labels() == [lay.name + " drawing"], labels()
doc.frame_current = 10
assert ops.anim.keyframe_delete() == {'FINISHED'}
doc.frame_current = 0
assert 10 not in [k["frame"] for k in lay.keyframes("points[5].pos")]
assert labels() == [], ("nothing past the setup to retime", labels())
assert ops.ed.undo() == {'FINISHED'}
assert [k["frame"] for k in lay.keyframes("points[5].pos")] == [0, 10]
assert labels() == [lay.name + " drawing"], ("undone: keyed again", labels())
assert ops.ed.redo() == {'FINISHED'}
assert labels() == [], labels()
assert ops.ed.undo() == {'FINISHED'}
assert labels() == [lay.name + " drawing"], labels()

# --- Its keying settings: off, each picked point its own row; on again, the drawing's ------------------------------
lay.select_points([5])
lay.key_whole_drawing = False
assert labels() == [lay.name + " point 5"], ("keyed point by point: the point's own keys", labels())
lay.key_whole_drawing = True
assert labels() == [lay.name + " drawing"], labels()
assert asked() == 0

# --- A second drawing picked, unkeyed: the keyed one still shows, both kept ----------------------------------------
ops.layer.new()
two = L.active
two.add_curve([(i * 0.001, 0.5) for i in range(500)])
L.active = lay
for other in L:
    other.selected = other.id in (lay.id, two.id)
assert labels() == [lay.name + " drawing"], labels()
assert asked() == 0
# Keyed too: its own row beside, with every path shown.
doc.path_show_all = True
doc.frame_current = 20
two.set_point(3, (0.003, 0.9))
doc.frame_current = 0
assert labels() == [lay.name + " drawing", two.name + " drawing"], labels()
assert asked() == 0

# --- Points added: looked over again -------------------------------------------------------------------------------
wm.motion_path_places_clear()
lay.add_curve([(0.0, -1.0), (1.0, -1.0)])
shown()
assert walks() >= 1, "its points changed: looked over again"
assert labels() == [lay.name + " drawing", two.name + " drawing"], labels()

# Subdivided inside a script's operator (no undo step yet, no key, curve or shape more): looked over again all the same.
ops.layer.new()
three = L.active
three.add_curve([(i * 0.001, 1.2) for i in range(10)])
for other in L:
    other.selected = other.id == three.id
three.select_points([0, 1])
seen = []


class SubdivideAsked(oanim.types.Operator):
    idname = "test.subdivide_asked"
    label = "Subdivide and ask"

    def execute(self, context):
        shown()
        wm.motion_path_places_clear()
        shown()
        seen.append(walks())
        count = len(three.points)
        assert ops.mesh.subdivide() == {'FINISHED'}
        assert len(three.points) > count
        wm.motion_path_places_clear()
        shown()
        seen.append(walks())
        return {'FINISHED'}


oanim.utils.register_class(SubdivideAsked)
assert ops.test.subdivide_asked() == {'FINISHED'}
assert seen[0] == 0 and seen[1] >= 1, ("points added: looked over again", seen)
L.active = lay

# --- Keys deleted channel by channel: gone from the chart at once --------------------------------------------------
for other in L:
    other.selected = other.id == lay.id
assert shown()[0][0][0] == lay.name + " drawing"  # (kept, so only the keys changing has it looked over again)
for i in range(len(lay.points)):
    path = f"points[{i}].pos"
    try:
        keyed = any(k["frame"] == 10 for k in lay.keyframes(path))
    except KeyError:
        keyed = False
    if keyed:
        lay.keyframe_delete(path, 10)
assert shown()[0] == [], ("keys changed: looked over again", shown())
assert labels() == [], ("its frame 10 keys deleted: nothing past the setup to retime", labels())

# --- The key header and the rows' teal on a keyed drawing: its channels and key frames kept too ----------
# (The header asks its stretch several times a frame, each by every key frame of every channel of the drawing.)
ops.layer.new()
four = L.active
four.add_curve([(i * 0.001, -0.8) for i in range(1000)])
for other in L:
    other.selected = other.id == four.id
doc.frame_current = 10
four.set_point(2, (0.002, -0.5))
doc.frame_current = 5


def header():
    """The key header and each row's teal, as kept, checked against what working everything out anew shows."""
    def now():
        h = wm.timeline_key_header()
        return (h["mode"], h["label"], tuple(h["span"]),
                [(r["name"], r["teal"] and tuple(r["teal"]), tuple(map(tuple, r["teal_spans"])))
                 for r in wm.timeline_row_details()])
    kept = now()
    wm.motion_path_drawings_kept(False)
    anew = now()
    wm.motion_path_drawings_kept(True)
    assert kept == anew, ("kept the same as worked out anew", kept, anew)
    return kept


mode, label, span, rows = header()
assert mode == "PATH" and span == (0, 10), (mode, label, span)
assert any(name == "Drawing" and teal == (0, 10) for name, teal, _ in rows), ("its row shaded teal", rows)
for _ in range(5):
    assert header()[:3] == (mode, label, span)
wm.timeline_key_header()  # (turning keeping back on above let go of what was kept)
wm.timeline_row_details()
wm.motion_path_places_clear()
for _ in range(20):
    wm.timeline_key_header()
    wm.timeline_row_details()
    wm.profile_frame_end()
assert walks() == 0, ("kept while nothing changes", walks())
# A key added on 20: the stretch under the playhead on 15 is 10-20 at once.
doc.frame_current = 20
four.set_point(2, (0.002, -0.2))
doc.frame_current = 15
mode, label, span, rows = header()
assert mode == "PATH" and span == (10, 20), (mode, label, span)

# --- Keyed by an operator (I) on another drawing: its row shows at once ---------------------------------------------
ops.layer.new()
five = L.active
doc.frame_current = 0
five.add_curve([(i * 0.001, 0.8) for i in range(300)])
for other in L:
    other.selected = other.id == five.id
five.select_points([0, 1])
doc.path_show_all = True
assert five.name + " drawing" not in labels()
assert asked() == 0
doc.frame_current = 6
assert ops.anim.keyframe_insert() == {'FINISHED'}
assert five.name + " drawing" in labels(), labels()
assert asked() == 0

print("test_motion_path_timing_kept: OK")
