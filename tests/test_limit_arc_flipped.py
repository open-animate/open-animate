"""A Limit Angle's end pointed at a place lets the bone turn just that far, under a bone flipped by a pose or on frame 0
too: what is set is what holds the bone, and the mirror image of the same limits unflipped.

In a window, the arc's ends are also where they can be taken hold of: each where the bone comes to a stop.

Run with:  OpenAnimate --background --python tests/test_limit_arc_flipped.py, and in a window
"""

import math

import _oanim
import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
FRAME = 12
PLACES = {"Arm": ((0.5, -0.5), (0.3, 0.9)), "Hand": ((0.9, 0.1), (-0.1, 0.9))}


def rig():
    return next(l for l in layers.all() if l.name == "Rig")


def bone(name):
    return next(b for b in rig().bones if b["name"] == name)


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def start(scale, frame, **relations):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    for name, head, tail, parent in (("Body", (0, -1), (0, -0.5), ""), ("Arm", (0, 0), (0.8, 0.2), "Body"),
                                     ("Hand", (0.8, 0.2), (1.2, 0.6), "Arm")):
        assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                     tail_y=repr(tail[1]), parent=parent) == FIN
        ops.armature.select_none()
    layers.active = rig()
    for name in PLACES:
        assert ops.armature.constraint_add(type="LIMIT_ANGLE", bone=name) == FIN
        rig().bone_constraint_set(name, 0, min_angle=-0.4, max_angle=0.4)
    if relations:
        assert ops.armature.bone_relations_set(bone="Arm", **relations) == FIN
    doc.frame_current = frame
    rig().bone_set("Body", scale=scale)
    look(frame)


def limits(name):
    c = rig().bone_constraints(name)[0]
    return c["min_angle"], c["max_angle"]


def way(name):
    b = bone(name)
    return math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0])


def stops(name):
    """Which ways the bone points turned as far as it goes, Min's and Max's."""
    rest = bone(name)["angle"]
    out = []
    for far in (-2.8, 2.8):
        rig().bone_set(name, angle=rest + far)
        look(doc.frame_current)
        out.append(way(name))
    rig().bone_set(name, angle=rest)
    look(doc.frame_current)
    return out


def set_ends(name, side):
    """Each end pointed at its place, seen from the bone's base (mirrored by `side` -1); returns the ways pointed."""
    ways = []
    for end, (x, y) in zip(("MIN", "MAX"), PLACES[name]):
        look(doc.frame_current)
        h = bone(name)["head"]
        assert ops.armature.limit_angle_end_set(bone=name, index="0", end=end, x=repr(h[0] + side * x),
                                                y=repr(h[1] + y)) == FIN
        ways.append(math.atan2(y, side * x))
    return ways


def off(a, b):
    return abs(math.remainder(a - b, 2 * math.pi))


for name in PLACES:
    start((1, 1), FRAME)
    set_ends(name, 1)
    plain = limits(name)
    for scale, frame in (((-1, 1), FRAME), ((-1, 1), 0), ((-1.5, 1.5), FRAME)):
        start(scale, frame)
        ways = set_ends(name, -1)
        what = (name, "under a body", scale, "on frame", frame)
        for a, b in zip(limits(name), plain):
            assert abs(a - b) < 1e-3, (what, "the mirror image's limits", limits(name), plain)
        # The bone's own angle runs the other way, so Min's stop is still Min's.
        doc.frame_current = FRAME
        for got, want in zip(stops(name), ways):
            assert off(got, want) < 1e-3, (what, "the bone stops where the ends point", got, want)

# Taking no size from the flipped body, it isn't flipped: the ends as they are pointed, the bone stopping there.
start((-1, 1), FRAME, inherit_scale="NONE")
ways = set_ends("Arm", 1)
for got, want in zip(stops("Arm"), ways):
    assert off(got, want) < 1e-3, ("taking no size", got, want)

# A bone in a bone layer of its own, hung from the body in the one around it: the same, whatever it takes from the body.
def hang(scale, angle, frame, **relations):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    outer = layers.active
    outer.name = "Outer"
    assert ops.armature.bone_add(name="Body", head_x="0", head_y="-1", tail_x="0", tail_y="-0.5") == FIN
    ops.armature.select_none()
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    if rig().parent is None:
        assert ops.layer.move_to_group(group=str(outer.id)) == FIN
    layers.active = rig()
    assert ops.armature.bone_add(name="Arm", head_x="0", head_y="0", tail_x="0.8", tail_y="0.2") == FIN
    assert ops.armature.bone_parent_set(bone="Arm", parent="Body", parent_layer=str(outer.id)) == FIN
    assert ops.armature.constraint_add(type="LIMIT_ANGLE", bone="Arm") == FIN
    rig().bone_constraint_set("Arm", 0, min_angle=-0.4, max_angle=0.4)
    for option, value in relations.items():
        assert ops.armature.bone_relations_set(bone="Arm", **{option: value}) == FIN
    doc.frame_current = frame
    next(l for l in layers.all() if l.name == "Outer").bone_set("Body", scale=scale, angle=math.pi / 2 + angle)
    look(frame)


