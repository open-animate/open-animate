"""The Transform tools' box, driven with the mouse and keys: where its handles, knob and pivot are, what each press takes
and the cursor for it; Ctrl on a handle distorts, live, and the box then stays on the distorted shape for every drag
after; Shift turns ten times finer and Ctrl stops a turn (45 degree steps, the knob's fits too); Ctrl snaps a dragged
pivot to points, bones and the box.

Run with:  OpenAnimate --background --python tests/test_transform_box.py
"""

import math

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
wm = oanim.wm
OK = {'FINISHED'}
doc.frame_current = 0

BL, TL, TR, BR, LEFT, RIGHT, TOP, BOTTOM = range(8)


class Push(oanim.types.Operator):
    """An undo step of the document as it is."""
    idname = "test.push"
    label = "Push"

    def execute(self, context):
        layers.active.name = layers.active.name
        return {"FINISHED"}


oanim.utils.register_class(Push)


def near(a, b, eps=2e-3):
    return len(a) == len(b) and all(abs(x - y) < eps for x, y in zip(a, b))


def px(x, y):
    return (400.0 + 100.0 * x, 300.0 - 100.0 * y)


def at(p, **keys):
    return dict(x=p[0], y=p[1], **keys)


def shown(p=(5.0, 5.0), **keys):
    """The box with the mouse at `p` (pixels)."""
    return wm.box_gizmo([at(p, **keys)])[0]


def press(start, *ends, cancel=False, start_keys=None, **keys):
    """A drag: what its last frame with the button down showed. Each end is a place, or (place, keys)."""
    frames = [at(start, **(start_keys if start_keys is not None else keys)),
              at(start, down=True, **(start_keys if start_keys is not None else keys))]
    k = dict(keys)
    for e in ends:
        if isinstance(e[0], tuple):
            e, k = e
        # Bones put back for a distorted box are taken a frame after the press.
        frames.append(at(e, down=True, **k))
        frames.append(at(e, down=True, **k))
    frames.append(at(e, down=cancel, escape=cancel, **k))
    if cancel:
        frames.append(at(e))
    got = wm.box_gizmo(frames)
    return got[-3 if cancel else -2]


def click(p, twice=False):
    again = [at(p, seconds=0.05), at(p, down=True, seconds=0.05), at(p, seconds=0.05)]
    wm.box_gizmo([at(p), at(p, down=True)] + (again if twice else [at(p)]))


def points():
    return [tuple(p[:2]) for p in layers.active.points]


def same(a, b, eps=2e-3):
    return len(a) == len(b) and all(near(p, q, eps) for p, q in zip(a, b))


def distorted(corners, p, lo=(-1.0, -0.5), hi=(1.0, 0.5)):
    """Where a box lo..hi with its corners (bottom left, bottom right, top left, top right) there takes `p`."""
    u, v = (p[0] - lo[0]) / (hi[0] - lo[0]), (p[1] - lo[1]) / (hi[1] - lo[1])
    bl, br, tl, tr = corners
    return tuple((bl[i] * (1 - u) + br[i] * u) * (1 - v) + (tl[i] * (1 - u) + tr[i] * u) * v for i in (0, 1))


SHAPE = [(-1.0, -0.5), (1.0, -0.5), (1.0, 0.5), (-1.0, 0.5), (0.25, 0.25), (-0.5, 0.0)]
layer = layers.active
layer.add_curve(SHAPE)
layer.select_points(list(range(len(SHAPE))))
assert ops.test.push() == OK
assert ops.wm.tool_transform_points() == OK
assert wm.gizmo_mode() == ('TRANSFORM', 3)

# --- Where it all is, and the cursor for each part ---------------------------------------------------------------------
b = shown()
assert b["drawn"]
for k, p in ((BL, (-1, -0.5)), (TL, (-1, 0.5)), (TR, (1, 0.5)), (BR, (1, -0.5)), (LEFT, (-1, 0)), (RIGHT, (1, 0)),
             (TOP, (0, 0.5)), (BOTTOM, (0, -0.5))):
    assert near(b["handles"][k], px(*p), 0.01), (k, b["handles"])
assert near(b["pivot"], px(0, 0), 0.01)
assert near(b["knob"], (400.5, 222.5), 0.01), "28 pixels out from the top, on whole pixels, as the line is"
assert b["distort"] == -1 and not b["distort_line"] and b["cursor"] == "" and b["stop"] == -1

for p, cursor, degrees in ((px(0, 0), "hand", None), ((400, 222), "hand", None), (px(1, 0.5), "", None),
                           (px(1, 0), "", None), (px(0.6, 0.3), "move", 0), (px(0.5, 0.5), "shear", 90),
                           (px(-1, 0.2), "shear", 0), ((415, 235), "turn", 0), ((512, 238), "turn", 45),
                           ((516, 300), "turn", 90), ((288, 362), "turn", 225), ((288, 238), "turn", -45)):
    got = shown(p)
    assert got["cursor"] == cursor, (p, cursor, got)
    if degrees is not None:
        off = got["cursor_degrees"] - degrees
        assert abs(math.remainder(off, 180.0 if cursor == "shear" else 360.0)) < 0.5, (p, degrees, got)
# Ctrl over a handle: that handle lit for a distort (the line not yet), four arrows.
got = shown(px(1, 0.5), ctrl=True)
assert got["distort"] == TR and not got["distort_line"] and got["cursor"] == "move", got
assert shown(px(0.5, 0.5), ctrl=True)["cursor"] == "shear", "an edge still shears"

# --- Scaling, and Ctrl making it a distort while it is held ------------------------------------------------------------
got = press(px(1, 0.5), px(2, 0.5))
assert got["readout"] == "150% × 100%" and got["cursor"] == "", got
assert same(points(), [((x + 1) * 1.5 - 1, y) for x, y in SHAPE]), points()
assert ops.ed.undo() == OK
assert same(points(), SHAPE), points()
# Shift: both ways alike.
press(px(1, 0.5), px(2, 1.5), shift=True)
assert same(points(), [((x + 1) * 1.75 - 1, (y + 0.5) * 1.75 - 0.5) for x, y in SHAPE]), points()
assert ops.ed.undo() == OK
# Ctrl pressed during the drag distorts, and the drag stays a distort to its end (Ctrl let go first, as a hand does).
got = press(px(1, 0.5), px(1.5, 0.5), (px(2, 0.5), dict(ctrl=True)))
assert got["readout"] == "Distort" and got["distort"] == TR and got["distort_line"] and got["cursor"] == "move", got
assert near(got["handles"][TR], px(2, 0.5), 0.1) and near(got["handles"][BR], px(1, -0.5), 0.1), got
corners = [(-1, -0.5), (1, -0.5), (-1, 0.5), (2, 0.5)]
assert same(points(), [distorted(corners, p) for p in SHAPE]), points()
assert ops.ed.undo() == OK and same(points(), SHAPE), "one step"
got = press(px(1, 0.5), (px(2, 0.5), dict(ctrl=True)), (px(2, 0.5), dict(ctrl=False)), start_keys=dict(ctrl=True))
assert got["readout"] == "Distort", got
assert same(points(), [distorted(corners, p) for p in SHAPE]), points()
assert near(shown()["handles"][TR], px(2, 0.5), 0.1) and near(shown()["handles"][BR], px(1, -0.5), 0.1), "it stays bent"
assert ops.ed.undo() == OK
# A side takes its two corners (Ctrl on a side was a shear).
press(px(0, 0.5), px(0.5, 0.75), ctrl=True)
assert same(points(), [distorted([(-1, -0.5), (1, -0.5), (-0.5, 0.75), (1.5, 0.75)], p) for p in SHAPE]), points()
assert ops.ed.undo() == OK

