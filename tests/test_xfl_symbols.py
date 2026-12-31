"""What moves in a .fla, as this app keeps it (scripts/modules/oanim/io_fla.py, io_xfl.py): a symbol that swaps drawings a
switch layer with all of them, keyed as the file plays them (Loop, Play Once, Single Frame, a movie clip to its stop());
one whose drawings move a keyed group; an instance over several keyframes one layer; scenes one after another; motion
guides followed; shape tweens, tints and motion tweens as keys; rectangle and oval primitives drawn.

Run with:  OpenAnimate --background --python tests/test_xfl_symbols.py
"""

import math
import pathlib
import tempfile
import zipfile

import oanim
import oanim.io_fla
from oanim import _oanim

W, H = 640, 480
NS = 'xmlns="http://ns.adobe.com/xfl/2008/"'
file = pathlib.Path(tempfile.mkdtemp(prefix="oanim_symbols_")) / "symbols.fla"
RED, GREEN, BLUE = "#FF0000", "#00FF00", "#0000FF"


def square(size=10, color=BLUE, x=0, y=0):
    a, b, c, d = (round(v * 20) for v in (x, y, x + size, y + size))
    return ('<DOMShape><fills><FillStyle index="1"><SolidColor color="%s"/></FillStyle></fills><edges><Edge fillStyle1="1" '
            'edges="!%d %d|%d %d|%d %d|%d %d|%d %d"/></edges></DOMShape>' % (color, a, b, c, b, c, d, a, d, a, b))


def instance(symbol, x=0, y=0, more='symbolType="graphic" loop="loop"', inside="", scale=1):
    return ('<DOMSymbolInstance libraryItemName="%s" %s><matrix><Matrix a="%g" d="%g" tx="%g" ty="%g"/></matrix>%s'
            '</DOMSymbolInstance>' % (symbol, more, scale, scale, x, y, inside))


def layer(name, *frames, more=""):
    """A layer of keyframes: (duration, what is on it, its attributes, what else it holds)."""
    out, at = "", 0
    for f in frames:
        length, elements, attributes, extra = (*f, "", "")[:4]
        out += '<DOMFrame index="%d" duration="%d" %s>%s<elements>%s</elements></DOMFrame>' % (at, length, attributes, extra, elements)
        at += length
    return '<DOMLayer name="%s" %s><frames>%s</frames></DOMLayer>' % (name, more, out)


def opened(scenes, **symbols):
    """Opens a document of `scenes` (each its layers, or one's) and gives its layers by name."""
    scenes = [scenes] if isinstance(scenes, str) else scenes
    with zipfile.ZipFile(file, "w") as z:
        z.writestr("DOMDocument.xml", '<DOMDocument %s width="%d" height="%d" frameRate="24"><symbols>%s</symbols><timelines>%s'
                   '</timelines></DOMDocument>' % (NS, W, H, "".join('<Include href="%s.xml"/>' % n for n in symbols), "".join(
                       '<DOMTimeline name="Scene %s"><layers>%s</layers></DOMTimeline>' % ("AB"[i], s) for i, s in enumerate(scenes))))
        for n, layers in symbols.items():
            z.writestr("LIBRARY/%s.xml" % n, '<DOMSymbolItem %s name="%s" symbolType="graphic"><timeline><DOMTimeline name="%s">'
                       '<layers>%s</layers></DOMTimeline></timeline></DOMSymbolItem>' % (NS, n, n, layers))
    assert oanim.ops.wm.open_mainfile(filepath=str(file), confirmed="1") == {"FINISHED"}
    return {l.name: l for l in oanim.data.layers.all()}


def notes():
    return oanim.io_fla.convert(str(file), str(file.with_name("out.oanim")))["notes"]


def at(frame):
    oanim.data.document.frame_current = frame


def picks(l, last):
    out = []
    for f in range(1, last + 1):
        at(f)
        out.append(l.switch_active)
    return out


def box_of(l, shape=0):
    """A shape's box as shown, in the stage's pixels."""
    pts = [l.to_document(p) for p in l.shape_outline(shape, 8)[0]]
    xs, ys = [p[0] * H / 2 + W / 2 for p in pts], [H / 2 - p[1] * H / 2 for p in pts]
    return [min(xs), min(ys), max(xs), max(ys)]


def near(a, b, by=0.05):
    return len(a) == len(b) and all(abs(x - y) <= by for x, y in zip(a, b))


def drawings(l):
    return [c for c in oanim.data.layers.all() if c.type == "VECTOR" and (c.id == l.id or under(c, l))]


