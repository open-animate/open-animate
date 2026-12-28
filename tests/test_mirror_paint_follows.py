"""With Mirror X on, paint put on a keyed fill goes on with it on both sides: its image takes its motion from the fill turned
over with its keys, as the side painted takes it from the fill as it is. The handles there turned the other way round, so the
paint on both sides was bent out of shape on every other keyed frame. A bite does too, also on a pair of sided layers
standing apart, in an action, and where it is made in Edit Frame 0.

Run with:  OpenAnimate --background --python tests/test_mirror_paint_follows.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
RED = (0.9, 0.3, 0.2, 1.0)


def line(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def stroke(mode, points, size, join=True):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=size, stabilize_window=0, fill_color=RED, join_fills=join)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN
    ops.mesh.select_none()


def filled(layer, kind, box=((-0.4, -0.3), (0.4, 0.3))):
    layer.add_primitive(kind, list(box), fill=True)
    layer.set_shape_style(0, fill=RED)
    ops.mesh.select_none()


def fresh(kind):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    filled(layers.active, kind)
    return layers.active


def mirrored():
    """(Once posed: what is moved with it on moves its image too.)"""
    assert ops.layer.mirror_x_set(on="1") == FIN
    doc.frame_current = 0


def places(layer, frame):
    """Every point on `frame`, and every handle's end."""
    doc.frame_current = frame
    points, out = [p[:2] for p in layer.points], []
    for c in range(layer.curve_count):
        for p, (_, *ends) in zip(layer.curve_points(c), layer.curve_handles(c)):
            out += [points[p], *ends]
    doc.frame_current = 0
    return out


R = math.radians(35)
WAYS = {
    "turned a quarter": (lambda: ops.mesh.rotate(angle="90"), lambda x, y: (-y, x)),
    "turned": (lambda: ops.mesh.rotate(angle="35"),
               lambda x, y: (x * math.cos(R) - y * math.sin(R), x * math.sin(R) + y * math.cos(R))),
    "half as big": (lambda: ops.mesh.resize(scale_x=".5", scale_y=".5"), lambda x, y: (x / 2, y / 2)),
}


def pose(do, frame=12):
    doc.frame_current = frame
    ops.mesh.select_all()
    assert do() == FIN
    ops.mesh.select_none()


def check(layer, way, name, frame=12):
    rest, there = places(layer, 0), places(layer, frame)
    # (Turned about its own middle.)
    by = [there[0][k] - way(*rest[0])[k] for k in (0, 1)]
    for p, q in zip(rest, there):
        at = tuple(way(*p)[k] + by[k] for k in (0, 1))
        assert math.dist(at, q) < 2e-3, (name, p, "is at", q, "not", at)


def images(one, other, name):
    """What is painted on the two sides is each other's image on frame 0, point for point."""
    if "a bite" in name:
        return
    a, b = places(one, 0), places(other, 0)
    for x, y in a:
        assert min(math.dist((-x, y), q) for q in b) < 1e-3, (name, (x, y), "has no image")


STROKES = (("paint on a side", "FILL_PEN", line(0.2, 0.2, 0.6, 0.45), 0.08),
           ("paint over the middle", "FILL_PEN", line(-0.1, 0.25, 0.15, 0.5), 0.08),
           ("a bite", "FILL_ERASER", line(0.25, 0.5, 0.2, 0.1), 0.06))
for kind in ("BOX", "CIRCLE"):
    for name, mode, points, size in STROKES:
        for way, (do, to) in WAYS.items():
            layer = fresh(kind)
            pose(do)
            mirrored()
            before = set(layer.point_ids)
            stroke(mode, points, size)
            assert layer.shape_count == 1 and set(layer.point_ids) - before, (kind, name)
            check(layer, to, (kind, name, way))
            images(layer, layer, (kind, name, way))

# --- In an action. -------------------------------------------------------------------------------------------------------------
for name, mode, points, size in STROKES:
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    assert ops.layer.new_bone() == FIN
    rig = layers.active
    assert ops.armature.bone_add(name="low", head_x="0", head_y="-1", tail_x="0", tail_y="-.8", parent="") == FIN
    ops.layer.new()
    layer = layers.active
    if layer.parent is None or layer.parent.id != rig.id:
        assert ops.layer.move_to_group(group=str(rig.id)) == FIN
    layers.active = layer
    filled(layer, "CIRCLE")
    assert ops.anim.action_new(name="look") == FIN and doc.action == "look"
    pose(WAYS["turned"][0])
    assert ops.anim.action_set(name="") == FIN
    mirrored()
    stroke(mode, points, size)
    assert ops.anim.action_set(name="look", layer=str(rig.id)) == FIN
    check(layer, WAYS["turned"][1], ("in an action", name))