# --- The box stays on the distorted shape, for every drag after ---------------------------------------------------------
press(px(1, 0.5), px(1.5, 1.0), ctrl=True)
corners = [(-1, -0.5), (1, -0.5), (-1, 0.5), (1.5, 1.0)]
assert same(points(), [distorted(corners, p) for p in SHAPE])


def box_is(corners, eps=0.2):
    h = shown()["handles"]
    for k, c in zip((BL, BR, TL, TR), corners):
        assert near(h[k], px(*c), eps), (k, c, h)
    assert near(h[TOP], [(h[TL][i] + h[TR][i]) / 2 for i in (0, 1)], 0.01), h


box_is(corners)
# Moved.
start = px(-0.5, 0.2)
press(start, (start[0] + 30, start[1]))
corners = [(x + 0.3, y) for x, y in corners]
box_is(corners)
assert same(points(), [distorted(corners, p) for p in SHAPE]), points()
# Scaled, by its top right corner from its bottom left, along its own axes.
press(px(*corners[3]), px(corners[3][0] + 1.0, corners[3][1]))
f = (corners[3][0] + 1.0 - corners[0][0]) / (corners[3][0] - corners[0][0])
corners = [(corners[0][0] + (x - corners[0][0]) * f, y) for x, y in corners]
box_is(corners)
assert same(points(), [distorted(corners, p) for p in SHAPE]), points()
# Another corner distorted.
press(px(*corners[0]), px(corners[0][0] - 0.2, corners[0][1] - 0.3), ctrl=True)
corners[0] = (corners[0][0] - 0.2, corners[0][1] - 0.3)
box_is(corners)
assert same(points(), [distorted(corners, p) for p in SHAPE]), points()
# Turned, then scaled along the axes turned with it.
pivot = shown()["pivot"]
pivot = ((pivot[0] - 400) / 100, (300 - pivot[1]) / 100)


def turn(p, degrees, c=None):
    c = pivot if c is None else c
    cs, sn = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    return (c[0] + cs * (p[0] - c[0]) - sn * (p[1] - c[1]), c[1] + sn * (p[0] - c[0]) + cs * (p[1] - c[1]))


def angle_to(p, degrees):
    """How far a drag from `p` to where `degrees` would take it turns: the mouse's places are whole pixels."""
    a, b = ([math.floor(v + 1e-4) for v in px(*q)] for q in (p, turn(p, degrees)))
    c = px(*pivot)
    return math.degrees(math.atan2(a[1] - c[1], a[0] - c[0]) - math.atan2(b[1] - c[1], b[0] - c[0]))


def reads(got, degrees, before="", eps=0.06):
    """Whether the readout is that angle."""
    return got["readout"].startswith(before) and got["readout"].endswith("°") and abs(
        float(got["readout"][len(before):-1]) - degrees) < eps


grab = (corners[3][0] + 0.11, corners[3][1] + 0.11)
assert shown(px(*grab))["cursor"] == "turn", shown(px(*grab))
by = angle_to(grab, 30.0)
assert abs(by - 30.0) < 0.5
got = press(px(*grab), px(*turn(grab, 30.0)))
assert reads(got, by), (got, by)
corners = [turn(c, by) for c in corners]
box_is(corners)
assert same(points(), [distorted(corners, p) for p in SHAPE]), points()


def along(c, a, d):
    """Scaled by `d` (x, y) about `a`, along the axes turned with the box."""
    q = turn(c, -by, a)
    return turn((a[0] + (q[0] - a[0]) * d[0], a[1] + (q[1] - a[1]) * d[1]), by, a)


anchor = corners[0]
press(px(*corners[3]), px(*along(corners[3], anchor, (1.2, 0.8))))
q, t = turn(corners[3], -by, anchor), shown()["handles"][TR]
t = turn(((t[0] - 400) / 100, (300 - t[1]) / 100), -by, anchor)
d = [(t[i] - anchor[i]) / (q[i] - anchor[i]) for i in (0, 1)]
assert near(d, (1.2, 0.8), 0.02), d
corners = [along(c, anchor, d) for c in corners]
box_is(corners, 0.5)
assert same(points(), [distorted(corners, p) for p in SHAPE], 5e-3), points()
before_shear = points()
# Sheared by an edge (between its middle and a corner).
h = shown()["handles"]
edge = tuple(h[TOP][i] * 0.5 + h[TR][i] * 0.5 for i in (0, 1))
assert shown(edge)["cursor"] == "shear"
press(edge, (edge[0] + 40 * math.cos(math.radians(30)), edge[1] - 40 * math.sin(math.radians(30))))
assert not same(points(), before_shear) and not near(shown()["handles"][TR], h[TR], 5.0)
assert near(shown()["handles"][BL], h[BL], 0.5) or near(shown()["handles"][BR], h[BR], 12.0), "about the opposite side"
# Esc in a drag puts everything back, and the box stays distorted.
kept = shown()["handles"]
was = points()
press(tuple(sum(kept[k][i] for k in range(4)) / 4 + 12 for i in (0, 1)), (600, 420),
      cancel=True)
assert same(points(), was) and same(shown()["handles"], kept, 0.01)
# A press with no drag changes nothing.
click(kept[TR])
assert same(points(), was) and same(shown()["handles"], kept, 0.01)
# The knob clicked or put back leaves it; dragged, it squares the box; the points stay.
click(shown()["knob"])
assert same(shown()["handles"], kept, 0.01)
press(shown()["knob"], (shown()["knob"][0] + 60, shown()["knob"][1] + 10), cancel=True)
assert same(shown()["handles"], kept, 0.01), "Esc"
press(shown()["knob"], (shown()["knob"][0] + 40, shown()["knob"][1] + 10))
h = shown()["handles"]
assert not same(h, kept, 1.0) and abs((h[TR][0] - h[TL][0]) * (h[TL][0] - h[BL][0]) +
                                      (h[TR][1] - h[TL][1]) * (h[TL][1] - h[BL][1])) < 1.0, ("square", h)
assert same(points(), was)
for _ in range(7):
    assert ops.ed.undo() == OK
assert same(points(), SHAPE), points()
click(shown()["knob"], twice=True)
box_is([(-1, -0.5), (1, -0.5), (-1, 0.5), (1, 0.5)])
# A double click on the knob squares a distorted box too, and so does an undo.
press(px(1, 0.5), px(1.5, 1.0), ctrl=True)
click(shown()["knob"], twice=True)
h = shown()["handles"]
assert near(h[TR], px(1.5, 1.0), 0.2) and near(h[BR], px(1.5, -0.5), 0.2), h
assert ops.ed.undo() == OK
press(px(1, 0.5), px(1.5, 1.0), ctrl=True)
assert near(shown()["handles"][BR], px(1, -0.5), 0.2)
assert near(shown()["pivot"], px(0, 0), 0.1), "a distort leaves the pivot where it is"
press(shown()["pivot"], px(-0.6, 0.3), cancel=True)
assert near(shown()["pivot"], px(0, 0), 0.1), "Esc puts the pivot back"
assert ops.ed.undo() == OK
box_is([(-1, -0.5), (1, -0.5), (-1, 0.5), (1, 0.5)])
assert near(shown()["pivot"], px(0, 0), 0.1), "undone, it is in the box's middle again"

# --- Turning: Shift ten times finer, Ctrl the box's own angle to 45 degrees ---------------------------------------------
pivot = (0.0, 0.0)
grab = (1.12, 0.62)
got = press(px(*grab), px(*turn(grab, 20.0)), shift=True)
assert got["readout"] == "2.0°", got
assert same(points(), [turn(p, 2.0) for p in SHAPE]), points()
# From 2 degrees, 40 more lands on 45, the box's, not on 42 or 47.
grab2 = turn(grab, 2.0)
got = press(px(*grab2), px(*turn(grab2, 40.0)), ctrl=True)
assert got["readout"] == "43.0°" and got["stop"] == 0 and got["cursor"] == "turn", got
assert abs(math.remainder(got["cursor_degrees"] - (45.0 - 45.0), 360.0)) < 1.0, ("a corner's, turned with the box", got)
assert same(points(), [turn(p, 45.0) for p in SHAPE]), points()
for _ in range(2):
    assert ops.ed.undo() == OK