def under(c, l):
    return c.parent is not None and (c.parent.id == l.id or under(c.parent, l))


# --- A symbol that swaps drawings: a switch with all of them, by their labels, keyed as each instance plays it --------
MOUTH = layer("L", (1, square(), 'name="Closed"'), (1, square(20), 'name="Open"'), (1, square(30)))
GRAPHIC = 'symbolType="graphic" loop="%s" firstFrame="%d"'
for how, first, want in (("loop", 0, "Closed Open Frame_3 Closed Open Frame_3 Closed"), ("loop", 1, "Open Frame_3 Closed Open Frame_3 Closed Open"),
                         ("play once", 1, "Open Frame_3 Frame_3 Frame_3 Frame_3 Frame_3 Frame_3"), ("single frame", 1, " ".join(["Open"] * 7))):
    got = opened(layer("Art", (7, instance("Mouth", 100, 100, GRAPHIC % (how, first)))), Mouth=MOUTH)["Mouth"]
    assert got.type == "SWITCH" and [c.name for c in got.children] == ["Closed", "Open", "Frame 3"], (how, got.type)
    assert picks(got, 7) == [w.replace("_", " ") for w in want.split()], (how, first, picks(got, 7))
assert notes() == [], notes()

# Its picks from keyframe to keyframe, and its places: one switch goes on through them all.
got = opened(layer("Art", *((2, instance("Mouth", 100 + 10 * i, 100, GRAPHIC % ("single frame", i % 3))) for i in range(4))), Mouth=MOUTH)
assert len([l for l in oanim.data.layers.all() if l.type == "SWITCH"]) == 1 and got["Mouth"].parent.name == "Art"
assert picks(got["Mouth"], 8) == ["Closed"] * 2 + ["Open"] * 2 + ["Frame 3"] * 2 + ["Closed"] * 2
for f, x in ((1, 100), (2, 100), (3, 110), (6, 120), (7, 130)):
    at(f)
    assert near([got["Mouth"].location_x * H / 2 + W / 2], [x]), (f, got["Mouth"].location_x)

# --- A symbol whose drawing moves: a group, its instance's places keyed, going round as it loops -----------------------
MOVES = layer("L", (4, instance("Dot", 0), 'tweenType="motion"'), (1, instance("Dot", 40)))
got = opened(layer("Art", (10, instance("Moves", 100, 100))), Moves=MOVES, Dot=layer("L", (1, square())))
assert got["Moves"].type == "GROUP" and not any(l.type == "SWITCH" for l in oanim.data.layers.all())
for f in range(1, 11):
    at(f)
    seen = box_of(drawings(got["Moves"])[0])
    assert near(seen[:2], [100 + 10 * ((f - 1) % 5), 100]), (f, seen)

# --- A movie clip plays on its own, to where its script stops it; one in a comment doesn't -----------------------------
CLIP = 'symbolType="movie clip"'
STOP = "<Actionscript><script><![CDATA[%s]]></script></Actionscript>"
for script, want in (("stop();", "1 2 2 2 2 2 2"), ("// stop();", "1 2 3 1 2 3 1"), ("other.stop();", "1 2 3 1 2 3 1")):
    got = opened(layer("Art", (7, instance("Clip", 100, 100, CLIP))),
                 Clip=layer("L", (1, square()), (1, square(20), "", STOP % script), (1, square(30))))["Clip"]
    assert picks(got, 7) == ["Frame " + w for w in want.split()], (script, picks(got, 7))

# --- Scenes play one after another ------------------------------------------------------------------------------------
got = opened([layer("Art", (3, square())), layer("Art", (4, square(20)))])
assert oanim.data.document.frame_end == 7, oanim.data.document.frame_end
for f in range(1, 8):
    at(f)
    assert (got["Scene A"].visible, got["Scene B"].visible) == (f < 4, f >= 4), f

# --- A classic tween along a motion guide: on the guide's line all the way, not straight across ------------------------
ARC = ('<DOMShape><strokes><StrokeStyle index="1"><SolidStroke weight="1"><fill><SolidColor color="#000000"/></fill></SolidStroke>'
       '</StrokeStyle></strokes><edges><Edge strokeStyle="1" edges="!2000 4000[4000 0 6000 4000"/></edges></DOMShape>')
got = opened(layer("Path", (11, ARC), more='layerType="guide"') +
             layer("Art", (10, instance("Dot", 100, 200), 'tweenType="motion"'), (1, instance("Dot", 300, 200)), more='parentLayerIndex="0"'),
             Dot=layer("L", (1, square())))
