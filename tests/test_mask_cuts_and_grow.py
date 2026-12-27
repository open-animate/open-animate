"""Masks that cut only lines or only fills, and Grow on a masking layer's line, drawn in a window (a private copy): a layer
drawn whole first (Line: Under, an Alpha Mask beside, faded, a blend mode, a faded group) is still cut in the one part, and
Grow makes the line bigger or smaller with no gap. Vector files: a line bent by an Envelope as it is drawn, and Line: Under
said to be left out.
Run: OpenAnimate --background --python tests/test_mask_cuts_and_grow.py
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

import _oanim
import oanim

SCENE = r'''
import oanim, _oanim
ops, wm = oanim.ops, oanim.wm
W, H, ZOOM = 480, 270, 135.0
def fresh():
    global doc, L
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    doc, L = oanim.data.document, oanim.data.layers
    doc.frame_current, doc.width, doc.height = 0, W, H
def box(name, a, b, color, line=0.04, line_color=(0, 1, 0, 1)):
    ops.layer.new()
    layer = L.active
    layer.name = name
    layer.add_primitive("BOX", [a, b], fill=True)
    layer.set_shape_style(0, fill=color, has_outline=line > 0, line=line_color, line_width=line or .01)
    ops.mesh.select_none()
    return layer
def picture(solid):
    out = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, touch=True, solid=solid, renderer=60 + solid)[0]
    return lambda x, y: tuple(out[(int((y + 1) * ZOOM) * W + int(x * ZOOM + W / 2)) * 4:][:4])
'''
exec(SCENE)
FIN = {"FINISHED"}

# (Vector files, no window needed.)
work = tempfile.mkdtemp(prefix="oanim_mask_cuts_")
fresh()
box("mask", (-.5, -.6), (.5, .6), (1, 0, 0, 1), .1)
L.active = box("art", (-1.5, -.3), (1.5, .3), (0, 0, 1, 1), 0)
assert ops.mask.add(sources="mask", mode="ADD", shape="FILLS_ONLY", line="UNDER") == FIN
for under in (True, False):
    L["mask"].visible = under
    assert ops.export.svg(filepath=os.path.join(work, "under.svg")) == FIN
    assert ("Line: Under" in str(wm.banner_report())) == under, (under, wm.banner_report())

fresh()
art = box("art", (-1, -.6), (1, .6), (1, 1, 1, 1), .12, (0, 0, 1, 1))
ops.layer.new()
cage = L.active
cage.name = "cage"
cage.add_curve([(-1.2, -.8), (1.2, -.8), (1.2, .8), (-1.2, .8)], closed=True, fill=False)
cage.render_visible = False
L.active = art
assert ops.object.modifier_add(type="CAGE_DEFORM") == FIN
art.modifier_set(0, layer="cage", shape=cage.shapes[0][0])
assert art.modifiers[0]["cage_method"] == "ENVELOPE", art.modifiers[0]
doc.frame_current = 10
cage.set_point(1, (1.2, -.2))
cage.set_point(2, (1.2, .2))
doc.frame_current = 9
doc.frame_current = 10
path = os.path.join(work, "bent.svg")
assert ops.export.svg(filepath=path, width=W, height=H) == FIN
text = open(path).read()
blue = [p for p in re.findall(r"<path[^>]*>", text) if re.search(r"#0000ff", p, re.I)]
assert len(blue) == 1, blue
rings, at = [], None
for op, rest in re.findall(r"([MLCHVZz])([^A-Za-z]*)", re.search(r' d="([^"]*)"', blue[0]).group(1)):
    n = [float(v) for v in re.findall(r"-?[\d.]+", rest)]
    if op == "M":
        rings.append([])
    if op in "ML":
        rings[-1] += list(zip(n[::2], n[1::2]))
    elif op == "C":
        rings[-1] += list(zip(n[4::6], n[5::6]))


def band(x):
    """How thick the topmost of the line is down the picture at x."""
    hits = []
    for r in rings:
        for (ax, ay), (bx, by) in zip(r, r[1:] + r[:1]):
            if (ax <= x) != (bx <= x):
                hits.append((ay + (by - ay) * (x - ax) / (bx - ax), 1 if bx > ax else -1))
    hits.sort()
    wound = 0
    for y, way in hits:
        wound += way
        if wound == 0:
            return y - hits[0][0]


# (What the render has there: 57 of 1080 at 500 of 1920, 69 at 1200.)
assert abs(band(125) - 57 / 4) < .6 and abs(band(300) - 69 / 4) < .6, (band(125), band(300))
shutil.rmtree(work, ignore_errors=True)


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_mask_cuts_")
    session = os.path.join(work, "private.json")
    start = os.path.join(work, "start.py")
    with open(start, "w") as f:
        f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                % session)
    env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
    os.makedirs(env["LOCALAPPDATA"])
    proc = subprocess.Popen([sys.executable, "--python", start], env=env, cwd=work, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        for _ in range(120):
            if os.path.exists(session) and os.path.getsize(session) > 0:
                break
            assert proc.poll() is None, "the private copy closed"
            time.sleep(0.5)
        time.sleep(0.5)
        oa_remote.move_to_left_monitor(json.load(open(session))["pid"])

        def get(code):
            return json.loads(oa_remote.run(session, "import json\n" + SCENE + code).strip().splitlines()[-1])

        # --- Cuts: only the fills, or only the lines, are cut, however the layer is drawn
        wrong = get(r"""