for scale, angle in (((1, 1), 0.7), ((-1, 1), 0.0), ((-1, 1), 0.7), ((1, 0.5), 0.3)):
    for relations in ({}, {"inherit_rotation": "0"}, {"inherit_scale": "NONE"},
                      {"inherit_rotation": "0", "inherit_scale": "NONE"}):
        hang(scale, angle, FRAME, **relations)
        ways = set_ends("Arm", -1 if scale[0] < 0 and relations.get("inherit_scale") != "NONE" else 1)
        for got, want in zip(stops("Arm"), ways):
            assert off(got, want) < 1e-3, ("hung from a layer around it", scale, angle, relations, got, want)

# --- In a window: the ends are drawn where the bone stops, and dragged go under the mouse -----------------------------
RIG = """
ops.wm.read_homefile(confirmed='1')
doc.auto_key, doc.frame_current = True, 0
ops.layer.select_none()
ops.layer.new_bone()
R = L.active
for name, head, tail, parent in (('Body', (0, -.7), (0, -.3), ''), ('Arm', (0, 0), (.4, .1), 'Body')):
    ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                          parent=parent)
    ops.armature.select_none()
assert ops.armature.constraint_add(type='LIMIT_ANGLE', bone='Arm') == {'FINISHED'}
R.bone_constraint_set('Arm', 0, min_angle=-.5, max_angle=1.)
R.bone_set('Body', scale=(%d, 1))
doc.frame_current = 0
R.select_bone('Arm')
ops.wm.tool_select()
"""


def in_a_window():
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_limit_arc_")
    session = os.path.join(work, "private.json")
    begin = os.path.join(work, "start.py")
    with open(begin, "w") as f:
        f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                % session)
    env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
    os.makedirs(env["LOCALAPPDATA"])
    proc = subprocess.Popen([sys.executable, "--python", begin], env=env, cwd=work, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        for _ in range(120):
            if os.path.exists(session) and os.path.getsize(session) > 0:
                break
            assert proc.poll() is None, "the private copy closed"
            time.sleep(0.5)
        time.sleep(0.5)
        oa_remote.move_to_left_monitor(json.load(open(session))["pid"])

        def go(code, wait=0.1):
            out = oa_remote.run(session, "import json, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n"
                                         "doc, L = oanim.data.document, oanim.data.layers\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expr):
            return json.loads(go("print(json.dumps(%s))" % expr, 0).splitlines()[-1])

        def drag(a, b):
            half = ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2)
            for (x, y), more in ((a, ""), (a, ""), (a, ", 0, True"), (half, ", None, True"), (b, ", None, True"),
                                 (b, ", None, True"), (b, ", 0, False")):
                go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.05)
            time.sleep(0.2)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        # Where the canvas's places are on the screen: a line drawn between two known ones.
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')", 0.6)
        p, q = (450.0, 300.0), (650.0, 400.0)
        drag(p, q)
        (ax, ay), (bx, by) = get("[list(L.active.points[0])[:2], list(L.active.points[-1])[:2]]")
        scale = (q[0] - p[0]) / (bx - ax)

        for side in (1, -1):
            for end, turn in (("max_angle", 1.0), ("min_angle", -0.5)):
                go(RIG % side, 0.5)
                # Where the arm points at that end: turned from its setup, the mirror image of it under a flipped body.
                at = math.atan2(0.1, 0.4) + turn
                x, y = p[0] + (0 - ax) * scale, p[1] - (0 - ay) * scale
                grip = (x + side * 24 * math.cos(at), y - 24 * math.sin(at))
                to = at + (0.6 if turn > 0 else -0.6)
                drag(grip, (x + side * 90 * math.cos(to), y - 90 * math.sin(to)))
                got = get("L.active.bone_constraints('Arm')[0]")[end]
                want = turn + (0.6 if turn > 0 else -0.6)
                assert abs(got - want) < 0.05, ("the end dragged from where it is drawn", side, end, got, want)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("no GL, the drags skipped")
else:
    in_a_window()
print("ok")