assert same(points(), SHAPE) and same(shown()["handles"][:4], [px(-1, -0.5), px(-1, 0.5), px(1, 0.5), px(1, -0.5)], 0.1)
# Shift pressed midway goes on from there: 20 degrees, then 20 more at a tenth.
got = press(px(*grab), px(*turn(grab, 20.0)), (px(*turn(grab, 40.0)), dict(shift=True)))
twenty = angle_to(grab, 20.0)
assert reads(got, twenty + 0.1 * (angle_to(grab, 40.0) - twenty)), got
assert ops.ed.undo() == OK
# On a layer stretched sideways the box is at 45 degrees as it shows.
layer.scale_x = 2.0
assert ops.test.push() == OK
h = shown()["handles"]
c = [sum(h[k][i] for k in range(4)) / 4 for i in (0, 1)]
g = (h[TR][0] + 13, h[TR][1] - 13)
press(g, (g[0] - 150, g[1] - 90), ctrl=True)
h = shown()["handles"]
angle = math.degrees(math.atan2(h[TL][1] - h[TR][1], h[TR][0] - h[TL][0]))
assert abs(math.remainder(angle, 45.0)) < 0.2 and abs(angle) > 1.0, angle
assert ops.ed.undo() == OK
layer.scale_x = 1.0
assert ops.test.push() == OK

# --- The knob: Shift finer, Ctrl on 45 degrees and on what the box fits ---------------------------------------------------
pivot = (0.0, 0.0)


def swing(degrees, **keys):
    """The knob swung round the box's middle by `degrees` (anticlockwise), from where it is."""
    b = shown()
    c = [sum(b["handles"][k][i] for k in range(4)) / 4 for i in (0, 1)]
    a = math.radians(-degrees)
    x, y = b["knob"][0] - c[0], b["knob"][1] - c[1]
    return press(b["knob"], (c[0] + math.cos(a) * x - math.sin(a) * y, c[1] + math.sin(a) * x + math.cos(a) * y), **keys)


got = swing(20.0)
assert reads(got, 20.0, "Box ", 1.0) and got["cursor"] == "hand", got
assert same(points(), SHAPE), "only the box turns"
click(shown()["knob"], twice=True)
assert reads(swing(20.0, shift=True), 2.0, "Box ", 0.16)
click(shown()["knob"], twice=True)
got = swing(50.0, ctrl=True)
assert got["readout"] == "Box 45.0°" and got["stop"] == 0, got
click(shown()["knob"], twice=True)
# A leaning limb: its side and its end.
layers.active.select_points([])
limb = [(0.0, 0.0), (1.2, 0.5), (1.0, 0.9), (-0.2, 0.4)]
ops.layer.new()
layers.active.add_curve(limb)
layers.active.select_points([0, 1, 2, 3])
assert ops.test.push() == OK
side = math.degrees(math.atan2(0.5, 1.2))
got = swing(20.0, ctrl=True)
assert got["stop"] == 2 and abs(float(got["readout"][4:-1]) - side) < 0.1, (side, got)
h = shown()["handles"]
angle = math.degrees(math.atan2(h[TL][1] - h[TR][1], h[TR][0] - h[TL][0]))
assert abs(angle - side) < 0.05, "the box lies along the limb"
click(shown()["knob"], twice=True)

# The stops themselves.
stops = wm.box_fit_stops(limb)
flat = sorted(d % 360.0 for d, on in stops if len(on) == 2)
assert any(abs(d - side) < 0.01 for d in flat) and any(abs(d - side - 180.0) < 0.01 for d in flat), flat


def fit(places, degrees):
    """The box round `places` at that angle: its top, the top place's distance from its middle, its width and area."""
    a = math.radians(degrees)
    w = [x * math.cos(a) + y * math.sin(a) for x, y in places]
    hh = [-x * math.sin(a) + y * math.cos(a) for x, y in places]
    top = max(hh)
    return top, [w[i] - (min(w) + max(w)) / 2 for i in range(len(places)) if hh[i] > top - 1e-4], max(w) - min(w), \
        (max(w) - min(w)) * (top - min(hh))


for places in (limb, SHAPE, [(math.cos(k) * (2 + k % 3), math.sin(k)) for k in range(9)]):
    least = min(fit(places, d / 4)[3] for d in range(1440))
    found = wm.box_fit_stops(places)
    assert found
    for degrees, on in found:
        top, off, width, area = fit(places, degrees)
        if len(on) == 2:
            assert len(off) >= 2 and max(off) - min(off) >= 0.5 * width - 1e-3, (degrees, on, off, width)
        else:
            assert any(abs(o) < 1e-3 * width for o in off), (degrees, on, off)
            assert area <= 1.5 * least * 1.001, (degrees, area, least)
assert all(len(on) == 2 for d, on in wm.box_fit_stops([(-1, -1), (1, -1), (1, 1), (-1, 1)])), "no diamonds"
assert len(wm.box_fit_stops([(0.0, 0.0), (1.0, 1.0)])) >= 2 and wm.box_fit_stops([(0.0, 0.0)]) == [], "a line, a place"

# --- The pivot with Ctrl: points (picked too), bones' ends and the box's handles ----------------------------------------------
layers.active = layer
layer.select_points([0, 1, 2, 3])
assert ops.test.push() == OK
box_is([(-1, -0.5), (1, -0.5), (-1, 0.5), (1, 0.5)])


def snapped(x, y, **keys):
    b = shown()
    got = press(b["pivot"], px(x, y), **keys)
    q = shown()["pivot"]
    assert near(got["pivot"], q, 0.1) and got["cursor"] == "hand"
    return ((q[0] - 400) / 100, (300 - q[1]) / 100)


assert near(snapped(0.3, 0.2), (0.3, 0.2), 0.01), "anywhere without it"
assert near(snapped(0.2, 0.15, ctrl=True), (0.25, 0.25), 0.01), "a point not picked"
assert near(snapped(0.8, 0.4, ctrl=True), (1.0, 0.5), 0.01), "a picked point (and the box's corner)"
assert near(snapped(0.05, -0.4, ctrl=True), (0.0, -0.5), 0.01), "a side's middle: the box's handle"
# Esc puts it back where the drag found it.
was = shown()["pivot"]
press(was, px(-0.6, 0.3), cancel=True)
assert near(shown()["pivot"], was, 0.1), (was, shown()["pivot"])
# A press on the pivot over a handle takes the pivot.
assert near(snapped(0.4, 0.1), (0.4, 0.1), 0.01)
click(shown()["pivot"], twice=True)
assert near(shown()["pivot"], px(0, 0), 0.1)
assert ops.layer.new_bone() == OK
rig = layers.active
ops.armature.bone_add(name="arm", head_x="0.6", head_y="-0.1", tail_x="0.6", tail_y="1.5", parent="")
ops.armature.select_none()
layers.active = layer
rig.selected = True
layer.select_points([0, 1, 2, 3])
assert near(snapped(0.5, 0.0, ctrl=True), (0.6, -0.1), 0.01), "a bone's base"
assert near(snapped(0.5, 1.4, ctrl=True), (0.6, 1.5), 0.01), "and its tip"
rig.selected = False

# --- Transform Bones: the same box ----------------------------------------------------------------------------------------
layers.active = rig
doc.frame_current = 0
ops.armature.select_all()
ops.armature.bone_add(name="side", head_x="1.6", head_y="-0.1", tail_x="1.6", tail_y="1.1", parent="")
ops.armature.select_all()
assert ops.wm.tool_transform_bones() == OK


