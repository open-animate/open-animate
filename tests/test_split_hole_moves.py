"""A shape that falls in two (a point its halves share deleted, or Separate Fills) keeps a hole on both when it can come over
either: by an action or an action bone's, by a bone the two follow otherwise, between two keys, a deform, or on a live copy
with points of its own. It looks as it did on every frame. Where nothing moves the one against the other, a whole drawing
moved among it, the hole goes with the half it is over alone. Halves an Exclude can come over stay one shape: beside
either, a copy of it would be a fill.

Run with:  OpenAnimate --background --python tests/test_split_hole_moves.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE, STOPPED = {'FINISHED'}, {'CANCELLED'}
PLACES = [(x / 20 + .003, y) for x in range(-15, 16) for y in (.004, .13)]
FRAMES = range(0, 13)


def art():
    return layers["Art"]


def push():
    """What was changed by a script recorded, as going to another frame does."""
    at = doc.frame_current
    doc.frame_current = 30
    doc.frame_current = at


def scene(gap, op="SUBTRACT", hole_x=-.35):
    """In a rig with one bone, a shape of two halves (they meet in a point, or not with `gap`), and a sub shape on the left
    one; the sub shape's points."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Rig"
    assert ops.armature.bone_add(name="B1", head_x="0", head_y="-.9", tail_x="0", tail_y="-.6") == DONE
    push()
    assert ops.layer.new() == DONE
    layers.active.name = "Art"
    if art().parent is None:
        assert ops.layer.move_to_group(group=str(layers["Rig"].id)) == DONE
    layer = art()
    layer.add_curve([(-.6, -.2), (-.1, -.2), (-gap, 0), (-.1, .2), (-.6, .2)], closed=True, fill=True)
    layer.add_curve([(.6, .2), (.1, .2), (gap, 0), (.1, -.2), (.6, -.2)], closed=True, fill=True)
    ops.mesh.select_none()
    if gap:
        ops.mesh.select_all()
        assert ops.mesh.join_fills() == DONE
    else:
        layer.select_points([2, 7])
        assert ops.mesh.merge() == DONE
    first = art().point_count
    layer.add_curve([(hole_x - .1, -.1), (hole_x + .1, -.1), (hole_x + .1, .1), (hole_x - .1, .1)], closed=True, fill=True)
    whole, hole = art().shape_ids
    assert ops.mesh.shape_parent_set(shape=str(hole), parent=str(whole)) == DONE
    assert ops.mesh.shape_op_set(shape=str(hole), op=op) == DONE
    push()
    return list(range(first, first + 4))


def pick(points):
    ops.layer.select_none()
    layers.active = art()
    art().selected = True
    ops.mesh.select_none()
    art().select_points(points)


def pose_bone(frame, **pose):
    wm.set_edit_mode("POSE")
    doc.frame_current = frame
    layers["Rig"].bone_set("B1", **pose)
    push()


def edit_action(name):
    ops.layer.select_none()
    layers.active = layers["Rig"]
    assert ops.anim.action_set(name=name) == DONE


def by_action(points, bone=False, x=".7"):
    layers.active = layers["Rig"]
    layers["Rig"].select_bone("B1")
    assert ops.anim.action_new(name="B1" if bone else "Over", **({"action_bone": "1"} if bone else {})) == DONE
    doc.frame_current = 10
    if bone:
        layers["Rig"].bone_set("B1", angle=.5)
        push()
    pick(points)
    assert ops.mesh.translate(move_x=x, move_y="0") == DONE
    doc.frame_current = 0
    edit_action("")
    if bone:
        pose_bone(10, angle=.5)


def by_bone(hole):
    pick(hole)
    layers["Rig"].select_bone("B1")
    assert ops.weight.assign(weight="1") == DONE
    pose_bone(10, position=(.7, -.9))


def by_key(points, x):
    wm.set_edit_mode("POSE")
    doc.frame_current = 10
    pick(points)
    assert ops.mesh.translate(move_x=str(x), move_y="0") == DONE


def look(name="Art"):
    """Where it is filled, on every frame."""
    out = {}
    for frame in FRAMES:
        doc.frame_current = frame
        layer = layers[name]
        roots = [s for s in range(layer.shape_count) if layer.shape_style(s)["parent"] < 0]
        roots = [s for s in roots if not layer.evaluated_shape(s)["tree_empty"]]
        out[frame] = [at for at in PLACES if any(layer.evaluated_shape(s, at)["contains"] for s in roots)]
    doc.frame_current = 0
    return out


def tree():
    layer = art()
    styles = [layer.shape_style(s) for s in range(layer.shape_count)]
    return sorted([[c["op"] for c in styles if c["parent"] == s] for s, style in enumerate(styles) if style["parent"] < 0])