wrong = []
for how in ("plain", "under", "alpha", "half", "multiply", "half multiply"):
    for where in ("layer", "group", "in a group"):
        for cuts in ("ALL", "FILLS", "LINES"):
            fresh()
            box("mask", (-.5, -.6), (.5, .6), (1, 0, 0, 1)).visible = how == "under"
            box("all", (-3, -2), (3, 2), (1, 1, 1, 1)).visible = False
            L.active = top = box("art", (-1.5, -.3), (1.5, .3), (0, 0, 1, 1))
            if where != "layer":
                ops.layer.group()
                top = L.active
                if where == "in a group":
                    L.active = L["art"]
            extra = dict(shape="FILLS_ONLY", line="UNDER") if how == "under" else {}
            assert ops.mask.add(sources="mask", mode="ADD", cuts=cuts, **extra) == {"FINISHED"}
            if how == "alpha":
                assert ops.mask.add(sources="all", mode="ADD", kind="ALPHA") == {"FINISHED"}
            if "half" in how:
                top.opacity = .5
            if "multiply" in how:
                top.blend_mode = "MULTIPLY"
            for solid in (False, True):
                at = picture(solid)
                line = lambda x: max(at(x, .3 + d / ZOOM)[1] for d in (-1, 0, 1)) > 50
                got = [at(-1.2, 0)[3] > 50, line(-1.2), at(0, 0)[3] > 50, line(0)]
                if got != [cuts == "LINES", cuts == "FILLS", True, True]:
                    wrong.append([how, where, cuts, solid, got])
print(json.dumps(wrong))
""")
        assert wrong == [], wrong[:6]

        # --- Grow: a masking layer's line grows and shrinks with its area, no gap between them
        rows = get(r"""
rows = []
for line, shape in ((0, "AS_DRAWN"), (.08, "AS_DRAWN"), (.08, "STROKES_ONLY")):
    for grow in (0, 2, 8, -1, -2, -3, -4, -8):
        fresh()
        box("mask", (-.5, -.4), (.3, .3), (1, .8, 0, 1), line).visible = False
        L.active = box("art", (-1.2, -.7), (.9, .6), (1, 0, 0, 1), 0)
        assert ops.mask.add(sources="mask", shape=shape, grow=grow) == {"FINISHED"}
        for solid in (False, True):
            at = picture(solid)
            shown = [at((x + .5 - W / 2) / ZOOM, -.05)[3] > 127 for x in range(W)]
            runs = sum(1 for a, b in zip([False] + shown, shown) if b and not a)
            rows.append([line, shape, grow, solid, sum(shown), runs])
print(json.dumps(rows))
""")
        plain = {(r[0], r[1], r[3]): r[4] for r in rows if r[2] == 0}
        for line, shape, grow, solid, wide, runs in rows:
            each = 4 if shape == "STROKES_ONLY" else 2
            want = max(plain[line, shape, solid] + each * grow, 0)
            assert abs(wide - want) <= 2, (line, shape, grow, solid, wide, want)
            assert runs == (0 if want == 0 else 2 if shape == "STROKES_ONLY" else 1), (line, shape, grow, solid, runs)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("mask cuts and grow: no GL, the pictures skipped")
else:
    in_a_window()
print("mask cuts and grow: ok")