def ends():
    out = []
    for bone in rig.bones:
        out += [tuple(bone["head"]), tuple(bone["tail"])]
    return out


START = [(0.6, -0.1), (0.6, 1.5), (1.6, -0.1), (1.6, 1.1)]
assert same(ends(), START), ends()
LO, HI = (0.6, -0.1), (1.6, 1.5)
box_is([(0.6, -0.1), (1.6, -0.1), (0.6, 1.5), (1.6, 1.5)])
got = press(px(1.6, 1.5), (px(2.0, 1.8), dict(ctrl=True)))
assert got["readout"] == "Distort" and got["distort"] == TR and got["distort_line"], got
corners = [(0.6, -0.1), (1.6, -0.1), (0.6, 1.5), (2.0, 1.8)]
box_is(corners)
assert same(ends(), [distorted(corners, p, LO, HI) for p in START]), ends()
press(px(1.2, 0.2), px(1.0, 0.1))
corners = [(x - 0.2, y - 0.1) for x, y in corners]
box_is(corners)
assert same(ends(), [distorted(corners, p, LO, HI) for p in START], 4e-3), ends()
c = shown()["pivot"]
pivot = ((c[0] - 400) / 100, (300 - c[1]) / 100)
grab = (corners[3][0] + 0.11, corners[3][1] + 0.11)
got = press(px(*grab), px(*turn(grab, 20.0)))
by = angle_to(grab, 20.0)
assert reads(got, by), (got, by)
corners = [turn(q, by) for q in corners]
box_is(corners)
assert same(ends(), [distorted(corners, p, LO, HI) for p in START], 4e-3), ends()
was = ends()
press(px(*corners[0]), px(corners[0][0] - 0.3, corners[0][1]), cancel=True)
assert same(ends(), was)
box_is(corners)
was = shown()["pivot"]
press(was, (was[0] + 40, was[1] + 30), cancel=True)
assert near(shown()["pivot"], was, 0.1), "Esc puts the pivot back"
for _ in range(3):
    assert ops.ed.undo() == OK
assert same(ends(), START)
assert near(shown()["pivot"], px(1.1, 0.7), 0.1), "undone, the pivot is in the box's middle again"
# A distort of a turned box goes on bending from before the first one (the knob turned it, the bones as they were).
swing(30.0)
first = shown()["handles"][TR]
press(first, (first[0] + 20, first[1] - 10), ctrl=True)
second = shown()["handles"][BL]
bent = shown()["handles"]
press(second, (second[0] - 20, second[1]), ctrl=True)
h = shown()["handles"]
assert near(h[TR], bent[TR], 0.3) and near(h[BL], (second[0] - 20, second[1]), 0.3), (bent, h)
pivot = (0.0, 0.0)
flat = [turn(p, -30.0) for p in START]
box = [turn(((h[i][0] - 400) / 100, (300 - h[i][1]) / 100), -30.0) for i in (BL, BR, TL, TR)]
lo, hi = [min(p) for p in zip(*flat)], [max(p) for p in zip(*flat)]
bent = [turn(distorted(box, p, lo, hi), 30.0) for p in flat]
assert same(ends(), bent, 6e-3), (ends(), bent)
for _ in range(2):
    assert ops.ed.undo() == OK
assert same(ends(), START)
click(shown()["knob"], twice=True)
# Turning: the box to 45 degrees.
c = shown()["pivot"]
pivot = ((c[0] - 400) / 100, (300 - c[1]) / 100)
grab = (1.71, 1.61)
got = press(px(*grab), px(*turn(grab, 35.0)), ctrl=True)
assert got["readout"] == "45.0°" and got["stop"] == 0, got
assert same(ends(), [turn(p, 45.0) for p in START], 4e-3), ends()
assert ops.ed.undo() == OK
got = press(px(*grab), px(*turn(grab, 5.0)), ctrl=True)
assert got["readout"] in ("0.0°", "-0.0°"), got
got = press(px(*grab), px(*turn(grab, 30.0)), shift=True)
assert got["readout"] == "3.0°", got
assert ops.ed.undo() == OK
# Of a box the knob turned 30 degrees, the box's own angle goes to 45: 15 degrees of turn.
swing(30.0)
c = shown()["pivot"]
pivot = ((c[0] - 400) / 100, (300 - c[1]) / 100)
h = shown()["handles"][TR]
out = math.hypot(h[0] - c[0], h[1] - c[1])
grab = (h[0] + (h[0] - c[0]) * 12 / out, h[1] + (h[1] - c[1]) * 12 / out)
grab = ((grab[0] - 400) / 100, (300 - grab[1]) / 100)
press(px(*grab), px(*turn(grab, 12.0)), ctrl=True)
assert same(ends(), [turn(p, 15.0) for p in START], 4e-3), (ends(), [turn(p, 15.0) for p in START])
assert ops.ed.undo() == OK and same(ends(), START)
click(shown()["knob"], twice=True)
# The knob on the bones' ends: the two tips' line.
tilt = math.degrees(math.atan2(1.1 - 1.5, 1.0))
got = swing(-20.0, ctrl=True)
assert got["stop"] == 2 and abs(float(got["readout"][4:-1]) - tilt) < 0.1, (tilt, got)
click(shown()["knob"], twice=True)
assert near(snapped(0.5, 0.0, ctrl=True), (0.6, -0.1), 0.01)
assert near(snapped(1.65, 1.0, ctrl=True), (1.6, 1.1), 0.01)
assert near(snapped(1.1, 1.45, ctrl=True), (1.1, 1.5), 0.01), "the box's top"

# --- Transform Layer: the look, the cursors, finer and 45 degree turns, the pivot's snap ------------------------------------
layers.active = layer
for l in layers.all():
    l.selected = l.id == layer.id
assert ops.test.push() == OK
assert ops.wm.tool_transform_layer() == OK
b = shown()
h = b["handles"]  # (round the curves' own box, a little outside their points)
assert b["drawn"] and h[TL][0] <= 300.1 and h[BR][0] > 499.9 and near(h[TOP], ((h[TL][0] + h[TR][0]) / 2, h[TL][1]), 0.01)
between = (h[TOP][0] * 0.5 + h[TR][0] * 0.5, h[TR][1])
assert shown(between)["cursor"] == "shear" and shown(px(0.6, 0.3))["cursor"] == "move"
out = (h[TR][0] + 13, h[TR][1] - 13)
assert shown(out)["cursor"] == "turn" and abs(shown(out)["cursor_degrees"] - 45.0) < 0.5
assert shown(b["pivot"])["cursor"] == "hand" and shown(b["knob"])["cursor"] == "", "no knob"
assert shown(h[TR], ctrl=True)["distort"] == -1 and shown(h[TR])["cursor"] == "", "a layer can't be distorted"
pivot = (0.0, 0.0)
grab = ((out[0] - 400) / 100, (300 - out[1]) / 100)
got = press(out, px(*turn(grab, 30.0)), shift=True)
assert reads(got, angle_to(grab, 30.0) / 10) and abs(layer.rotation - 3.0) < 0.1, (got, layer.rotation)
g = turn(grab, layer.rotation)
got = press(px(*g), px(*turn(g, 30.0)), ctrl=True)
assert got["stop"] == 0 and abs(layer.rotation - 45.0) < 0.05, (got, layer.rotation)
for _ in range(2):
    assert ops.ed.undo() == OK
assert abs(layer.rotation) < 1e-4
# Several layers: the box turned round them all.
assert wm.layer_box_drag("R", (1.0, 0.0), turn((1.0, 0.0), 50.0), ctrl=True)
assert abs(layer.rotation - 45.0) < 1e-2
assert ops.ed.undo() == OK
# A side dragged onto the opposite one leaves a layer thin, never flat: it can be pulled out again.
box = wm.layer_box()
assert wm.layer_box_drag("S", (box["hi"][0], 0.0), (box["lo"][0], 0.0), handle=5)
assert 0.0 < abs(layer.scale_x) < 1e-3, layer.scale_x
thin = shown()["handles"]
press(thin[RIGHT], (thin[RIGHT][0] + 60, thin[RIGHT][1]))
assert 0.1 < abs(layer.scale_x) < 10.0, layer.scale_x
for _ in range(2):
    assert ops.ed.undo() == OK