# --- A sided pair, the other side turned and bigger than this one: each side's paint goes with its own fill. ------------------
for name, mode, points, size in STROKES:
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    sides = []
    for side, s, do in (("Ear_L", -1, "turned"), ("Ear_R", 1, "half as big")):
        assert ops.layer.new() == FIN
        layer = layers.active
        layer.name = side
        filled(layer, "CIRCLE", ((-0.4 + 0.1 * s, -0.3), (0.4 + 0.1 * s, 0.3)))
        pose(WAYS[do][0])
        doc.frame_current = 0
        sides.append((layer, WAYS[do][1]))
    layers.active = sides[0][0]
    mirrored()
    had = [set(layer.point_ids) for layer, _ in sides]
    stroke(mode, [(x - 0.1, y) for x, y in points], size)
    for (layer, to), ids in zip(sides, had):
        assert set(layer.point_ids) - ids, (name, layer.name, "has nothing")
        check(layer, to, ("a pair", name, layer.name))
    images(sides[0][0], sides[1][0], ("a pair", name))

# --- In Edit Frame 0. ----------------------------------------------------------------------------------------------------------
for name, mode, points, size in STROKES:
    layer = fresh("CIRCLE")
    pose(WAYS["half as big"][0])
    mirrored()
    doc.frame_current = 12
    wm.set_edit_mode("EDIT_FRAME_0")
    stroke(mode, [(x / 2, y / 2) for x, y in points], size / 2)
    check(layer, WAYS["half as big"][1], ("in Edit Frame 0", name))
    images(layer, layer, ("in Edit Frame 0", name))

# --- Two ears on a body whose ends move their own ways: each goes on from the body it grows out of, not from the other ear, which
# its tip is nearer to. One painted after the other, and both by Mirror X.
def ears(sides, mirror, turn=20, up=0.08):
    """The outline on frame 10 with an ear on each of `sides`, painted one after the other."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    layer = layers.active
    layer.add_curve([(0, -.65), (.35, -.6), (.35, -.42), (0, -.4), (-.35, -.42), (-.35, -.6)], closed=True, fill=True)
    layer.set_shape_style(0, fill=RED, has_outline=False)
    doc.frame_current = 10
    for points, way in (([1, 2], -1), ([4, 5], 1)):
        ops.mesh.select_none()
        layer.select_points(points)
        assert ops.mesh.rotate(angle=repr(way * turn)) == FIN and ops.mesh.translate(move_x="0", move_y=repr(up)) == FIN
    ops.mesh.select_none()
    doc.frame_current = 0
    if mirror:
        mirrored()
    for side in sides:
        stroke("FILL_PEN", line(.3 * side, .1, .25 * side, -.45), 0.12)
    assert layer.shape_count == 1
    doc.frame_current = 10
    out = layer.evaluated_outline(0, 32)[0]
    doc.frame_current = 0
    return out


def off(one, other):
    return max(min(math.dist(p, q) for q in other) for p in one)


for turn, up in ((20, .08), (20, .0), (10, .05)):
    alone, second, both = (ears(*how, turn, up) for how in (((-1,), False), ((1, -1), False), ((1,), True)))
    left = [[p for p in o if p[0] < -.05 and p[1] > -.2] for o in (alone, second)]
    # (It leans a little less with another ear there; its tip was bent aside by twice this.)
    assert max(off(*left), off(*left[::-1])) < 0.09 * max(turn / 20, 0.5), (turn, up, off(*left), off(*left[::-1]))
    assert off([(-x, y) for x, y in both], both) < 0.02, (turn, up, off([(-x, y) for x, y in both], both))

# --- Up through both arms of a C and out to the right: what sticks out goes on from the arm it is joined to, not from the one below
# that its end comes near
def arms(points, turn):
    """Where the part sticking out is on frames 0 and 10."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    layer = layers.active
    layer.add_curve([(.3, .3), (-.3, .3), (-.3, -.3), (.3, -.3), (.3, -.18), (-.15, -.15), (-.15, .15), (.3, .18)],
                    closed=True, fill=True)
    layer.set_shape_style(0, fill=RED, has_outline=False)
    doc.frame_current = 10
    for picked, angle, up in (([0, 7], turn, .05), ([3, 4], -turn, -.03)):
        ops.mesh.select_none()
        layer.select_points(picked)
        assert ops.mesh.rotate(angle=repr(angle)) == FIN and ops.mesh.translate(move_x="0", move_y=repr(up)) == FIN
    ops.mesh.select_none()
    doc.frame_current = 0
    stroke("FILL_PEN", [p for a, b in zip(points, points[1:]) for p in line(*a, *b)], 0.05)
    out = []
    for doc.frame_current in (0, 10):
        out.append([p[:2] for s in range(layer.shape_count) for p in layer.evaluated_outline(s, 32)[0] if p[0] > .42])
    doc.frame_current = 0
    return out


