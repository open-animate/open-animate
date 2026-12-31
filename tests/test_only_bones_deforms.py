"""Move Only Bones on a drawing a deform bends too: the drawing stays where it showed, its lines between the points as well.
A deform isn't straight, so a point stored somewhere else to show where it did is bent, turned and stretched otherwise there:
its handles are undone by the bend it has there (they took the old place's, and the line kinked). With Curve, Cage and Mesh
Deform, the drawing's own and a group's, before and after the bones, and with shapes the same bones move.

Run with:  OpenAnimate --background --python tests/test_only_bones_deforms.py
"""

import math
import os

import oanim

ops = oanim.ops
layers = oanim.data.layers
doc = oanim.data.document

LINE = [(-0.7, 0.05), (-0.3, 0.3), (0.15, 0.1), (0.6, 0.25)]
METHODS = {"CURVE_DEFORM": [{"curve_method": "SMOOTH"}],
           "CAGE_DEFORM": [{"cage_method": "MEAN_VALUE"}, {"cage_method": "ENVELOPE"}],
           "MESH_DEFORM": [{"mesh_method": "CELLS"}, {"mesh_method": "POINTS"}]}


def find(name):
    return next(l for l in layers.all() if l.name == name)


def new_layer(name):
    ops.layer.new()
    layers.active.name = name
    return find(name)


def refresh(frame=10):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def outline(layer):
    points, _ = layer.evaluated_outline(0, steps=24)
    return [layer.to_document(p) for p in points]


def off(a, b):
    """How far the line `a` is from the line `b` at most (and back), whatever points each has."""
    def one(p, line):
        best = 1e9
        for q, r in zip(line, line[1:]):
            dx, dy = r[0] - q[0], r[1] - q[1]
            n = dx * dx + dy * dy
            t = max(0.0, min(1.0, ((p[0] - q[0]) * dx + (p[1] - q[1]) * dy) / n)) if n else 0.0
            best = min(best, math.hypot(p[0] - q[0] - t * dx, p[1] - q[1] - t * dy))
        return best
    return max(max(one(p, b) for p in a), max(one(p, a) for p in b))


def build(kind, settings, on_group, deform_first, shape_moves, below=False):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    assert ops.layer.new_bone() == {'FINISHED'}
    layers.active.name = "Rig"
    rig = find("Rig")
    ops.armature.bone_add(name="root", head_x="-1", head_y="0", tail_x="0", tail_y="0", parent="")
    ops.armature.bone_add(name="tip", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="root")
    line = new_layer("Line")
    # (An envelope takes each place from the edges around it and jumps halfway between them: a line along one edge.)
    envelope = settings.get("cage_method") == "ENVELOPE"
    line.add_curve([(x, 0.42 + 0.3 * y) for x, y in LINE] if envelope else LINE)
    # Made after the drawing it bends, and above it: the order it is put back in is not the list's.
    shape = new_layer("Shape")
    if kind == "CURVE_DEFORM":
        shape.add_curve([(-1, 0), (0, 0), (1, 0)])
    elif kind == "CAGE_DEFORM":
        assert shape.add_primitive("BOX", [(-1, -0.6), (1, 0.6)])
    else:
        assert shape.add_primitive("GRID", [(-1, -0.6), (1, 0.6)], columns=2, rows=2)
    for name in (("Shape", "Line") if below else ("Line", "Shape")) if shape_moves else ("Line",):
        layers.active = find(name)
        assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
        layers.active = find(name)
        assert ops.weight.automatic() == {'FINISHED'}
    line = find("Line")
    bent = line
    if on_group:
        layers.active = line
        assert ops.layer.new_group() == {'FINISHED'}
        layers.active.name = "Group"
        layers.active = find("Line")
        assert ops.layer.move_to_group(group=str(find("Group").id)) == {'FINISHED'}
        if find("Group").id not in [c.id for c in find("Rig").children]:
            layers.active = find("Group")
            assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
        bent = find("Group")
    layers.active = bent
    assert ops.object.modifier_add(type=kind) == {'FINISHED'}
    index = next(i for i, m in enumerate(bent.modifiers) if m["type"] == kind)
    bent.modifier_set(index, layer="Shape", shape=find("Shape").shapes[0][0], **settings)
    if not on_group:
        first = [m["type"] for m in bent.modifiers][0] == kind
        if first != deform_first:
            assert ops.object.modifier_move(index=str(index), direction="-1" if deform_first else "1") == {'FINISHED'}
        assert ([m["type"] for m in find("Line").modifiers][0] == kind) == deform_first
    # The shape bent, so the deform isn't the same everywhere.
    doc.frame_current = 10
    shape = find("Shape")
    for i, p in enumerate(shape.points):
        x, y = p["pos"] if isinstance(p, dict) else p[:2]
        shape.set_point(i, (x + 0.18 * math.sin(3 * y + x), y + 0.3 * math.sin(2.2 * x + 0.5)))
    refresh()


# How far the line may be off after a turn that moves it by a tenth or more: a line stored elsewhere under a strongly bent
# deform can't take its old shape to the last hair without points of its own there.
MOST = {"CURVE_DEFORM": 0.002, "CAGE_DEFORM": 0.004, "MESH_DEFORM": 0.0095}
# (OANIM_DEFORM_KIND: one kind's cases alone.)
only_kind = os.environ.get("OANIM_DEFORM_KIND")
for kind, methods in METHODS.items():
    if only_kind and kind != only_kind:
        continue
    for settings in methods:
        for on_group, deform_first in ((False, True), (False, False), (True, False)):
            for shape_moves in (False, True):
                case = (kind, settings, "group" if on_group else "own", "deform first" if deform_first else "bones first",
                        "shape on the bones" if shape_moves else "shape apart")
                build(kind, settings, on_group, deform_first, shape_moves)
                was = outline(find("Line"))
                moves = []
                for only in ("0", "1"):
                    layers.active = find("Rig")
                    ops.armature.select_none()
                    find("Rig").select_bone("tip")
                    ops.anim.keyframe_insert()
                    assert ops.armature.rotate(angle="12", posing="1", only_bones=only) == {'FINISHED'}
                    refresh()
                    moves.append(off(outline(find("Line")), was))
                    if only == "0":
                        ops.ed.undo()
                print("only_bones_deforms:", case, "off %.4f, on %.5f" % tuple(moves))
                # (Under its Armature, a deform by a shape the bones don't move puts the line where the shape is.)
                if on_group or deform_first or shape_moves:
                    assert moves[0] > 0.03, (case, "without it the line follows the bone", moves)
                assert moves[1] < MOST[kind], (case, "the line stays", moves)

# --- A shape below what it bends, both moved by the bones: put back first all the same --------------------------------------
for kind, methods in METHODS.items():
    for on_group in (False, True):
        build(kind, methods[0], on_group, not on_group, True, below=True)
        names = [l.name for l in layers.all()]
        assert names.index("Line") < names.index("Shape"), names
        was = outline(find("Line"))
        layers.active = find("Rig")
        ops.armature.select_none()
        find("Rig").select_bone("tip")
        ops.anim.keyframe_insert()
        assert ops.armature.rotate(angle="12", posing="1", only_bones="1") == {'FINISHED'}
        refresh()
        moved = off(outline(find("Line")), was)
        assert moved < MOST[kind], (kind, on_group, "the line stays, its shape put back before it", moved)
print("only_bones_deforms: ok")