assert layer.scale_x == 1.0
right, middle = h[RIGHT], [(h[LEFT][i] + h[RIGHT][i]) / 2 for i in (0, 1)]
for x, y, to in ((0.2, 0.2, px(0.25, 0.25)), (-0.45, 0.05, px(-0.5, 0.0)), (1.1, 0.06, right), (0.06, 0.07, middle)):
    press(shown()["pivot"], px(x, y), ctrl=True)
    assert near(shown()["pivot"], to, 0.1), (x, y, to, shown()["pivot"])
press(shown()["pivot"], px(0.3, 0.1))
assert near(shown()["pivot"], px(0.3, 0.1), 1.0)

# --- A distorted box squared again: the pivot back where it sat; nothing bent twice -------------------------------------
layers.active = layer
layer.select_points(list(range(len(SHAPE))))
assert ops.test.push() == OK
assert ops.wm.tool_transform_points() == OK
click(shown()["knob"], twice=True)
click(shown()["pivot"], twice=True)
box_is([(-1, -0.5), (1, -0.5), (-1, 0.5), (1, 0.5)])


def distort():
    press(px(1, 0.5), px(1.6, 1.0), ctrl=True)
    assert near(shown()["handles"][BR], px(1, -0.5), 0.2)


def pivot_is(x, y, eps=0.3):
    assert near(shown()["pivot"], px(x, y), eps), (x, y, shown()["pivot"])


# The knob squares it, the pivot in the middle of the square box: there for the steps after too.
distort()
pivot_is(0, 0)
k = shown()["knob"]
press(k, (k[0] + 40, k[1] + 20), cancel=True)
pivot_is(0, 0)
press(k, (k[0] + 40, k[1] + 20))
pivot_is(0.3, 0.25)
assert ops.test.push() == OK
pivot_is(0.3, 0.25)
click(shown()["knob"], twice=True)
assert ops.ed.undo() == OK and same(points(), SHAPE)
# Another frame squares it.
distort()
doc.frame_current = 1
pivot_is(0.3, 0.25)
doc.frame_current = 0
pivot_is(0.3, 0.25)
assert ops.ed.undo() == OK and same(points(), SHAPE)
# The distort of a turned box undone: the box as it was turned, the pivot where it was put.
press(shown()["pivot"], px(0.5, 0.2))
press(px(1.15, 0.65), px(-0.65, 1.15))
turned = shown()
h = turned["handles"][TR]
press(h, (h[0] + 30, h[1] - 20), ctrl=True)
assert ops.ed.undo() == OK
assert same(shown()["handles"], turned["handles"], 0.3), (shown()["handles"], turned["handles"])
pivot_is(0.5, 0.2)
assert ops.ed.undo() == OK and same(points(), SHAPE)
click(shown()["pivot"], twice=True)
# A double click on the knob: the pivot where it was put in the square box.
press(shown()["pivot"], px(0.4, 0.1))
distort()
click(shown()["knob"], twice=True)
pivot_is(0.3 + 0.4, 0.25 + 0.1)
assert ops.ed.undo() == OK and same(points(), SHAPE)
click(shown()["pivot"], twice=True)
# The action panel after a second drag: from before the first, however often.
distort()
s = px(0.2, 0.1)
press(s, (s[0] + 30, s[1] - 10))
was = points()
for _ in range(2):
    assert wm.redo_last(**{n: v for n, v in wm.last_operation()[1].items() if n == "keep_poses"}) == "FINISHED"
    assert same(points(), was), (points(), was)
assert ops.ed.undo() == OK and not same(points(), SHAPE)
assert ops.ed.undo() == OK and same(points(), SHAPE)
# (After a drag of its own, from the step's own start.)
distort()
was = points()
assert ops.mesh.cage_transform(lo_x="-2", lo_y="-2", hi_x="2", hi_y="2", nodes="-1.5 -2 2.5 -2 -1.5 2 2.5 2") == OK
moved = points()
assert not same(moved, was)
assert wm.redo_last(keep_poses="0") == "FINISHED" and same(points(), moved), points()
for _ in range(2):
    assert ops.ed.undo() == OK
assert same(points(), SHAPE)
# Another mirroring or proportional editing, with which the first distort would be made again otherwise, squares it.
distort()
wm.set_proportional_editing(True)
box_is([(-1, -0.5), (1.6, -0.5), (-1, 1.0), (1.6, 1.0)])
wm.set_proportional_editing(False)
assert ops.ed.undo() == OK and same(points(), SHAPE)
distort()
wm.set_mirror_editing(True)
box_is([(-1, -0.5), (1.6, -0.5), (-1, 1.0), (1.6, 1.0)])
wm.set_mirror_editing(False)
# (Mirror X is the layer's: on and off are a step each.)
for _ in range(3):
    assert ops.ed.undo() == OK
assert same(points(), SHAPE)
# Flung further than a cage may go: as it was pressed, the bend still there.
distort()
was, kept = points(), shown()["handles"]
press(kept[TR], (4e9, 100.0), ctrl=True)
assert same(points(), was) and same(shown()["handles"], kept, 0.01)
assert ops.ed.undo() == OK and same(points(), SHAPE)
# A click on the pivot leaves it; a drag keeps the place it was grabbed by.
c = shown()["pivot"]
click((c[0] + 6, c[1] + 4))
pivot_is(0, 0, 0.01)
wm.box_gizmo([at((c[0] + 6, c[1] + 4), ctrl=True), at((c[0] + 6, c[1] + 4), down=True, ctrl=True),
              at((c[0] + 6, c[1] + 4), ctrl=True)])
pivot_is(0, 0, 0.01)
press((c[0] + 6, c[1] + 4), (c[0] + 36, c[1] + 24))
pivot_is(0.3, -0.2, 0.01)
click(shown()["pivot"], twice=True)
# Transform Bones: a bent box's press and release leave no frame without the box, and the bones as they are bent.
layers.active = rig
ops.armature.select_all()
assert ops.wm.tool_transform_bones() == OK
click(shown()["knob"], twice=True)
assert same(ends(), START)
press(px(1.6, 1.5), px(2.0, 1.8), ctrl=True)
was, kept = ends(), shown()["handles"]
inside = ((kept[BL][0] + kept[TR][0]) / 2 + 20, (kept[BL][1] + kept[TR][1]) / 2)
for end in (inside, (inside[0] + 30, inside[1])):
    seen = []
    for f in (at(inside), at(inside, down=True), at(end, down=True), at(end), at(end)):
        got = wm.box_gizmo([f])[0]
        seen.append((got["drawn"], got["cursor"], near(ends()[3], was[3], 0.31), same(ends(), START, 0.01)))
    assert seen == [(True, "move", True, False)] * 5, seen
p = ends()
seen = [wm.box_gizmo([f])[0] for f in (at(inside), at(inside, down=True), at((inside[0], inside[1] + 20), down=True),
                                       at((inside[0], inside[1] + 20), down=True, escape=True), at(inside))]
assert all(f["drawn"] for f in seen) and same(ends(), p), seen
kept = shown()["handles"]
press(kept[TR], (4e9, 100.0), ctrl=True)
assert same(ends(), p) and same(shown()["handles"], kept, 0.01)
assert wm.redo_last(only_bones="0") == "FINISHED" and same(ends(), p, 4e-3), (ends(), p)
for _ in range(2):
    assert ops.ed.undo() == OK