for turn in (10, 20, 30):
    through, upper = (arms(way, turn) for way in (((.2, -.25), (.15, .25), (.5, .1), (.75, -.1)),
                                                  ((.15, .25), (.5, .1), (.75, -.1))))
    for a, b in zip(through, upper):
        assert max(off(a, b), off(b, a)) < 0.02, (turn, off(a, b), off(b, a))

# --- A fill on each side and one across both of them, over them: paint over the right one and that one joins the same on both
# sides (the left one lay between the two it was to join on the right)
for points in ([(.64, -.24), (.27, -.52)], [(.31, -.36), (.5, -.38)], [(.27, -.52), (.64, -.24)]):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    layer = layers.active
    mirrored()
    for shape in ([(.12, -.32), (.6, -.3), (.62, .3), (.14, .28)], [(-.35, -.62), (.35, -.62), (.35, -.36), (-.35, -.36)]):
        layer.add_curve(shape, closed=True, fill=True)
        ops.mesh.select_all()
        ops.mesh.select_none()
    assert layer.shape_count == 3, layer.shape_count
    for s in range(3):
        layer.set_shape_style(s, fill=RED)
    stroke("FILL_PEN", line(*points[0], *points[1]), 0.12)
    shown = [p for s in range(layer.shape_count) for p in layer.evaluated_outline(s, 32)[0]]
    assert layer.shape_count == 1 and off([(-x, y) for x, y, *_ in shown], [p[:2] for p in shown]) < 1e-3, (
        points, layer.shape_count, off([(-x, y) for x, y, *_ in shown], [p[:2] for p in shown]))


# --- A thin stroke out through the C's upper arm: what sticks out goes on from that arm, though it is near one of its corners -------
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
layer = layers.active
layer.add_curve([(.3, .3), (-.3, .3), (-.3, -.3), (.3, -.3), (.3, -.18), (-.15, -.15), (-.15, .15), (.3, .18)], closed=True, fill=True)
layer.set_shape_style(0, fill=RED, has_outline=False)
doc.frame_current = 10
for picked, angle, by in (([2, 4, 5, 6], -21.56, (.032, .084)), ([1, 6], -7.5, (.062, .01))):
    ops.mesh.select_none()
    layer.select_points(picked)
    assert ops.mesh.rotate(angle=repr(angle)) == FIN and ops.mesh.translate(move_x=repr(by[0]), move_y=repr(by[1])) == FIN
ops.mesh.select_none()
doc.frame_current = 0
stroke("FILL_PEN", line(-.2831, -.2857, .2443, .4078), 0.02)
tips = []
for doc.frame_current in (0, 10):
    tips.append(max((p[:2] for s in range(layer.shape_count) for p in layer.evaluated_outline(s, 48)[0]), key=lambda p: p[1]))
doc.frame_current = 0
assert .4 < tips[0][1] and math.dist(*tips) < .03, tips

