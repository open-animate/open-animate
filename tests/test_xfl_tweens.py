"""The classic tweens of an XFL .fla: a tween's ease (a strength, or a curve of its own), its fade and the turns its Rotate
adds come over as they are there, frame by frame, and a symbol shown still in the middle of one shows it as it is then
(scripts/modules/oanim/io_fla.py, io_xfl.py). An ease that can't be carried over exactly is said.

Run with:  OpenAnimate --background --python tests/test_xfl_tweens.py
"""

import pathlib
import re
import tempfile
import zipfile

import oanim
import oanim.io_fla

W, H, FRAMES = 640, 480, 20
NS = 'xmlns="http://ns.adobe.com/xfl/2008/"'
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_tweens_"))
file = folder / "tween.fla"

SQUARE = ('<DOMShape><fills><FillStyle index="1"><SolidColor color="#0000FF"/></FillStyle></fills>'
          '<edges><Edge fillStyle1="1" edges="!0 0|200 0|200 200|0 200|0 0"/></edges></DOMShape>')


def box(x, alpha=1.0, turn=None, symbol="Box", first=0):
    a, b = {None: (1, 0), 90: (0, 1), -90: (0, -1)}[turn]
    return ('<DOMSymbolInstance libraryItemName="%s" name="%s" symbolType="graphic" loop="single frame" firstFrame="%d">'
            '<matrix><Matrix a="%d" b="%d" c="%d" d="%d" tx="%d" ty="100"/></matrix>'
            '<color><Color alphaMultiplier="%g"/></color></DOMSymbolInstance>' % (symbol, symbol, first, a, b, -b, a, x, alpha))


def tween(attributes, start, end, eases=""):
    """A layer whose box goes from `start` to `end` in FRAMES frames, then rests."""
    return ('<layers><DOMLayer name="Art"><frames>'
            '<DOMFrame index="0" duration="%d" tweenType="motion" %s>%s<elements>%s</elements></DOMFrame>'
            '<DOMFrame index="%d" duration="5"><elements>%s</elements></DOMFrame></frames></DOMLayer></layers>'
            % (FRAMES, attributes, eases and "<tweens>%s</tweens>" % eases, start, FRAMES, end))


def symbol(name, layers):
    return ('<DOMSymbolItem %s name="%s" symbolType="graphic"><timeline><DOMTimeline name="%s">%s</DOMTimeline></timeline>'
            '</DOMSymbolItem>' % (NS, name, name, layers))


def write(scene, **symbols):
    symbols["Box"] = ('<layers><DOMLayer name="L"><frames><DOMFrame index="0"><elements>%s</elements></DOMFrame></frames>'
                      '</DOMLayer></layers>' % SQUARE)
    with zipfile.ZipFile(file, "w") as z:
        z.writestr("DOMDocument.xml",
                   '<DOMDocument %s width="%d" height="%d" frameRate="24"><symbols>%s</symbols><timelines>'
                   '<DOMTimeline name="S">%s</DOMTimeline></timelines></DOMDocument>'
                   % (NS, W, H, "".join('<Include href="%s.xml"/>' % n for n in symbols), scene))
        for name, layers in symbols.items():
            z.writestr("LIBRARY/%s.xml" % name, symbol(name, layers))


def shown():
    """Each of the tween's frames: how far across the box is (pixels), its opacity and its turn (degrees)."""
    assert oanim.ops.wm.open_mainfile(filepath=str(file), confirmed="1") == {"FINISHED"}
    first = next(l for l in oanim.data.layers.all() if l.name == "Box" and l.parent.name == "Art")
    out = []
    for frame in range(1, FRAMES + 1):
        oanim.data.document.frame_current = frame
        out.append((first.location_x * H / 2 + W / 2, first.opacity, first.rotation))
    return out


def notes():
    return oanim.io_fla.convert(str(file), str(folder / "out.oanim"))["notes"]


def check(what, want, got, by=0.02):
    for i, (a, b) in enumerate(zip(want, got, strict=True)):
        assert abs(a - b) < by, (what, "frame %d" % (i + 1), "wanted %.4f, shows %.4f" % (a, b))


def times():
    return [i / FRAMES for i in range(FRAMES)]


def curve(points, t):
    """A custom ease at `t`: its cubic curves one after another."""
    for i in range(0, len(points) - 1, 3):
        p = points[i:i + 4]
        if t <= p[3][0]:
            at = lambda k, u: ((1 - u) ** 3 * p[0][k] + 3 * (1 - u) ** 2 * u * p[1][k] + 3 * (1 - u) * u * u * p[2][k] +
                               u ** 3 * p[3][k])
            lo, hi = 0.0, 1.0
            for _ in range(50):
                mid = (lo + hi) / 2
                lo, hi = (mid, hi) if at(0, mid) < t else (lo, mid)
            return at(1, lo)


def custom(points, target="all"):
    return '<CustomEase target="%s">%s</CustomEase>' % (target, "".join('<Point x="%g" y="%g"/>' % p for p in points))