assert same(ends(), START)
# The knob squares it: the pivot where it sat in the square box, and there for the steps after. Pivot clicks with it bent.


def ends_middle():
    return [(min(p[i] for p in ends()) + max(p[i] for p in ends())) / 2 for i in (0, 1)]


press(px(1.6, 1.5), px(2.0, 1.8), ctrl=True)
x, y = ends_middle()
k = shown()["knob"]
press(k, (k[0] + 40, k[1] + 20))
middle = shown()["pivot"]
assert near(middle, px(x, y), 0.3), middle
assert ops.test.push() == OK
assert near(shown()["pivot"], middle, 0.1)
click(shown()["knob"], twice=True)
assert ops.ed.undo() == OK and same(ends(), START)
click(shown()["knob"], twice=True)
press(shown()["pivot"], px(1.3, 0.9))
press(px(1.6, 1.5), px(2.0, 1.8), ctrl=True)
click(shown()["knob"], twice=True)
x, y = ends_middle()
assert near(shown()["pivot"], px(x + 0.2, y + 0.2), 0.5), shown()["pivot"]
assert ops.ed.undo() == OK and same(ends(), START)
# The distort of a turned box undone: the box as it was turned, the pivot where it was put.
click(shown()["pivot"], twice=True)
press(shown()["pivot"], px(1.3, 0.9))
press(px(1.71, 1.61), px(0.6, 1.7))
turned = shown()
h = turned["handles"][TR]
press(h, (h[0] + 20, h[1] - 10), ctrl=True)
assert ops.ed.undo() == OK
assert same(shown()["handles"], turned["handles"], 0.3), (shown()["handles"], turned["handles"])
pivot_is(1.3, 0.9)
assert ops.ed.undo() == OK and same(ends(), START)
# Another bone picked, as many as before: a square box, the pivot in its middle.
rig.select_bone("arm")
assert ops.test.push() == OK
swing(30.0)
press(shown()["pivot"], px(0.2, 0.4))
rig.select_bone("side")
assert ops.test.push() == OK
h = shown()["handles"]
assert abs(h[TL][1] - h[TR][1]) < 0.01 and near(shown()["pivot"], px(1.6, 0.5), 0.3), (h, shown()["pivot"])
c = shown()["pivot"]
for end in ({}, dict(ctrl=True)):
    wm.box_gizmo([at((c[0] + 6, c[1] + 4), **end), at((c[0] + 6, c[1] + 4), down=True, **end), at((c[0] + 6, c[1] + 4), **end)])
    assert near(shown()["pivot"], c, 0.01)
press((c[0] + 6, c[1] + 4), (c[0] + 36, c[1] + 24))
assert near(shown()["pivot"], (c[0] + 30, c[1] + 20), 0.01)
# Transform Layer: the pivot alike, and a turn in a mirrored group the way the mouse goes.
layers.active = layer
for l in layers.all():
    l.selected = l.id == layer.id
assert ops.test.push() == OK
assert ops.wm.tool_transform_layer() == OK
c = shown()["pivot"]
for end in ({}, dict(ctrl=True)):
    wm.box_gizmo([at((c[0] + 6, c[1] + 4), **end), at((c[0] + 6, c[1] + 4), down=True, **end), at((c[0] + 6, c[1] + 4), **end)])
    assert near(shown()["pivot"], c, 0.01)
press((c[0] + 6, c[1] + 4), (c[0] + 36, c[1] + 24))
assert near(shown()["pivot"], (c[0] + 30, c[1] + 20), 0.1)
click(shown()["pivot"], twice=True)
assert ops.layer.new_group() == OK
group = layers.active
group.scale_x = -1.0
layers.active = layer
assert ops.layer.move_to_group(group=str(group.id)) == OK
layers.active = layer
for l in layers.all():
    l.selected = l.id == layer.id
assert ops.test.push() == OK
h = shown()["handles"]
c = shown()["pivot"]
right = max(h[:4], key=lambda p: p[0] - p[1])
grab = (right[0] + 12, right[1] - 12)
a = math.atan2(c[1] - grab[1], grab[0] - c[0]) + math.radians(30)
r = math.dist(grab, c)
press(grab, (c[0] + r * math.cos(a), c[1] - r * math.sin(a)))
assert abs(layer.rotation + 30.0) < 0.5, layer.rotation
g = shown()["handles"]
assert near(g[h.index(right)], (c[0] + math.cos(math.radians(30)) * (right[0] - c[0]) + math.sin(math.radians(30)) * (right[1] - c[1]),
                                c[1] - math.sin(math.radians(30)) * (right[0] - c[0]) + math.cos(math.radians(30)) * (right[1] - c[1])), 1.5)
assert ops.ed.undo() == OK
assert abs(layer.rotation) < 1e-4
# A click on several layers' box changes nothing, to the last bit (nothing is keyed, no step).
group.scale_x, group.scale_y, group.rotation, group.location_x, group.location_y = 1.37, 0.61, 33.0, 0.113, -0.271
layer.location_x, layer.location_y, layer.rotation = 0.3, 0.1, 17.0
assert ops.layer.new() == OK
other = layers.active
other.add_curve([(-0.4, -0.3), (0.7, 0.2), (0.1, 0.6)])
other.location_x, other.location_y = 0.217, -0.139
for l in layers.all():
    l.selected = l.id in (layer.id, other.id)
assert ops.test.push() == OK
auto_key, doc.auto_key = doc.auto_key, True
doc.frame_current = 5


def state():
    return [(l.location_x, l.location_y, l.rotation, l.scale_x, len(l.keyframes("position"))) for l in (layer, other)]


for k in range(12):
    doc.frame_current = 0
    group.rotation, group.scale_x, group.location_x = 33.0 + 7.3 * k, 1.37 - 0.11 * k, 1.431 + 0.37 * k
    group.shear_x, group.location_y, layer.location_x = -9.0 + k, 1.879 - 0.3 * k, 0.1471 + 0.29 * k
    assert ops.test.push() == OK
    doc.frame_current = 5
    was = state()
    h = shown()["handles"]
    middle = [(h[BL][i] + h[TR][i]) / 2 for i in (0, 1)]
    for p in (h[TR], h[LEFT], (middle[0] + 25, middle[1] + 5), (h[TR][0] + 13, h[TR][1] - 13), middle):
        click(p)
        assert state() == was, (k, p, state(), was)
doc.frame_current = 0
doc.auto_key = auto_key
other.selected = False
layers.active = layer
group.scale_x, group.scale_y, group.rotation, group.location_x, group.location_y = 1.0, 1.0, 0.0, 0.0, 0.0
group.shear_x = 0.0
layer.location_x, layer.location_y, layer.rotation = 0.0, 0.0, 0.0