# --- One across an edge close to a corner: its end keeps its shape as the edge moves (the corner was taken for a bend of the edge there)
for picked, angle, by, start, end in (([2, 6, 1, 7], 26.7, (-.065, -.091), (-.044, -.386), (.528, .017)),
                                      ([3, 7], -28.1, (-.058, -.046), (.382, -.756), (.258, -.003))):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    layer = layers.active
    layer.add_curve([(.3, .3), (-.3, .3), (-.3, -.3), (.3, -.3), (.3, -.18), (-.15, -.15), (-.15, .15), (.3, .18)], closed=True, fill=True)
    layer.set_shape_style(0, fill=RED, has_outline=False)
    doc.frame_current = 10
    ops.mesh.select_none()
    layer.select_points(picked)
    assert ops.mesh.rotate(angle=repr(angle)) == FIN and ops.mesh.translate(move_x=repr(by[0]), move_y=repr(by[1])) == FIN
    ops.mesh.select_none()
    doc.frame_current = 0
    stroke("FILL_PEN", line(*start, *end), 0.02)
    shown = []
    for doc.frame_current in (0, 10):
        shown.append([p[:2] for s in range(layer.shape_count) for p in layer.evaluated_outline(s, 16)[0]])
    doc.frame_current = 0
    reach = math.dist(start, end)
    tip = [i for i, (x, y) in enumerate(shown[0]) if math.dist((x, y), end) < .12 and
           abs((x - end[0]) * (end[1] - start[1]) - (y - end[1]) * (end[0] - start[0])) / reach < .012]
    torn = max(abs(math.dist(shown[1][i], shown[1][j]) - math.dist(shown[0][i], shown[0][j])) for i in tip for j in tip)
    assert len(tip) > 10 and torn < .03, (picked, len(tip), torn)

# --- A fill on each side and a body across the middle, keyed alike, one stroke joining the three: both sides alike on every frame, and
# painted by hand one after the other an arm goes on from the fill it grew out of, not from the one on the other side ------------------
BODY = [(0, -.65), (.35, -.6), (.35, None), (0, None), (-.35, None), (-.35, -.6)]
for name, fill, y, moves, size, a, b in (
        ("arm", [(.657, .083), (.431, .28), (.201, .09), (.284, -.224), (.566, -.229)], .241,
         {1: (.646, .298), 3: (.298, -.095), 2: (.356, .225), 0: (.766, .024), 4: (.551, -.219), 6: (.197, -.463)}, .12,
         (.2305, -.2768), (.1492, .3442)),
        ("notch", [(.607, .083), (.381, .28), (.151, .09), (.234, -.224), (.516, -.229)], .184,
         {3: (.355, -.185), 2: (.228, .115), 0: (.681, .171), 1: (.43, .335)}, .2, (.2972, -.2341), (.6112, .3512)),
        ("notch 2", [(.678, 0), (.558, .242), (.318, .243), (.198, 0), (.318, -.242), (.557, -.243)], .123,
         {0: (.74, .005), 3: (.275, .121), 2: (.45, .327), 1: (.683, .269), 4: (.332, -.144)}, .2, (.7945, .2585), (.329, -.3356))):
    for by_hand in (False, True):
        assert ops.wm.read_homefile(confirmed="1") == FIN
        doc.auto_key = True
        assert ops.layer.mirror_x_set(on="1") == FIN
        wm.set_draw(fill_color=RED, line_width=0)
        layer = layers.active
        layer.add_curve(fill, closed=True, fill=True)
        layer.add_curve([(x, v if v is not None else -y - (.05 if x else 0)) for x, v in BODY], closed=True, fill=True)
        assert ops.mesh.select_none() is not None
        for s in range(layer.shape_count):
            layer.set_shape_style(s, fill=RED, has_outline=False)
        doc.frame_current = 10
        for p, to in moves.items():
            ops.mesh.select_none()
            at = layer.points[p]
            layer.select_points([p])
            assert ops.mesh.translate(move_x=repr(to[0] - at[0]), move_y=repr(to[1] - at[1])) == FIN
        ops.mesh.select_none()
        doc.frame_current = 0
        if by_hand:
            assert ops.layer.mirror_x_set(on="0") == FIN
        stroke("FILL_PEN", line(*a, *b), size)
        if by_hand:
            stroke("FILL_PEN", line(-a[0], a[1], -b[0], b[1]), size)
        assert layer.shape_count == 1, (name, layer.shape_count)
        for doc.frame_current in (0, 5, 10):
            shown = [p[:2] for p in layer.evaluated_outline(0, 32)[0]]
            apart = off([(-x, v) for x, v in shown], shown)
            # (By hand which of two fills a corner between them goes with isn't said.)
            assert apart < (.03 if by_hand and name == "arm" else 9 if by_hand else 1e-3), (name, by_hand, doc.frame_current, apart)
        doc.frame_current = 0

# --- With a bone on each side: the two sides' paint moves alike by its keys, and each hangs on its own side's bone ------------------
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
assert ops.layer.new_bone() == FIN
for name, x in (("Arm_R", ".6"), ("Arm_L", "-.6")):
    ops.armature.bone_add(name=name, head_x=x, head_y="-.3", tail_x=x, tail_y=".3", parent="")