for f in range(1, 12):
    at(f)
    x, y = got["Dot"].location_x * H / 2 + W / 2, H / 2 - got["Dot"].location_y * H / 2
    u = (x - 100) / 200
    assert abs(y - (200 - 400 * u * (1 - u))) < 0.5, (f, x, y)
at(6)
assert near([H / 2 - got["Dot"].location_y * H / 2], [100], 0.5)

# --- A tint that comes along a tween: the fills' own colours, keyed ----------------------------------------------------
TINT = '<color><Color tintMultiplier="%g" tintColor="' + RED + '"/></color>'
got = opened(layer("Art", (10, instance("Dot", 100, 100, inside=TINT % 0), 'tweenType="motion"'), (1, instance("Dot", 200, 100, inside=TINT % 1))),
             Dot=layer("L", (1, square())))
dot = drawings(got["Dot"])[0]
for f, want in ((1, (0, 0, 1)), (6, (.5, 0, .5)), (11, (1, 0, 0))):
    at(f)
    assert near(dot.shape_style(0)["fill"][:3], want, 0.01), (f, dot.shape_style(0)["fill"])
assert notes() == [], notes()


# --- Held on its way there, a symbol has the colour it has by then, for a frame or for good ------------------------------
TINTS = layer("L", (10, instance("Dot", inside=TINT % 0), 'tweenType="motion"'), (1, instance("Dot", inside=TINT % 1)))


def fill_shown(l):
    """The fill of the one drawing of the symbol `l` that shows."""
    of = next(c for c in l.children if c.name == l.switch_active) if l.type == "SWITCH" else l
    return drawings(of)[0].shape_style(0)["fill"][:3]


for how, length in (("single frame", 4), ("loop", 1)):
    got = opened(layer("Art", (length, instance("Tints", 100, 100, GRAPHIC % (how, 5)))), Tints=TINTS, Dot=layer("L", (1, square())))
    for f in range(1, length + 1):
        at(f)
        assert near(fill_shown(got["Tints"]), (.5, 0, .5), 0.01), (how, f, fill_shown(got["Tints"]))
got = opened(layer("Art", (2, instance("Tints", 100, 100, GRAPHIC % ("single frame", 5), TINT % .5))), Tints=TINTS, Dot=layer("L", (1, square())))
assert near(fill_shown(got["Tints"]), (.75, 0, .25), 0.01), "under another tint"

# --- An eased tween goes straight from place to place, whatever comes before and after it ------------------------------
for ease in (50, -50, 0, 100):
    got = opened(layer("Art", *((12, instance("Dot", x, y), 'tweenType="motion" acceleration="%d"' % ease) for x, y in ((100, 100), (300, 200))),
                       (6, instance("Dot", 200, 400))), Dot=layer("L", (1, square())))["Dot"]
    for f in range(1, 27):
        at(f)
        (x0, y0), (x1, y1) = ((100, 100), (300, 200)) if f < 13 else ((300, 200), (200, 400))
        u = min((f - 1) % 12 / 12, 1) if f < 25 else 1
        u += ease / 100 * u * (1 - u)
        here = got.location_x * H / 2 + W / 2, H / 2 - got.location_y * H / 2
        assert near(here, (x0 + (x1 - x0) * u, y0 + (y1 - y0) * u)), (ease, f, here)

# --- The same symbol in two drawings of a head shows its own picture in each -------------------------------------------
got = opened(layer("Art", (8, instance("Head", 100, 100))), Mouth=MOUTH,
             Head=layer("L", *((4, square(90, RED) + instance("Mouth", 50 * i, 0, GRAPHIC % ("single frame", i))) for i in range(2))))
mouths = [l for l in oanim.data.layers.all() if l.type == "SWITCH" and l.name != "Head"]
assert got["Head"].type == "SWITCH" and len(mouths) == 2, mouths
for f in (1, 5, 8):
    at(f)
    assert sorted(l.switch_active for l in mouths) == ["Closed", "Open"], (f, [l.switch_active for l in mouths])

# --- A mask of several drawings masks with the one that shows; one that never changes is a hidden layer ----------------
got = opened(layer("Cut", (4, square(20)), (4, square(20, BLUE, 400)), more='layerType="mask"') +
             layer("Art", (8, square(600, RED)), more='parentLayerIndex="0"'))