# --- Warp keeps its grid and its knob; a Distort mode is gone ----------------------------------------------------------------
group.scale_x = 1.0
assert ops.test.push() == OK
layers.active = layer
assert ops.wm.tool_transform_points() == OK
layer.select_points(list(range(len(SHAPE))))
assert wm.gizmo_mode('WARP', 2) == ('WARP', 2)
node = px(0, 0)
assert shown(node)["cursor"] == "move"
press(node, px(0.2, 0.1))
assert not same(points(), SHAPE)
moved = points()
press(px(0.2, 0.1), px(0, 0))
assert same(points(), SHAPE), "it goes on bending from before the first drag: put back, all is as it was"
# Undone, the grid is as the drag undone back to left it (it goes on bending from before its first drag); redone, as
# the drag redone left it.
press(node, px(0.2, 0.1))
first = points()
press(px(0.2, 0.1), px(0.35, 0.3))
second = points()
assert ops.ed.undo() == OK and same(points(), first)
shown()
assert ops.ed.redo() == OK and same(points(), second)
press(px(0.35, 0.3), px(0, 0))
assert same(points(), SHAPE), "redone: the second drag's grid again"
assert ops.ed.undo() == OK and same(points(), second)
shown()
assert ops.ed.undo() == OK and same(points(), first)
press(px(0.2, 0.1), px(0, 0))
assert same(points(), SHAPE), "undone: the first drag's grid again"
# A distort, then a warp, undone: the distorted box in Transform again; redone, the grid in Warp.
wm.gizmo_mode('TRANSFORM')
press(px(1, 0.5), px(1.3, 0.8), ctrl=True)
bent = shown()["handles"]
assert near(bent[TR], px(1.3, 0.8), 0.3), bent
distorted_points = points()
assert wm.gizmo_mode('WARP', 2) == ('WARP', 2)
press(node, px(-0.2, -0.1))
warped = points()
assert ops.ed.undo() == OK and same(points(), distorted_points)
h = shown()["handles"]
assert wm.gizmo_mode()[0] == 'TRANSFORM' and same(h, bent, 0.01), (wm.gizmo_mode(), h)
assert ops.ed.redo() == OK and same(points(), warped)
shown()
assert wm.gizmo_mode() == ('WARP', 2)
for _ in range(2):
    assert ops.ed.undo() == OK
assert same(points(), SHAPE)
shown()
# Transform Bones alike.
wm.gizmo_mode('TRANSFORM')
layers.active = rig
ops.armature.select_all()
assert ops.wm.tool_transform_bones() == OK
click(shown()["knob"], twice=True)
before_bones = ends()
h = shown()["handles"]
press(h[TR], (h[TR][0] + 30.0, h[TR][1] - 25.0), ctrl=True)
bent = shown()["handles"]
distorted_ends = ends()
assert not same(distorted_ends, before_bones)
assert wm.gizmo_mode('WARP', 2) == ('WARP', 2)
corner = px(max(p[0] for p in distorted_ends), max(p[1] for p in distorted_ends))  # the new grid's top right node
press(corner, (corner[0] + 25.0, corner[1] + 20.0))
warped = ends()
assert not same(warped, distorted_ends)
assert ops.ed.undo() == OK and same(ends(), distorted_ends)
h = shown()["handles"]
assert wm.gizmo_mode()[0] == 'TRANSFORM' and same(h, bent, 0.01), (wm.gizmo_mode(), h, bent)
assert ops.ed.redo() == OK and same(ends(), warped)
shown()
assert wm.gizmo_mode() == ('WARP', 2)
for _ in range(2):
    assert ops.ed.undo() == OK
assert same(ends(), before_bones)
shown()
layers.active = layer
assert ops.wm.tool_transform_points() == OK
wm.gizmo_mode('TRANSFORM')
try:
    wm.gizmo_mode('DISTORT')
    raise AssertionError("Distort is Ctrl now, not a mode")
except ValueError:
    pass

# --- Let go: the frame the drag ends draws the box as it now is (no pivot back where it was, no box missing) ------------
for tool in ("tool_transform_points", "tool_transform_layer"):
    assert getattr(ops.wm, tool)() == OK
    rest = shown()
    pivot_to = (rest["pivot"][0] + 70.0, rest["pivot"][1] + 40.0)
    frames = [at(rest["pivot"]), at(rest["pivot"], down=True), at(pivot_to, down=True), at(pivot_to, down=True),
              at(pivot_to)]
    wm.box_gizmo(frames)
    right = shown()["handles"][RIGHT]
    to = (right[0] + 60.0, right[1])
    got = wm.box_gizmo([at(right), at(right, down=True), at(to, down=True), at(to, down=True), at(to), at(to), at(to)])
    let_go, after = got[4], got[6]
    assert let_go["drawn"] and near(let_go["pivot"], after["pivot"], 0.01), (tool, let_go["pivot"], after["pivot"])
    assert all(near(a, b, 0.01) for a, b in zip(let_go["handles"], after["handles"])), tool

# --- A shear's box stays leaning when it is let go (it was squared round what it sheared) ----------------------------------
def upright(h):
    return abs(h[TL][0] - h[BL][0]) < 0.5 and abs(h[TR][0] - h[BR][0]) < 0.5


for tool, pick in (("tool_transform_points", layer), ("tool_transform_bones", rig), ("tool_transform_layer", layer)):
    layers.active = pick
    if pick is layer:
        layer.select_points(list(range(len(SHAPE))))
    assert getattr(ops.wm, tool)() == OK
    click(shown()["knob"], twice=True)
    h = shown()["handles"]
    assert upright(h), (tool, h)
    edge = tuple(h[TOP][i] * 0.5 + h[TR][i] * 0.5 for i in (0, 1))
    assert shown(edge)["cursor"] == "shear", tool
    got = wm.box_gizmo([at(edge), at(edge, down=True), at((edge[0] + 40, edge[1]), down=True),
                        at((edge[0] + 40, edge[1]), down=True), at((edge[0] + 40, edge[1])), at((edge[0] + 40, edge[1]))])
    held, after = got[3]["handles"], got[5]["handles"]
    assert all(near(a, b, 0.5) for a, b in zip(held, after)), (tool, held, after)
    assert not upright(after) and near(after[BL], h[BL], 0.5) and near(after[BR], h[BR], 0.5), (tool, after)
    assert abs((after[TL][0] - h[TL][0]) - (after[TR][0] - h[TR][0])) < 0.5, (tool, h, after)
    assert ops.ed.undo() == OK

# --- Reset (the header's): the box squared with its layer again, what it holds left where it is ----------------------------
def bounds_box(h):
    xs, ys = [p[0] for p in h[:4]], [p[1] for p in h[:4]]
    return min(xs), min(ys), max(xs), max(ys)


for tool, pick in (("tool_transform_points", layer), ("tool_transform_bones", rig)):
    layers.active = pick
    if pick is layer:
        layer.select_points(list(range(len(SHAPE))))
    assert getattr(ops.wm, tool)() == OK
    click(shown()["knob"], twice=True)
    square = shown()["handles"]
    corner = square[TR]
    press(corner, (corner[0] + 40, corner[1] - 30), ctrl=True)
    bent = shown()["handles"]
    assert not upright(bent), tool
    held = points() if pick is layer else ends()
    assert ops.view.transform_box_reset() == OK
    h = shown()["handles"]
    assert upright(h) and abs(h[TL][1] - h[TR][1]) < 0.5, (tool, h)
    # Round what it holds: the shape's corners are the bent box's.
    assert pick is not layer or near(bounds_box(h), bounds_box(bent), 1.0), (tool, h, bent)
    assert same(points() if pick is layer else ends(), held), "the points and bones stay"
    # A Warp grid goes too (points: the bones' ends sit on the grid's corners, which its middle doesn't move).
    if pick is layer:
        assert wm.gizmo_mode('WARP', 2) == ('WARP', 2)
        x0, y0, x1, y1 = bounds_box(h)
        middle = ((x0 + x1) / 2, (y0 + y1) / 2)
        unwarped = points()
        press(middle, (middle[0] + 30, middle[1] + 30))
        assert not same(points(), unwarped, 0.01), "warped"
        assert ops.view.transform_box_reset() == OK
        # The grid starts again round what it holds: its middle dragged back doesn't put the first drag back.
        press((middle[0] + 30, middle[1] + 30), middle)
        assert not same(points(), unwarped, 0.01)
    wm.gizmo_mode('TRANSFORM')
    for _ in range(3 if pick is layer else 1):
        assert ops.ed.undo() == OK