def setup():
    doc.frame_current = 0
    wm.set_edit_mode("EDIT")
    layers.active = art()
    push()


def split(gap):
    ops.mesh.select_none()
    if gap:
        art().select_points(range(10))
        return ops.mesh.separate_fills()
    art().select_points([i for i, p in enumerate(art().points) if math.hypot(p[0], p[1]) < .01])
    return ops.mesh.delete_points()


def off(before, after, gap):
    """Where it looks otherwise (deleted, the point leaves its two corners cut)."""
    return [(frame, at) for frame in FRAMES for at in PLACES
            if (at in before[frame]) != (at in after[frame]) and (gap or abs(at[0]) > .11)]


MOVES = {
    "an action": lambda hole: by_action(hole),
    "an action bone": lambda hole: by_action(hole, bone=True),
    # (Theirs alone has keys in it, and theirs are the first points: the hole's have none.)
    "the halves in an action": lambda hole: by_action([i for i in range(art().point_count) if i not in hole], x="-.7"),
    "a bone": by_bone,
    "between two keys": lambda hole: by_key(hole, 1.8),
    "the halves moved": lambda hole: by_key([i for i in range(art().point_count) if i not in hole], -.7),
}
for gap in (0, .05):
    for what, move in MOVES.items():
        if "halves" in what and not gap:
            # (The point between them moves too, and the corners its delete cuts.)
            continue
        hole = scene(gap, hole_x=-.9 if "between" in what else -.35)
        art().key_whole_drawing = "in an action" not in what
        move(hole)
        setup()
        before, inside = look(), None
        if what in ("an action", "the halves in an action"):
            # It plays only while it is edited.
            edit_action("Over")
            inside = look()
            edit_action("")
            setup()
        assert any((inside or before)[f] != before[0] for f in FRAMES), what
        assert split(gap) == DONE, what
        assert not off(before, look(), gap), (what, gap, off(before, look(), gap)[:4])
        assert tree() == [["SUBTRACT"], ["SUBTRACT"]], (what, tree())
        if inside:
            edit_action("Over")
            assert not off(inside, look(), gap), (what, gap, off(inside, look(), gap)[:4])

# --- Nothing moves the one against the other: the hole goes with its half ---------------------------------------------------
for gap in (0, .05):
    for moved in (False, True):
        hole = scene(gap)
        if moved:
            by_key(range(art().point_count), .4)
        setup()
        before = look()
        assert split(gap) == DONE and tree() == [[], ["SUBTRACT"]], (gap, moved, tree())
        assert moved and not gap or not off(before, look(), gap), (gap, moved)

# --- An Exclude that can come over both holds them together ---------------------------------------------------------------------
for gap in (0, .05):
    hole = scene(gap, "EXCLUDE")
    by_bone(hole)
    setup()
    before = look()
    assert split(gap) == (STOPPED if gap else DONE), gap
    assert tree() == [["EXCLUDE"]] and not off(before, look(), gap), (gap, tree())
    if gap:
        assert "Exclude" in wm.banner_report()[3], wm.banner_report()
hole = scene(0, "EXCLUDE")
setup()
assert split(0) == DONE and tree() == [[], ["EXCLUDE"]], tree()

# --- A live copy that has the halves, or the hole, elsewhere --------------------------------------------------------------------------
for by in (-.7, .7):
    for gap in (0, .05):
        if by < 0 and not gap:
            continue
        hole = scene(gap)
        setup()
        moved = hole if by > 0 else range(10)
        ops.layer.select_none()
        layers.active = art()
        art().selected = True
        assert ops.layer.make_reference() == DONE
        layers.active.name = "Copy"
        copy = layers["Copy"]
        assert ops.layer.reference_set(edit_points="1") == DONE
        if by > 0:
            # Its handles too.
            curve = copy.curve_count - 1
            x, y = copy.points[hole[0]][:2]
            copy.place_handle(curve, 0, "OUT", (x + .02, y - .12))
            push()
        for i in moved:
            x, y = copy.points[i][:2]
            copy.set_point(i, (x + by, y))
        push()
        setup()
        before, own = look("Copy"), look()
        assert before != own and split(gap) == DONE
        assert tree() == [["SUBTRACT"], ["SUBTRACT"]], tree()
        assert not off(own, look(), gap)
        if by > 0 and gap:
            assert copy.curve_count == 4 and copy.evaluated_handles(2) == copy.evaluated_handles(3) != art().evaluated_handles(2)
        assert not off(before, look("Copy"), gap), (by, gap, off(before, look("Copy"), gap)[:4])
        assert ops.ed.undo() == DONE and look("Copy") == before
        assert ops.ed.redo() == DONE and not off(before, look("Copy"), gap)

print("a hole that moves is on both halves: ok")