# --- Eases: 100 slows into the end, -100 away from the start, t + e t (1 - t) between ---------------------------------
for strength in (None, 100, -100, 50, -37):
    write(tween("" if strength is None else 'acceleration="%d"' % strength, box(100), box(300)))
    e = (strength or 0) / 100
    check("ease %s" % strength, [100 + 200 * (t + e * t * (1 - t)) for t in times()], [f[0] for f in shown()])
    assert notes() == [], notes()

# --- Its own curve: one piece, and one with a point in the middle ------------------------------------------------------
ONE = [(0, 0), (0.6, 0.1), (0.7, 1.3), (1, 1)]
TWO = [(0, 0), (0.1, 0.4), (0.2, 0.7), (0.4, 0.7), (0.6, 0.7), (0.9, 0.2), (1, 1)]
for points in (ONE, TWO):
    write(tween('hasCustomEase="true"', box(100), box(300, 0.2), custom(points)))
    got = shown()
    check("custom ease", [100 + 200 * curve(points, t) for t in times()], [f[0] for f in got], 0.1)
    check("custom ease's fade", [min(1, 1 - 0.8 * curve(points, t)) for t in times()], [f[1] for f in got], 0.003)
    assert notes() == [], notes()

# One for each property.
write(tween('hasCustomEase="true" useSingleEaseCurve="false"', box(100), box(300, 0), custom(ONE, "position") +
            custom([(0, 0), (0.3, 0.3), (0.7, 0.7), (1, 1)], "color")))
got = shown()
check("position's own ease", [100 + 200 * curve(ONE, t) for t in times()], [f[0] for f in got], 0.1)
check("colour's own ease", [1 - t for t in times()], [f[1] for f in got], 0.003)

# One with no match (its handles reach past each other in time) is said, once.
write(tween('hasCustomEase="true"', box(100), box(300, 0),
            custom([(0, 0), (0.5, 0), (0, 0.5), (0.5, 0.5), (0.6, 0.6), (0.9, 0.9), (1, 1)])))
assert [n for n in notes() if "ease" in n and n.endswith("(1)")], notes()

# --- Fades -----------------------------------------------------------------------------------------------------------
write(tween("", box(100), box(300, 0)))
check("fade out", [1 - t for t in times()], [f[1] for f in shown()], 0.003)
write(tween('acceleration="100"', box(100, 0.25), box(300)))
check("eased fade in", [0.25 + 0.75 * (2 * t - t * t) for t in times()], [f[1] for f in shown()], 0.003)
write(tween("", box(100, 0.5), box(300, 0.5)))
check("no fade", [0.5] * FRAMES, [f[1] for f in shown()], 0.003)

# --- Turns: whole ones on top of the way round to the next keyframe's -------------------------------------------------
CW, CCW = 'motionTweenRotate="clockwise" motionTweenRotateTimes="%d"', 'motionTweenRotate="counter-clockwise" motionTweenRotateTimes="%d"'
for attributes, end, turn in (("", 90, 90), (CW % 1, None, 360), (CCW % 2, None, -720), (CW % 1, 90, 450), (CCW % 1, -90, -450),
                              ('motionTweenRotate="none"', 90, 90)):
    write(tween(attributes, box(100), box(300, 1, end)))
    check("turn %d" % turn, [-turn * t for t in times()], [f[2] for f in shown()])

# --- A symbol shown still in the middle of one -----------------------------------------------------------------------
write('<layers><DOMLayer name="Art"><frames><DOMFrame index="0"><elements>%s</elements></DOMFrame></frames></DOMLayer></layers>'
      % box(0, symbol="Moving", first=5),
      Moving=tween('acceleration="100" ' + CW % 1, box(100), box(300, 0)))
assert oanim.ops.wm.open_mainfile(filepath=str(file), confirmed="1") == {"FINISHED"}
moving = next(l for l in oanim.data.layers.all() if l.name == "Moving")
assert moving.type == "SWITCH" and moving.switch_active == "Frame 6", moving.switch_active
still = next(l for l in moving.children if l.name == moving.switch_active)
u = 2 * 0.25 - 0.25 ** 2
assert abs(still.location_x * H / 2 - (100 + 200 * u)) < 0.02, still.location_x * H / 2
assert abs(still.opacity - (1 - u)) < 0.003, still.opacity
assert abs((still.rotation + 360 * u + 180) % 360 - 180) < 0.02, still.rotation

# --- Everything noted as left out or changed has words to say so (what had none went unsaid) --------------------------
modules = pathlib.Path(oanim.__file__).parent
noted = {n for name in ("io_fla.py", "io_xfl.py")
         for n in re.findall(r"notes\.append\('([^'%]+)'\)", (modules / name).read_text(encoding="utf-8"))}
assert len(noted) > 10 and not noted - set(oanim.io_fla._SAYS), sorted(noted - set(oanim.io_fla._SAYS))
write('<layers><DOMLayer name="Art"><frames><DOMFrame index="0" duration="5" tweenType="motion object"><elements>'
      '%s</elements></DOMFrame></frames></DOMLayer></layers>' % box(100))
said = " ".join(notes())
assert "not classic ones" in said, said

print("test_xfl_tweens: PASS")