rig = layers.active.id
assert ops.layer.new() == FIN
if not layers.active.parent:
    assert ops.layer.move_to_group(group=str(rig)) == FIN
layer = layers.active
assert ops.layer.mirror_x_set(on="1") == FIN
for way in (1, -1):
    layer.add_curve([(way * x, y) for x, y in ((.4, -.2), (.8, -.2), (.8, .2), (.4, .2))], closed=True, fill=True)
for s in range(2):
    layer.set_shape_style(s, fill=RED, has_outline=False)
sides = {"R": [], "L": []}
for i, (x, *_) in enumerate(layer.points):
    sides["R" if x > 0 else "L"].append(i)
assert len(sides["R"]) == len(sides["L"]) == 4, sides
for side, points in sides.items():
    layer.weight_paint((.6 if side == "R" else -.6, 0), .5, "Arm_" + side)
ops.mesh.select_none()
doc.frame_current = 10
layer.select_points([sides["R"][2]])
assert ops.mesh.translate(move_x=".15", move_y=".1") == FIN
ops.mesh.select_none()
doc.frame_current = 0
had = layer.point_count
stroke("FILL_PEN", line(.6, 0, .75, .45), 0.12)
for p, (x, *_) in enumerate(layer.points):
    weights = {name: w for name, w in layer.weights[p].items() if w > 1e-3}
    assert set(weights) == {"Arm_R" if x > 0 else "Arm_L"}, (p, x, weights)
for doc.frame_current in (0, 10):
    shown = [p[:2] for s in range(layer.shape_count) for p in layer.evaluated_outline(s, 32)[0]]
    assert off([(-x, y) for x, y in shown], shown) < 1e-3, doc.frame_current
doc.frame_current = 0

class Edited(oanim.types.Operator):
    """An undo step for what a script changed: with Mirror X on, its image is made then."""
    idname, label = "test.edited", "Edited"

    def execute(self, context):
        return FIN


oanim.utils.register_class(Edited)

# --- On a drawing weighted to both sides' bones: every point of the paint has weights, on both sides ---------------------------------
for quad, y, size, a, b in (
        ([(.645, .096), (.357, .223), (.205, -.017), (.493, -.144)], .211, .02, (.211, -.258), (.765, -.211)),
        ([(.594, -.035), (.38, .099), (.162, -.029), (.241, -.242), (.508, -.245)], .239, .02, (.555, -.335), (.211, -.304))):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    wm.set_draw(line_width=0)
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    rig = layers.active.id
    for way, side in ((1, "L"), (-1, "R")):
        for name, x0, x1, parent in (("Arm_", .1, .5, ""), ("Fore_", .5, .85, "Arm_" + side)):
            assert ops.armature.bone_add(name=name + side, head_x=str(x0 * way), head_y="0", tail_x=str(x1 * way), tail_y="0",
                                         parent=parent) == FIN
            ops.armature.select_none()
    assert ops.layer.new() == FIN
    if layers.active.parent is None:
        assert ops.layer.move_to_group(group=str(rig)) == FIN
    assert ops.layer.mirror_x_set(on="1") == FIN
    for points in (quad, [(0, -.65), (.35, -.6), (.35, -y - .05), (0, -y), (-.35, -y - .05), (-.35, -.6)]):
        layers.active.add_curve(points, closed=True, fill=True)
        assert ops.test.edited() == FIN
    ops.mesh.select_all()
    for i, name in enumerate(("Arm_L", "Fore_L", "Arm_R", "Fore_R")):
        next(l for l in layers.all() if l.id == rig).select_bone(name, extend=i > 0)
    assert ops.weight.automatic() == FIN
    ops.armature.select_none()
    stroke("FILL_PEN", line(*a, *b, count=60), size)
    bare = [p for p, w in enumerate(layers.active.weights) if sum(w.values()) < 1e-3]
    assert not bare, (size, bare, [layers.active.points[p][:2] for p in bare])
    # Each as heavy on its side's bones as its image is on the other's.
    places, weights = [p[:2] for p in layers.active.points], layers.active.weights
    for p, (x, up) in enumerate(places):
        q = min(range(len(places)), key=lambda i: math.dist(places[i], (-x, up)))
        if math.dist(places[q], (-x, up)) < 1e-4:
            for name in ("Arm_", "Fore_"):
                apart = abs(weights[p].get(name + "L", 0) - weights[q].get(name + "R", 0))
                assert apart < .02, (size, places[p], name, weights[p], weights[q])

