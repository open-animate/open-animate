"""With Auto Keying off, edits on a frame that aren't keyed yet stay as they are while another property there is keyed or
unkeyed, and while keys are given another interpolation or moved: only going to another frame lets go of them."""

import oanim

ops, doc = oanim.ops, oanim.data.document


def near(a, b, tolerance=1e-4):
    return abs(a - b) <= tolerance


def drawing():
    return next(l for l in oanim.data.layers.all() if l.name == "Shape")


def rig():
    return next(l for l in oanim.data.layers.all() if l.name == "Rig")


def edit(by):
    layer, bones = drawing(), rig()
    layer.location_x += 0.3 * by
    layer.rotation += 20.0 * by
    layer.opacity -= 0.3 * by
    bones.bone_set("Arm", angle=bones.bone_pose("Arm")[2] + 0.5 * by)
    x, y = layer.points[1][:2]
    layer.set_point(1, (x, y + 0.3 * by))


def state():
    layer = drawing()
    return {"x": layer.location_x, "turn": layer.rotation, "opacity": layer.opacity,
            "arm": rig().bone_pose("Arm")[2], "point": layer.points[1][1]}


def scene():
    """Keys on 6 and 18, then an edit of each property on 12 that isn't keyed."""
    ops.wm.read_homefile(confirmed="1")
    for layer in list(oanim.data.layers.all()):
        oanim.data.layers.active = layer
        ops.layer.delete()
    doc.auto_key = True
    ops.layer.new_bone()
    bones = oanim.data.layers.active
    bones.name = "Rig"
    ops.armature.bone_add(name="Arm", head_x="1", head_y="0", tail_x="1.5", tail_y="0", parent="")
    ops.layer.new()
    layer = oanim.data.layers.active
    layer.name = "Shape"
    layer.add_primitive("BOX", [(-0.3, -0.3), (0.3, 0.3)], fill=True)
    layer.key_whole_drawing = False
    for frame, by in ((6, 0.2), (18, 0.1)):
        doc.frame_current = frame
        edit(by)
    doc.frame_current = 0
    doc.frame_current = 12
    doc.auto_key = False
    was = state()
    edit(1.0)
    ops.mesh.select_none()
    oanim.data.layers.active = drawing()
    drawing().select_points([1])
    return was


def lost(before, but=()):
    now = state()
    return {k: (before[k], now[k]) for k in before if k not in but and not near(before[k], now[k])}


# --- One property keyed, by its diamond or its row: the rest stay as they were put ---------------------
KEYS = {"a layer's place": lambda: ops.anim.keyframe_toggle(paths="position", layer=str(drawing().id)),
        "a point's place": lambda: ops.mesh.points_keyframe(what="POSITION"),
        "Key Whole Drawing": lambda: ops.anim.key_whole_drawing_set(layer=str(drawing().id), on="1"),
        "an interpolation": lambda: (ops.anim.keys_select(frame_start="18", frame_end="18"),
                                     ops.anim.keys_interpolation_set(interp="LINEAR"))[1],
        "keys moved": lambda: (ops.anim.keys_select(frame_start="18", frame_end="18"), ops.anim.keys_offset(frames="2"))[1]}
for name, key in KEYS.items():
    scene()
    put = state()
    assert key() == {"FINISHED"}, name
    assert not lost(put), (name, lost(put))
    # It stays the frame's alone until it is keyed.
    doc.frame_current = 13
    doc.frame_current = 12
    now = state()
    assert not near(now["turn"], put["turn"], 1.0), (name, "kept past the frame", now["turn"])

# --- Keyed one after another, each lands where it was put ----------------------------------------------
scene()
put = state()
ops.anim.keyframe_toggle(paths="position", layer=str(drawing().id))
ops.anim.keyframe_toggle(paths="rotation", layer=str(drawing().id))
ops.anim.keyframe_toggle(paths="opacity", layer=str(drawing().id))
ops.mesh.points_keyframe(what="POSITION")
doc.frame_current = 3
doc.frame_current = 12
assert not lost(put, but=("arm",)), lost(put, but=("arm",))

# --- A key taken away shows what the keys left give, an edit made over it with it; the rest stay --------
was = scene()
put = state()
ops.anim.keyframe_toggle(paths="position", layer=str(drawing().id))
drawing().location_x += 0.2
ops.anim.keyframe_toggle(paths="position", layer=str(drawing().id))
assert near(drawing().location_x, was["x"]), (drawing().location_x, was["x"])
assert not lost(put, but=("x",)), lost(put, but=("x",))

print("unkeyed edits stay: ok")