for f in (1, 4, 5, 8):
    at(f)
    assert got["Cut"].opacity == 0 and [c.visible for c in got["Cut"].children].count(True) == 1, f
BLINK = layer("L", (4, square(20)), (4, square(20, BLUE, 400)))
MASKS = {"two drawings": ((4, square(20)), (4, square(20, BLUE, 400))), "a drawing, a symbol": ((4, square(20)), (4, instance("Dot", 400))),
         "a symbol moved": ((4, instance("Dot", 0)), (4, instance("Dot", 400))), "a symbol's two": ((8, instance("Blink", 0)),)}
for name, frames in MASKS.items():
    opened(layer("Cut", *frames, more='layerType="mask"') + layer("Art", (8, square(600, RED)), more='parentLayerIndex="0"'),
           Dot=layer("L", (1, square(20))), Blink=BLINK)
    for f in (1, 4, 5, 8):
        at(f)
        shown = _oanim.render_kept(W, H, H / 2, 0.0, 0.0, fresh=True, touch=True, final=True)
        if shown is None:
            break
        red = [bytes(shown[0][(10 * W + x) * 4:(10 * W + x) * 4 + 3]) == b"\xff\0\0" for x in (10, 200, 410)]
        assert red == [f < 5, False, f >= 5], (name, f, red)
got = opened(layer("Cut", (8, square(20)), more='layerType="mask"') + layer("Art", (8, square(600, RED)), more='parentLayerIndex="0"'))
assert not got["Cut"].visible and got["Cut"].opacity == 1, "still"

# --- A shape tween: points, handles, colours and line widths each go from the first shape's to the next one's ----------
def outline(points, color, width):
    """A closed shape of quadratic edges (control, anchor) from the last one's anchor, filled and lined."""
    x, y = points[-1][1]
    path = "!%d %d" % (x, y) + "".join("[%d %d %d %d" % (*c, *p) for c, p in points)
    return ('<DOMShape><fills><FillStyle index="1"><SolidColor color="%s"/></FillStyle></fills><strokes><StrokeStyle index="1"><SolidStroke '
            'weight="%g"><fill><SolidColor color="#000000"/></fill></SolidStroke></StrokeStyle></strokes><edges><Edge fillStyle1="1" '
            'strokeStyle="1" edges="%s"/></edges></DOMShape>' % (color, width, path))


def corners(x, y, size, bulge=0):
    """Four sides round a square, each bent out by `bulge`, in twips."""
    out = []
    places = [(x, y), (x + size, y), (x + size, y + size), (x, y + size)]
    for i, (a, b) in enumerate(zip(places, places[1:] + places[:1])):
        way = ((0, -1), (1, 0), (0, 1), (-1, 0))[i]
        out.append((((a[0] + b[0]) / 2 + way[0] * bulge, (a[1] + b[1]) / 2 + way[1] * bulge), b))
    return out


def morph(one, two, straight=False):
    curves = "".join('<MorphCurves controlPointA="%g, %g" anchorPointA="%g, %g" controlPointB="%g, %g" anchorPointB="%g, %g"%s/>'
                     % (*a, *b, *c, *d, ' isLine="true"' if straight else "") for (a, b), (c, d) in zip(one, two))
    start = 'startPointA="%g, %g" startPointB="%g, %g"' % (*one[-1][1], *two[-1][1])
    none, first = '%s1="-1" %s2="-1"', '%s1="0" %s2="0"'
    return "<MorphShape><morphSegments>" + "".join(
        "<MorphSegment %s %s %s>%s</MorphSegment>" % (start, fill % (("fillIndex",) * 2), line % (("strokeIndex",) * 2), curves)
        for fill, line in ((first, none), (none, first))) + "</morphSegments></MorphShape>"