# --- A line over each of the two fills the paint joins (a brow over each eye): where the one the stroke starts in can't take in the body
# without the paint covering its line, the body takes it in, on both sides alike
def fills_line(brows, x):
    ops.wm.read_homefile(confirmed="1")
    layer = layers.active
    assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
    oanim.wm.set_draw(line_width=.02, fill_color=(.8, .4, .2, 1))
    layer.add_curve([(.12, -.32), (.6, -.3), (.62, .3), (.14, .28)], closed=True, fill=True)
    if brows:
        layer.add_curve([(.1, .45), (.4, .6), (.8, .4)], closed=False)
    layer.add_curve([(-.35, -.62), (.35, -.62), (.35, -.42), (-.35, -.42)], closed=True, fill=True)
    ops.mesh.select_none()
    ops.wm.tool_draw(mode="FILL_PEN")
    ops.draw.preset_reset(name="Fill Pen")
    oanim.wm.set_draw(fill_size=.12, fill_color=(.8, .4, .2, 1))
    way = [(x + .103 * i / 40, -.337 + .86 * i / 40) for i in range(41)]
    assert ops.draw.stroke(samples=";".join("%r,%r,1,%r" % (*p, .01 * i) for i, p in enumerate(way)), pixel=1 / 540) == {"FINISHED"}
    return layer


for brows in (False, True):
    for x in (.185, .215, .245, .275, .305):
        layer = fills_line(brows, x)
        whole = [i for i, s in enumerate(layer.evaluated()[2]) if layer.shape_contains(i, (0, -.55))]
        assert len(whole) == 1, (brows, x, whole)
        for side in (1, -1):
            assert layer.shape_contains(whole[0], (side * .4, 0)), (brows, x, side, "joined on this side too")

# --- What the first side leaves apart for a line over it, the other side leaves apart too: a body and a dab with a line between them,
# and two bodies, painted through in one stroke
def ring(x, y, r):
    return [(x + r * math.cos(a * math.pi / 8), y + r * math.sin(a * math.pi / 8)) for a in range(17)]


def paint(way):
    samples = []
    for (x0, y0), (x1, y1) in zip(way, way[1:]):
        n = max(1, int(math.dist((x0, y0), (x1, y1)) / .02))
        samples += [(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n) for i in range(n)]
    samples.append(way[-1])
    assert ops.draw.stroke(samples=";".join("%r,%r,1,%r" % (*p, .01 * i) for i, p in enumerate(samples)), pixel=1 / 540) == {"FINISHED"}


def curve(points, closed, width, color=(.8, .4, .2, 1)):
    oanim.wm.set_draw(line_width=width, fill_color=color)
    layers.active.add_curve(points, closed=closed, fill=closed)
    ops.mesh.select_none()


for body, line, width, second, dab, way in (
        ([(.66, 0), (.547, .12), (.382, .107), (.289, -.03), (.338, -.187), (.492, -.248), (.635, -.165)],
         [(.05, .2375), (.484, .3375), (.8, .2375)], .02, None, (.6156, .291, .049), [(.125, -.5), (.509, .303)]),
        ([(.78, .36), (.63, .5), (.43, .44), (.39, .24), (.54, .1), (.73, .16)], [(.53, -.12), (.37, 0), (.18, .06)], .05,
         [(.5, .17), (.25, .35), (-.01, .17), (.08, -.12), (.4, -.13)], None, [(.334, .435), (.259, -.464)])):
    ops.wm.read_homefile(confirmed="1")
    layer = layers.active
    assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
    curve(body, True, .05)
    curve(line, False, width, (.2, .5, .8, 1))
    if second:
        curve(second, True, .02)
    ops.wm.tool_draw(mode="FILL_PEN")
    ops.draw.preset_reset(name="Fill Pen")
    oanim.wm.set_draw(fill_size=.12, fill_color=(.8, .4, .2, 1))
    if dab:
        paint(ring(*dab))
    paint(way)
    shapes = layer.evaluated()[2]
    for y in range(-24, 25):
        for x in range(1, 40):
            inside = [sum(layer.shape_contains(i, (side * x / 40, y / 40)) for i in range(len(shapes))) for side in (1, -1)]
            assert inside[0] == inside[1], (bool(dab), x / 40, y / 40, inside)

print("Mirror X paint follows tests passed", flush=True)