# --- A Points drag's move, scale and turn are the ViewportActionPanel's (mesh.transform_selected), changed there after -----
layers.active = layer
layer.select_points(list(range(len(SHAPE))))
assert ops.wm.tool_transform_points() == OK
click(shown()["knob"], twice=True)
before = points()
h = shown()["handles"]
inside = tuple((h[BL][i] + h[TR][i]) / 2 + 13 for i in (0, 1))
press(inside, (inside[0] + 50, inside[1] - 20))
name, args, _ = wm.last_operation()
mx, my = float(args["move_x"]), float(args["move_y"])
assert name == "mesh.transform_selected" and mx > 0.3 and abs(my - 0.2) < 1e-3, args
assert same(points(), [(x + mx, y + my) for x, y in before], 1e-3)
assert wm.redo_last(move_x="1", move_y="0") == "FINISHED"
assert same(points(), [(x + 1.0, y) for x, y in before], 1e-3), "the panel's Move X"
assert ops.ed.undo() == OK and same(points(), before, 1e-3)
# Scaled by the right side: about the left side, Scale X in the panel.
h = shown()["handles"]
left = h[LEFT][0]
press(h[RIGHT], (h[RIGHT][0] + (h[RIGHT][0] - left), h[RIGHT][1]))
name, args, _ = wm.last_operation()
sx = float(args["scale_x"])
assert name == "mesh.transform_selected" and abs(sx - 2.0) < 0.01 and float(args["scale_y"]) == 1.0, args
assert near((float(args["move_x"]), float(args["move_y"])), (0.0, 0.0), 1e-4), "about the side it keeps"
lx = float(args["pivot_x"])
assert abs(lx - (left - 400) / 100) < 1e-3, args
assert same(points(), [(lx + (x - lx) * sx, y) for x, y in before], 1e-3)
assert wm.redo_last(scale_x="3") == "FINISHED"
assert same(points(), [(lx + (x - lx) * 3, y) for x, y in before], 1e-3), "the panel's Scale X"
assert ops.ed.undo() == OK and same(points(), before, 1e-3)
# Turned: Angle in the panel, about the pivot (put back in the box's middle first; this layer is in a scaled group by
# now, so the place is read from the points, not the screen).
click(shown()["pivot"], twice=True)
c = shown()["pivot"]
pivot = ((c[0] - 400) / 100, (300 - c[1]) / 100)
h = shown()["handles"]
out = math.hypot(h[TR][0] - c[0], h[TR][1] - c[1])
grab = (h[TR][0] + (h[TR][0] - c[0]) * 12 / out, h[TR][1] + (h[TR][1] - c[1]) * 12 / out)
grab = ((grab[0] - 400) / 100, (300 - grab[1]) / 100)
press(px(*grab), px(*turn(grab, 20.0)))
name, args, _ = wm.last_operation()
assert name == "mesh.transform_selected" and abs(float(args["angle"]) - 20.0) < 3.0, args
xs, ys = [p[0] for p in before], [p[1] for p in before]
pivot = ((min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2)
assert near((float(args["pivot_x"]), float(args["pivot_y"])), pivot, 1e-3), (args, pivot)
assert same(points(), [turn(p, float(args["angle"])) for p in before], 1e-3)
assert wm.redo_last(angle="90") == "FINISHED"
assert same(points(), [turn(p, 90.0) for p in before], 1e-3), "the panel's Angle"
assert ops.ed.undo() == OK and same(points(), before, 1e-3)

# --- A layer squashed one way: the box round a drawing there is as big as it, either way ---------------------------------
# Its least size was worked out by the layer's x alone: at a tenth of its width the box was three times as tall as the drawing, and
# dragged wide it was laid anew as the mouse came up.
for sx, sy in ((0.1, 1.0), (1.0, 0.1), (0.1, 3.0)):
    assert ops.wm.read_homefile(confirmed="1") == OK
    doc.frame_current = 0
    l = layers.active
    l.add_curve([(-0.9, -0.4), (0.9, -0.4), (0.9, 0.4), (-0.9, 0.4)])
    l.scale_x, l.scale_y = sx, sy
    ops.test.push()
    ops.mesh.select_all()
    ops.wm.tool_transform_points()
    corners = shown()["handles"][:4]
    wide, tall = (max(c[i] for c in corners) - min(c[i] for c in corners) for i in (0, 1))
    assert abs(wide - max(180.0 * sx, 48.0)) < 1.0 and abs(tall - max(80.0 * sy, 48.0)) < 1.0, (sx, sy, wide, tall)

# --- The cursors' pictures -----------------------------------------------------------------------------------------------------
for sign in ("turn", "shear", "move", "plus"):
    for size in (32, 64):
        img = wm.cursor_image(sign, 0.0, size)
        assert len(img) == size * size * 4
        alpha = [img[i * 4 + 3] for i in range(size * size)]
        assert max(alpha) == 255 and alpha[0] == 0
        whites = [i for i in range(size * size) if img[i * 4] > 250 and alpha[i] > 250]
        blacks = [i for i in range(size * size) if img[i * 4] < 30 and alpha[i] > 250]
        assert len(whites) > size and len(blacks) > size // 2, (sign, size, len(whites), len(blacks))
        # The same either side, and white never on the edge of it (the border is all round).
        for y in range(size):
            for x in range(size):
                assert abs(alpha[y * size + x] - alpha[y * size + size - 1 - x]) <= 2, (sign, x, y)
                if img[(y * size + x) * 4] > 200 and alpha[y * size + x] > 200:
                    assert all(alpha[(y + dy) * size + x + dx] > 0 for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)))
# The Shape tool's plus: arms reaching 5 (15 pixels across with the border), with no heads, solid.
plus, move = wm.cursor_image("plus"), wm.cursor_image("move")
assert plus[(16 * 32 + 16) * 4] > 250 and plus[(16 * 32 + 16) * 4 + 3] == 255, "solid in the middle"
assert plus[(16 * 32 + 8) * 4 + 3] > 0 and plus[(16 * 32 + 7) * 4 + 3] == 0, "15 pixels across"
assert sum(1 for x in range(32) if plus[(16 * 32 + x) * 4 + 3] > 0) == 16, "the arms with their border"
assert plus[(12 * 32 + 8) * 4 + 3] == 0 and move[(13 * 32 + 5) * 4 + 3] > 0, "no heads"
up, side_on = wm.cursor_image("shear", 0.0), wm.cursor_image("shear", 90.0)
assert up[(4 * 32 + 16) * 4 + 3] > 0 and up[(16 * 32 + 4) * 4 + 3] == 0, "up and down"
assert side_on[(16 * 32 + 4) * 4 + 3] > 0 and side_on[(4 * 32 + 16) * 4 + 3] == 0, "turned: sideways"

# --- Auto Keying switched off and on between two drags of a kept box stays as it was switched ---------------------------
for kind in ("points", "bones"):
    assert ops.wm.read_homefile(confirmed="1") == OK
    if kind == "bones":
        assert ops.layer.new_bone() == OK
        assert ops.armature.bone_add(name="Arm", head_x="0", head_y="0", tail_x="1", tail_y="0.5") == OK
        assert ops.armature.bone_add(name="Hand", head_x="0", head_y="1", tail_x="1", tail_y="1") == OK
        ops.armature.select_all()
        assert ops.wm.tool_transform_bones() == OK
    else:
        layers.active.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
        assert ops.mesh.select_all() == OK
        assert ops.wm.tool_transform_points() == OK
    doc.auto_key = True
    box = shown()
    assert box["drawn"], kind
    press(box["handles"][TR], tuple(v + 30.0 for v in box["handles"][TR]), ctrl=True)
    # (After an undo too, which brings the box back as the first drag left it.)
    for on, undo in ((False, False), (False, True), (True, False), (True, True)):
        doc.auto_key, doc.motion_paths = on, on
        if undo:
            assert ops.ed.undo() == OK
        box = shown()
        press(box["handles"][BR], (box["handles"][BR][0] + 20.0, box["handles"][BR][1]))
        assert (doc.auto_key, doc.motion_paths) == (on, on), (kind, "switched", on, "and dragged:", doc.auto_key, doc.motion_paths)

print("transform box: ok")