ONE, TWO = corners(2000, 2000, 1000), corners(4000, 2000, 2000, 800)
for ease in (0, 100):
    got = opened(layer("Art", (10, outline(ONE, RED, 2), 'tweenType="shape" acceleration="%d"' % ease, morph(ONE, TWO)), (3, outline(TWO, BLUE, 6))))
    assert notes() == [], notes()
    art = drawings(got["Art"])
    for f in range(1, 14):
        at(f)
        u = min((f - 1) / 10, 1)
        u += ease / 100 * u * (1 - u)
        seen = [l for l in art if l.visible]
        assert len(seen) == 1, (f, [l.name for l in seen])
        size, out = 50 + 50 * u, 20 * u  # (a quadratic goes half as far out as its control)
        x, y = 100 + 100 * u, 100
        for shape in range(len(seen[0].shapes)):
            style = seen[0].shape_style(shape)
            got_box = box_of(seen[0], shape)
            assert near(got_box, [x - out, y - out, x + size + out, y + size + out], 0.35), (ease, f, shape, got_box)
            if style["has_fill"]:
                assert near(style["fill"][:3], (1 - u, 0, u), 0.01), (ease, f, style["fill"])
    # Its line's width: 2 pixels up to 6, as shares of the widest.
    first = next(l for l in art if len(l.shapes) == 2)
    lined = next(i for i in range(2) if first.shape_style(i)["has_outline"])
    for f, want in ((1, 2), (6, 4 if not ease else 5)):
        at(f)
        widths = [w[2] for w in first.shape_widths(lined)]
        assert near([min(widths) * 6, max(widths) * 6], [want, want]), (ease, f, widths[:4])


# --- A motion tween (each property its own keyframes) ------------------------------------------------------------------
def track(name, *keys):
    return '<Property id="%s" ignoreTimeMap="0">%s</Property>' % (name, "".join(
        '<Keyframe anchor="0,%g" next="0,%g" previous="0,%g" timevalue="%d"/>' % (v, v, v, f * 1000) for f, v in keys))


CORE = ('<motionObjectXML><AnimationCore TimeScale="24000" Version="1" duration="11000"><TimeMap strength="0" type="Quadratic"/>'
        '<PropertyContainer id="headContainer"><PropertyContainer id="Basic_Motion">%s</PropertyContainer></PropertyContainer>'
        '</AnimationCore></motionObjectXML>')
got = opened(layer("Art", (11, instance("Dot", 100, 100), 'tweenType="motion object"', CORE % (
    track("Motion_X", (0, 0), (5, 100), (10, 100)) + track("Motion_Y", (0, 0), (10, 50)) + track("Rotation_Z", (0, 0), (10, 90))))),
    Dot=layer("L", (1, square())))
assert notes() == [], notes()
for f in range(1, 12):
    at(f)
    j = f - 1
    x, y = got["Dot"].location_x * H / 2 + W / 2, H / 2 - got["Dot"].location_y * H / 2
    assert near([x, y, got["Dot"].rotation], [100 + min(j * 20, 100), 100 + 5 * j, -9 * j]), (f, x, y, got["Dot"].rotation)
assert len(got["Dot"].keyframes("position")) <= 4, got["Dot"].keyframes("position")

# --- Rectangle and oval primitives -------------------------------------------------------------------------------------
PAINT = '<fill><SolidColor color="#00FF00"/></fill>'
for tag, numbers, area in (
        ("Rectangle", "", 100 * 60), ("Rectangle", 'topLeftRadius="20" lockFlag="true"', 100 * 60 - (4 - math.pi) * 400),
        ("Rectangle", 'bottomRightRadius="-20"', 100 * 60 - math.pi * 100), ("Oval", "", math.pi * 50 * 30),
        ("Oval", 'startAngle="0" endAngle="90"', math.pi * 50 * 30 / 4), ("Oval", 'innerRadius="50"', math.pi * 50 * 30 * .75)):
    got = opened(layer("Art", (1, '<DOM%sObject x="200" y="100" objectWidth="100" objectHeight="60" %s>%s</DOM%sObject>' % (tag, numbers, PAINT, tag))))
    assert notes() == [], notes()
    l = drawings(got["Art"])[0]
    pts = [l.to_document(p) for p in l.shape_outline(0, 16)[0]]
    if "innerRadius" not in numbers:
        size = abs(sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(pts, pts[1:] + pts[:1]))) / 2 * (H / 2) ** 2
        assert abs(size - area) < area * 0.004, (tag, numbers, size, area)
    if "Angle" not in numbers:
        assert near(box_of(l), [200, 100, 300, 160], 0.1), (tag, numbers, box_of(l))

