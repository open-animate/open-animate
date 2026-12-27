"""With Auto Keying off, a point, a handle or a bone moved on a frame where an action bone moves it stays where it was put, there and
on that frame reached again by way of any other; at rest it is as much further on. What the action keys are changes from
the setup: more of the edit went into it than was made, and only once frame 0 was next gone to.

Run with:  OpenAnimate --background --python tests/test_unkeyed_under_action.py
"""

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def bone(name="Arm"):
    return next(b for b in layers["Rig"].bones if b["name"] == name)


def get(what):
    line = layers["Line"]
    if what == "point":
        return line.points[0][1]
    if what == "handle":
        return line.evaluated_handles(0)[0][2][1] - line.points[0][1]
    return bone()["angle"] if what == "turn" else bone()["position"][1]


def put(what, by):
    line, to = layers["Line"], get(what) + by
    if what == "point":
        line.set_point(0, (line.points[0][0], to))
    elif what == "handle":
        # (Straight up from its point, so that it only gets longer.)
        line.place_handle(0, 0, "OUT", (line.points[0][0], line.points[0][1] + to))
    elif what == "turn":
        layers["Rig"].bone_set("Arm", angle=to)
    else:
        layers["Rig"].bone_set("Arm", position=(bone()["position"][0], to))


def build(what, share):
    """`what` moved .5 by the knob's action, the knob turned `share` of the way on frame 10."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for name, x, x2 in (("Knob", -0.3, -0.6), ("Arm", 1.0, 2.0)):
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y="0", tail_x=str(x2), tail_y="0", parent="") == FIN
    assert ops.layer.new() == FIN
    layers.active.name = "Line"
    if layers["Line"].parent is None:
        ops.layer.move_to_group(group=str(layers["Rig"].id))
    line = layers["Line"]
    line.add_curve([(0.0, 0.0), (0.5, 0.0)])
    line.place_handle(0, 0, "OUT", (0.0, 0.2))
    rest = bone("Knob")["angle"]
    layers.active = layers["Rig"]
    layers["Rig"].select_bone("Knob")
    assert ops.anim.action_new(name="Knob", action_bone="1") == FIN
    doc.frame_current = 10
    layers["Rig"].bone_set("Knob", angle=rest + 1.0)
    put(what, 0.5)
    doc.frame_current = 0
    layers.active = layers["Rig"]
    ops.anim.action_set(name="")
    doc.frame_current = 10
    layers["Rig"].bone_set("Knob", angle=rest + share)
    doc.frame_current = 0


for what in ("point", "handle", "turn", "place"):
    for share in (0.2, 0.5, 0.8):
        for by_way in (12, 0):
            build(what, share)
            rest = get(what)
            doc.frame_current = 10
            was = get(what)
            assert was - rest > 0.05, (what, share, "the action moves it", rest, was)
            doc.auto_key = False
            put(what, 0.1)
            assert ops.layer.new() == FIN
            seen = [get(what)]
            for frame in (by_way, 10, 0, 10):
                doc.frame_current = frame
                if frame == 10:
                    seen.append(get(what))
            assert all(abs(v - was - 0.1) < 1e-4 for v in seen), (what, share, by_way, "moved from", was, "by .1:", seen)
            doc.frame_current = 0
            assert abs(get(what) - rest - 0.1) < 1e-4, (what, share, by_way, "at rest", rest, get(what))
# --- The knob turned after such an edit, on the same frame: what the action adds follows it as it would have, no more
for what in ("point", "handle", "turn", "place"):
    build(what, 0.5)
    doc.frame_current = 10
    knob = bone("Knob")["angle"]
    plain = {}
    for turned in (0.0, 0.3, -0.4):
        layers["Rig"].bone_set("Knob", angle=knob + turned)
        assert ops.layer.new() == FIN
        plain[turned] = get(what)
    layers["Rig"].bone_set("Knob", angle=knob)
    doc.auto_key = False
    for n in (1, 2):
        put(what, 0.1)
        assert ops.layer.new() == FIN
        for turned in (0.3, -0.4, 0.0):
            layers["Rig"].bone_set("Knob", angle=knob + turned)
            assert ops.layer.new() == FIN
            now = get(what)
            assert abs(now - plain[turned] - 0.1 * n) < 1e-4, (what, "edit", n, "knob turned", turned, plain[turned], now)

# --- Then keyed, it is there on that frame, once, and frame 0 is as it was: whether the action moves it there or not
for what in ("point", "handle", "turn", "place"):
    for share in (0.0, 0.5, 1.0):
        for how in ("I", "Auto Keying", "whole drawing"):
            build(what, share)
            rest = get(what)
            line = layers["Line"]
            line.key_whole_drawing = how == "whole drawing"
            doc.frame_current = 10
            was = get(what)
            doc.auto_key = False
            put(what, 0.1)
            assert ops.layer.new() == FIN
            if how == "Auto Keying":
                doc.auto_key = True
                put(what, 0.1)
                assert ops.layer.new() == FIN
            else:
                for layer in ("Rig", "Line"):
                    ops.layer.select_none()
                    layers.active = layers[layer]
                    layers["Rig"].select_bone("Arm")
                    if how == "I" or layer == "Rig":
                        assert ops.anim.keyframe_insert() == FIN
                if how == "whole drawing":
                    # One point keyed keys the other's edit too.
                    ops.mesh.select_none()
                    line.select_points([1])
                    assert ops.mesh.points_keyframe() == FIN
            by = 0.2 if how == "Auto Keying" else 0.1
            seen = []
            for frame in (10, 0, 10, 20, 10):
                doc.frame_current = frame
                seen.append(get(what))
            assert abs(seen.pop(1) - rest) < 1e-4, (what, share, how, "at rest it was", rest)
            assert all(abs(v - was - by) < 1e-4 for v in seen), (what, share, how, "moved from", was, "by", by, seen)
print("Unkeyed under an action tests passed")
