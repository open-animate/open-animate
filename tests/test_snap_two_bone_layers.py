"""Snap (Shift S) with bones picked in a bone layer and in a bone group inside it: Selection to Grid, to Cursor, to Cursor with
Offset and to Active give what they give with the bones in one bone layer, and the cursor goes to the middle of them all.
On frame 0 (Edit, where an end can be picked alone) and posed, the group turned, sized or flipped, its bone hung from one of
the bones around it or on its own.

Run with:  OpenAnimate --background --python tests/test_snap_two_bone_layers.py
"""

import math

import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
FIN = {'FINISHED'}
BONES = {"stem": ((0.23, 0.34), (0.33, 1.24)), "leaf": ((1.37, 0.46), (1.87, 0.36)), "bud": ((-0.61, -0.72), (-0.21, -0.92))}
SNAPS = {
    "grid": lambda: ops.view.snap_selected_to_grid(),
    "cursor": lambda: ops.view.snap_selected_to_cursor(),
    "offset": lambda: ops.view.snap_selected_to_cursor(use_offset="1"),
    "active": lambda: ops.view.snap_selected_to_active(),
    "cursor to selected": lambda: ops.view.snap_cursor_to_selected(),
    "cursor to active": lambda: ops.view.snap_cursor_to_active(),
}


def at(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def into(layer, p):
    """Document place `p` in the layer's own space."""
    o, x, y = (layer.to_document(q) for q in ((0, 0), (1, 0), (0, 1)))
    a, b, c, d = x[0] - o[0], x[1] - o[1], y[0] - o[0], y[1] - o[1]
    u, v, det = p[0] - o[0], p[1] - o[1], a * d - b * c
    return (d * u - c * v) / det, (a * v - b * u) / det


def add(layer, name):
    layers.active = layer
    ops.armature.select_none()
    (hx, hy), (tx, ty) = (into(layer, p) for p in BONES[name])
    assert ops.armature.bone_add(name=name, head_x=str(hx), head_y=str(hy), tail_x=str(tx), tail_y=str(ty), parent="") == FIN


def places(home):
    out = {}
    for name, layer in home.items():
        b = next(b for b in layer.bones if b["name"] == name)
        out[name] = tuple(layer.to_document(b["head"])) + tuple(layer.to_document(b["tail"]))
    return out


def snapped(what, two, place, hung, frame, parts, picked=("leaf", "stem")):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    at(0)
    doc.auto_key = True
    assert ops.layer.new_bone() == FIN
    plant = layers.active
    plant.name = "Plant"
    home = {name: plant for name in BONES}
    if two:
        assert ops.layer.new_bone() == FIN
        layers.active.name = "Sprig"
        if layers["Sprig"].parent is None:
            assert ops.layer.move_to_group(group=str(plant.id)) == FIN
        plant, sprig = layers["Plant"], layers["Sprig"]
        for key, value in place.items():
            setattr(sprig, key, value)
        at(0)
        home = {"stem": plant, "leaf": sprig, "bud": sprig}
    for name, layer in home.items():
        add(layer, name)
    if hung:
        for name in ("leaf", "bud"):
            layers.active = home[name]
            more = {"parent_layer": str(home["stem"].id)} if two else {}
            assert ops.armature.bone_parent_set(bone=name, parent="stem", **more) == FIN
    at(0)
    if frame:
        # (Turned on it first, by the same in the document.)
        at(frame)
        for layer in {l.id: l for l in home.values()}.values():
            layers.active = layer
            ops.armature.select_none()
        home["stem"].select_bone("stem")
        layers.active = home["stem"]
        assert ops.armature.rotate(angle="20") == FIN
        at(frame)
    for layer in {l.id: l for l in home.values()}.values():
        layers.active = layer
        ops.armature.select_none()
    for name in picked:
        home[name].select_bone(name, extend=True, **({"part": parts[name]} if name in parts else {}))
    layers.active = home["stem"]
    wm.set_cursor((2.0, 3.0))
    done = SNAPS[what]()
    at(frame)
    shown = places(home)
    shown["cursor"] = tuple(wm.cursor())
    return done, shown


def same(a, b, what):
    assert a[0] == b[0], (what, a[0], b[0])
    off = {n: round(max(abs(p - q) for p, q in zip(a[1][n], b[1][n])), 4) for n in a[1]}
    assert max(off.values()) < 2e-3, (what, off, a[1], b[1])


for place in ({}, {"rotation": 40.0, "location_x": 0.7}, {"rotation": -25.0, "scale_x": 1.7, "scale_y": 1.7},
              {"scale_x": -1.0, "location_y": -0.4}):
    for hung in (False, True):
        for frame, parts in ((0, {}), (0, {"leaf": "TAIL"}), (0, {"stem": "HEAD", "leaf": "HEAD"}), (6, {})):
            for what in SNAPS:
                same(*(snapped(what, two, place, hung, frame, parts) for two in (False, True)), (what, place, hung, frame, parts))

# With none picked in the bone layer worked in, those in the group inside it are what is snapped, as G moves them.
for frame in (0, 6):
    for what in ("grid", "cursor", "cursor to selected"):
        done, shown = snapped(what, True, {"rotation": 40.0}, False, frame, {}, ("leaf", "bud"))
        was = snapped(what, False, {}, False, frame, {}, ("leaf", "bud"))
        assert done == FIN
        same(was, (done, shown), (what, frame, "the group's alone"))

print("snap two bone layers: ok")