# --- A drawing of thousands of edges, shown twice: a layer of its own wherever it is, what is round it in its place -----
steps = "".join("|%d %d" % (20 * (n + 1) // 2 * 2, 0 if n % 2 else 200) for n in range(2400))
BIG = ('<DOMShape><fills><FillStyle index="1"><SolidColor color="#FF0000"/></FillStyle></fills><edges><Edge fillStyle1="1" '
       'edges="!0 0%s|48000 4000|0 4000|0 0"/></edges></DOMShape>' % steps)
got = opened(layer("Art", (1, instance("Big", 20, 30) + instance("Big", 20, 250))),
             Big=layer("L", (1, square(10, GREEN) + BIG + square(10, BLUE))))
assert notes() == [], notes()
shown = [l for l in oanim.data.layers.all() if l.type == "VECTOR"]
assert len(shown) == 6 and len({l.id for l in shown}) == 6, [l.name for l in shown]
fills = [[round(v) for v in l.shape_style(0)["fill"][:3]] for l in shown]
assert fills == [[0, 0, 1], [1, 0, 0], [0, 1, 0]] * 2, fills
tops = sorted(box_of(l)[1] for l in shown if len(l.shape_outline(0, 1)[0]) > 2000)
assert near(tops, [30, 250]), tops
oanim.ops.wm.save_as_mainfile(filepath=str(file.with_suffix(".oanim")))

# --- A picture traced to shapes: one shape a color (near ones as one), what is finer than a pixel gone, no gap between ----
def traced(border, reds=70):
    fills = "".join('<FillStyle index="%d"><SolidColor color="%s"/></FillStyle>' % f for f in (
        (1, RED), (2, BLUE), (3, "#FA0404"), (4, GREEN), *((5 + n, "#FF%02X%02X" % (n % 16, n // 16)) for n in range(reds))))
    side = "".join("|%d %d" % p for p in border[1:])
    end = border[-1][1]
    runs = (('fillStyle1="1" fillStyle0="2"', "!%d %d" % border[0] + side),
            ('fillStyle0="1"', "!1000 0|0 0|0 %d|1000 %d" % (end, end)), ('fillStyle1="2"', "!1000 0|2000 0|2000 %d|1000 %d" % (end, end)),
            ('fillStyle1="3"', "!3000 0|3400 0|3400 400|3000 400|3000 0"), ('fillStyle0="1" fillStyle1="4"', "!100 100|104 100|104 104|100 104|100 100"),
            *(('fillStyle1="%d"' % (5 + n), "!{0} 0|{1} 0|{1} 400|{0} 400|{0} 0".format(4000 + 500 * n, 4400 + 500 * n)) for n in range(reds)))
    return '<DOMShape><fills>%s</fills><edges>%s</edges></DOMShape>' % (fills, "".join('<Edge %s edges="%s"/>' % r for r in runs))


got = opened(layer("Art", (1, traced([(1000 + 3 * (n % 2), n) for n in range(2400)] + [(1000, 2400)]))))
assert len(notes()) == 1 and "traced" in notes()[0], notes()
l = drawings(got["Art"])[0]
assert [[round(v) for v in l.shape_style(i)["fill"][:3]] for i in range(len(l.shapes))] == [[1, 0, 0], [0, 0, 1]], len(l.shapes)
assert near(box_of(l, 0), [0, 0, 50, 120], 0.5) and len(l.shape_runs(0)) == 72 and near(box_of(l, 1), [50, 0, 100, 120], 0.5), (box_of(l, 0), box_of(l, 1))
red, blue = ({(round(x, 5), round(y, 5)) for x, y in l.shape_outline(i, 1)[0]} for i in (0, 1))
assert len(red | blue) < 60 and len(red & blue) >= 2, (len(red), len(blue), len(red & blue))
# (As many short edges in a few colors is a detailed drawing: every shape is kept, the speck too.)
got = opened(layer("Art", (1, traced([(1000 + 3 * (n % 2), n) for n in range(2400)] + [(1000, 2400)], 0))))
assert notes() == [] and len(drawings(got["Art"])[0].shapes) == 4, (notes(), len(drawings(got["Art"])[0].shapes))
# (As many edges, but none of them short, is one too.)
opened(layer("Art", (1, traced([(1000 + 40 * (n % 2), 30 * n) for n in range(2400)] + [(1000, 72000)]))))
assert notes() == [], notes()

# --- Line ends this app doesn't have are said, where they would show --------------------------------------------------
for weight, caps, said in ((12, 'caps="square"', 1), (12, "", 0), (1, 'caps="square"', 0), (12, 'joints="miter"', 1)):
    opened(layer("Art", (1, '<DOMShape><strokes><StrokeStyle index="1"><SolidStroke weight="%d" %s><fill><SolidColor/></fill>'
                 '</SolidStroke></StrokeStyle></strokes><edges><Edge strokeStyle="1" edges="!0 0|2000 0"/></edges></DOMShape>' % (weight, caps))))
    assert len(notes()) == said and all("line ends" in n for n in notes()), (weight, caps, notes())

print("test_xfl_symbols: PASS")
