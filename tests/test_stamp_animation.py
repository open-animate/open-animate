"""Stamps When Animated (BrushSettings' anim_* and boil_*, gpu/raster_traced.cc's stamps_shown): how a Traced vector
line's stamps follow it as it is animated, the whole line one way (its Method, saved as animMiddle): Carried (laid on
the setup line and carried with its points), Fade In (carried, and new stamps fading in as they slide out where a
stretch opens a gap, the extras going where it squashes; once Fill In), Along the Stroke (laid again along
the line shown, From its Start, End or Middle) or Draw Into Gaps (carried, each gap drawn into again at the drawn
spacing from the end of it that moved further). Follow Points spreads carried stamps between stuck to the points and
even along the line. A new stamp, Along's or Draw Into Gaps', pops or fades in (New Stamps). Boil re-rolls the stamps
every N frames, on keys or while the line moves (anim/animation.cc's brush_boil_step).

Run with:  OpenAnimate --background --python tests/test_stamp_animation.py
"""

import array
import json
import math
import os
import subprocess
import sys
import tempfile
import zipfile

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


# The defaults: Filled In, stuck, popping; no Boil.
ANIM_DEFAULTS = {"animMiddle": 1, "animFollow": 1.0, "animFrom": 0, "animEnds": 0, "boilMode": 0, "boilEvery": 2, "boilVariants": 0, "boilAmount": 1.0,
                 "boilShift": 0.15, "boilSeed": 0}


def fresh(**extra):
    """A new document and vector layer, the Draw tool's brush plain (no tapers, jitter or smoothing) and wide-spaced
    so each stamp is easy to tell apart, then `extra`."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ps = 2.0 / doc.height
    assert ops.layer.new() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=10.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0), weld=False, trim=False, fill=False)
    base = {"dynamics": "{}", "spacing": 0.5, "falloff": 0, "antiAliasPx": 2.5, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
            "stabilizeWindow": 0, "stabilizeSettle": 0, "stabilizeBySpeed": 0, "sharpenCorners": 0,
            "postCorrection": 0, "scattering": 0, "align": 0, "ribbon": 0,
            # Every sample keeps its point, so the checks can move a few of them.
            "continuousSpray": 1}
    base.update(ANIM_DEFAULTS)
    base.update(extra)
    for k, v in base.items():
        tool(k, v)
    return doc, oanim.data.layers.active, ps


def draw(points, ps):
    oanim.data.document.frame_current = 0
    rows = ";".join("%r,%r,1.0,%r,0.0,0.0" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}


def dabs(layer, frame=None):
    if frame is not None:
        oanim.data.document.frame_current = frame
    return [tuple(d) for d in _oanim.traced_line_stamps(layer.id, 0)["dabs"]]


STRAIGHT = [(-200.0 + 8.0 * i, 0.0) for i in range(51)]


def keyed_move(doc, layer, pick, offset, frame=10):
    """Moves the points `pick` (indices) by `offset` on `frame`, auto-key on: a key there, the setup kept."""
    doc.auto_key = True
    doc.frame_current = frame
    ops.mesh.select_none()
    layer.select_points(pick)
    assert layer.move_points(offset)
    here = doc.frame_current
    doc.frame_current = here + 1
    doc.frame_current = here
    doc.auto_key = False


def end_points(layer, past_px, ps):
    return [i for i, p in enumerate(layer.points) if p[0] > past_px * ps]


def xs(ds):
    return sorted(d[0] for d in ds)


def gaps(ds):
    x = xs(ds)
    return [b - a for a, b in zip(x, x[1:])]


def grown(**extra):
    """A straight line whose last points move 100 px further on frame 10: its last pieces stretch."""
    doc, layer, ps = fresh(**extra)
    draw(STRAIGHT, ps)
    keyed_move(doc, layer, end_points(layer, 150.0, ps), (100.0 * ps, 0.0))
    return doc, layer, ps


# --- The defaults, on a line drawn with a brush as it comes -----------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
assert ops.layer.new() == {"FINISHED"}
ops.draw.preset_load(name="Ink")
draw(STRAIGHT, 2.0 / oanim.data.document.height)
brush = oanim.data.layers.active.shape_brush(0)
for k, v in ANIM_DEFAULTS.items():
    assert abs(brush[k] - v) < 1e-6, (k, brush[k], v)

# --- Along the Stroke, From the Start: laid again along the line shown ---------------------------------------------------
doc, layer, ps = fresh(animMiddle=3)
draw(STRAIGHT, ps)
setup = dabs(layer, 0)
keyed_move(doc, layer, end_points(layer, 150.0, ps), (100.0 * ps, 0.0))
along = dabs(layer, 10)
assert len(along) > len(setup) + 5, ("the grown line has more stamps", len(setup), len(along))
# The start keeps its stamps; the gaps stay the brush's spacing (none opens).
assert all(abs(a - s) < 1e-5 for a, s in zip(xs(along)[:20], xs(setup)[:20])), "the start's stamps stay"
assert max(gaps(along)) < 1.3 * max(gaps(setup)), ("no gap opens", max(gaps(setup)) / ps, max(gaps(along)) / ps)
# Back on the setup frame, the same stamps as before.
assert dabs(layer, 0) == setup

# --- The new stamps in a line's gaps go by the brush alone, not by what happens to be in memory by then: the same in a
# run where memory let go of is written over at once (Linux; elsewhere both runs are alike) ------------------------------
CURVE = [[0, 0, 0, 0, 0.3, 0.6, True], [0.5, 0.2, -0.1, 0, 0.1, 0, True], [1, 1, -0.3, 0, 0, 0, True]]
CURVED = json.dumps({name: {part: {"min": least, "curve": CURVE} for part, least in (("distance", 0.1), ("pressure", 0.2), ("random", 0.3))}
                     for name in ("size", "opacity", "particleSize", "scatter", "count")})


def filled():
    """The stamps of a spray with new ones in its gaps, faded in and drawn into them, as text."""
    out = []
    for method in (1, 4):
        doc, layer, ps = grown(animMiddle=method, scattering=1, scatterMode=1, scatter=1.0, count=6, particleSize=0.4,
                               dynamics=CURVED)
        assert len(dabs(layer, 10)) > len(dabs(layer, 0)), ("new stamps in the gap", method)
        out.append([[round(v, 5) for v in d] for d in dabs(layer, 10)])
    return json.dumps(out)


if os.environ.get("STAMPS_SAID"):
    with open(os.environ["STAMPS_SAID"], "w") as f:
        f.write(filled())
    raise SystemExit(0)
with tempfile.TemporaryDirectory() as folder:
    said = os.path.join(folder, "stamps.json")
    ran = subprocess.run([sys.executable, "--background", "--python", os.path.abspath(__file__)], capture_output=True, text=True,
                         env={**os.environ, "STAMPS_SAID": said, "MALLOC_PERTURB_": "165"})
    assert os.path.exists(said), (ran.stdout + ran.stderr)[-600:]
    with open(said) as f:
        assert f.read() == filled(), "the new stamps follow what is in memory"
ops.draw.preset_reset(name="Ink")

# --- Carried: the same stamps carried with the points, a gap where it stretches ----------------------------------------
doc, layer, ps = grown(animMiddle=0)
setup = dabs(layer, 0)
carried = dabs(layer, 10)
assert len(carried) == len(setup), (len(carried), len(setup))
assert max(gaps(carried)) > 5.0 * max(gaps(setup)), "a stretch leaves a gap"
assert all(abs(a - s) < 1e-5 for a, s in zip(xs(carried)[:20], xs(setup)[:20])), "the start's stamps stay"

# --- Follow Points 0: carried stamps spread evenly along the line shown --------------------------------------------------
doc, layer, ps = grown(animMiddle=0, animFollow=0.0)
even = dabs(layer, 10)
assert len(even) == len(setup)
g = gaps(even)
assert max(g) < 1.25 * min(g), ("spread evenly", min(g) / ps, max(g) / ps)
doc, layer, ps = grown(animMiddle=0, animFollow=0.5)
half = gaps(dabs(layer, 10))
assert max(g) < max(half) < max(gaps(carried)), "halfway between stuck and even"

# --- From End: the end keeps its stamps (moved with it), the start lays them again -----------------------------------
doc, layer, ps = grown(animMiddle=3, animFrom=1)
setup = dabs(layer, 0)
from_end = dabs(layer, 10)
assert len(from_end) > len(setup) + 5
for a, s in zip(xs(from_end)[-8:], xs(setup)[-8:]):
    assert abs(a - (s + 100.0 * ps)) < 1e-4, ("the end's stamps move with it", (a - s) / ps)
assert max(gaps(from_end)) < 1.3 * max(gaps(setup))
# Laid from the end backwards, the line keeps its own tapers (a start taper at its start) and its stamps their order.
doc, layer, ps = grown(animMiddle=3, animFrom=1, dynamics=json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}}),
                       taperKind=1, taperStartLength=60 / 540.0, taperEndOn=False)
tapered = dabs(layer, 10)
# (Each stamp's own half size, d[6]: its square is grown by its anti-aliased edge's outer half.)
assert tapered[0][6] < 0.4 * tapered[-1][6] and abs(tapered[-1][6] - 5.0) < 1e-4, ("the start tapered",
                                                                                  tapered[0][6], tapered[-1][6])
assert [d[0] for d in tapered] == xs(tapered), "the stamps in the line's order"
# From Middle: laid out both ways from the middle, evenly.
doc, layer, ps = grown(animMiddle=3, animFrom=2)
middle = dabs(layer, 10)
assert len(middle) > len(dabs(layer, 0)) + 5 and max(gaps(middle)) < 1.3 * max(gaps(setup))

# --- Fade In: new stamps fade in where a stretch opens a gap; Draw Into Gaps with Pop, whole or not at all ------------
def share(d):
    """How strongly a stamp shows: its cap times its amount (a fade is in its amount, see below)."""
    return d[4] * d[5]


FULL = max(share(d) for d in setup)


def partial(ds):
    return [d for d in ds if 0.0 < share(d) < 0.97 * FULL]


for kind, fades in ((1, True), (4, False)):
    doc, layer, ps = grown(animMiddle=kind, animEnds=0)
    base = len(dabs(layer, 0))
    filled = dabs(layer, 10)
    assert len(filled) > base + 5 and max(gaps(filled)) < 2.2 * max(gaps(setup)), (kind, len(filled), base)
    faded = [partial(dabs(layer, f)) for f in range(1, 10)]
    if not fades:
        assert not any(faded), ("Pop: no stamp part way", [len(f) for f in faded])
        counts = [len(dabs(layer, f)) for f in range(0, 11)]
        assert counts == sorted(counts), ("stamps only come as it stretches", counts)

# Squashed: the extras go (the line's first and last kept).
doc, layer, ps = fresh(animMiddle=1)
draw(STRAIGHT, ps)
pick = end_points(layer, 150.0, ps)
keyed_move(doc, layer, pick, (-8.0 * ps, 0.0))
squashed = dabs(layer, 10)
doc, layer2, ps = fresh(animMiddle=0)
draw(STRAIGHT, ps)
keyed_move(doc, layer2, end_points(layer2, 150.0, ps), (-8.0 * ps, 0.0))
assert len(squashed) < len(dabs(layer2, 10)), "a squash thins the stamps"
assert abs(xs(squashed)[0] - xs(dabs(layer2, 10))[0]) < 1e-5 and abs(xs(squashed)[-1] - xs(dabs(layer2, 10))[-1]) < 1e-5
# Draw Into Gaps with Pop thins it too, each stamp whole or gone (Fade In's fade part way on the way).
doc, layer, ps = fresh(animMiddle=4, animEnds=0)
draw(STRAIGHT, ps)
keyed_move(doc, layer, end_points(layer, 150.0, ps), (-8.0 * ps, 0.0))
assert len(dabs(layer, 10)) < len(dabs(layer, 0)), "Pop: a squash thins the stamps"
assert not any(partial(dabs(layer, f)) for f in range(0, 11)), "Pop: a squash leaves no stamp part way"

# --- Fade In slides new stamps out from under a neighbour: on any pose held, a stamp is faint only lying on another -----
# A new stamp fading in mid-gap stayed faint on a pose held between one and a half and twice the stretch: every other
# stamp at 9-75% on a stretched hand, each a pale bite in a rough brush's line (a comb). Now it slides out
# whole from under the neighbour it copies as the gap opens, reaching the middle at twice, its halves the same.
def faint_alone(ds, near):
    """The stamps under full strength with no other stamp within `near` (one fading on top of another can't show)."""
    out = []
    for i, d in enumerate(ds):
        if share(d) < 0.97 * FULL:
            others = [math.hypot(d[0] - e[0], d[1] - e[1]) for j, e in enumerate(ds) if j != i]
            if min(others) > near:
                out.append((round(d[0] / ps, 1), round(share(d) / FULL, 2)))
    return out


def scaled(factor, frame=20):
    """The straight line drawn, every point but the first moved out from its start by `factor` on `frame`."""
    doc, layer, ps = fresh(animMiddle=1)
    draw(STRAIGHT, ps)
    x0 = layer.points[0][0]
    doc.auto_key = True
    doc.frame_current = frame
    for i, p in enumerate(list(layer.points)):
        if i:
            layer.set_point(i, (x0 + (p[0] - x0) * factor, p[1]))
    doc.frame_current = frame + 1
    doc.frame_current = frame
    doc.auto_key = False
    return doc, layer, ps


SPACING = 0.5 * 10.0  # the laid spacing in pixels (spacing 0.5 of a 10 px line)
doc, layer, ps = scaled(4.0)
assert not partial(dabs(layer, 0)), "nothing slides out on the setup frame (a gap a hair over in floats)"
for frame in range(0, 21):
    shown = dabs(layer, frame)
    lonely = faint_alone(shown, 0.3 * SPACING * ps)
    assert not lonely, ("stretched: faint stamps on their own", frame, lonely[:6])
    assert max(gaps(shown)) < 1.35 * SPACING * ps, ("stretched: a gap opened", frame, max(gaps(shown)) / ps)
counts = [len(dabs(layer, f)) for f in range(0, 21)]
assert counts == sorted(counts) and counts[-1] > 3 * counts[0], ("stamps only come as it stretches", counts)

doc, layer, ps = scaled(0.45)
for frame in range(0, 21):
    shown = dabs(layer, frame)
    here = 1.0 + (0.45 - 1.0) * frame / 20.0  # keyed Linear: the squash on this frame
    lonely = faint_alone(shown, 0.3 * SPACING * ps * here)
    assert not lonely, ("squashed: faint stamps on their own", frame, lonely[:6])
assert len(dabs(layer, 20)) < 0.75 * len(dabs(layer, 0)), "a squash thins the stamps"

# --- A line's end pulled out where it has no stamp of its own (a pen lifted a moment after its last sample): the line goes on
# to it, as it does on the setup frame; Carried leaves it ---------------------------------------
for method in (1, 3, 0):
    for pop in (0, 1):
        doc, layer, ps = fresh(animMiddle=method, animEnds=pop)
        draw(STRAIGHT + [(200.3, 0.0)], ps)
        on = layer.curve_points(0)
        plain = dabs(layer, 5)
        reach = max(d[0] for d in plain) / ps
        keyed_move(doc, layer, [on[-1]], (80.0 * ps, 0.0))
        out = [d for d in dabs(layer, 10) if d[0] / ps > reach + 1.0]
        assert len(dabs(layer, 0)) == len(plain), "the setup frame as drawn"
        if method == 0:
            assert not out, out
            continue
        far = sorted(d[0] / ps for d in out)
        assert far and far[-1] > reach + 75.0, (method, pop, reach, far[-3:])
        apart = [b - a for a, b in zip([reach] + far, far)]
        assert max(apart) < 5.5, (method, pop, apart)

# --- So does its start, whose first stamp waits for the line to have a direction where the tip turns with it (Align). A Round tip
# whose brush was Stretched once is stamped as any other -------------------------------------------
for brush in ({"align": 1}, {"ribbon": 1}):
    for method in (1, 3):
        for end in (0, -1):
            doc, layer, ps = fresh(animMiddle=method, animEnds=1, **brush)
            draw(STRAIGHT + [(200.3, 0.0)], ps)
            on = layer.curve_points(0)
            plain = [d[0] / ps for d in dabs(layer, 5)]
            keyed_move(doc, layer, [on[end]], ((80.0 if end else -80.0) * ps, 0.0))
            seen = sorted(d[0] / ps for d in dabs(layer, 10))
            apart = [b - a for a, b in zip(seen, seen[1:])]
            assert max(seen[-1] - max(plain), min(plain) - seen[0]) > 75.0, (brush, method, end, seen[0], seen[-1])
            assert max(apart) < 7.0, (brush, method, end, max(apart))
            assert [d[0] / ps for d in dabs(layer, 5)] != seen and len(dabs(layer, 0)) == len(plain), "the setup as drawn"

# --- A stamp fades by its strength, never its cap: a faint one on a full one leaves the line as it is ------------------
# Its cap lowered, the GPU's blend alone (Solid shading, SceneRenderer::set_glaze_plain) took the line under a stamp
# fading in down to that cap: a pale blotch each where Fade In slid a stamp out from under its neighbour (only in
# Solid). Each stamp keeps its cap; its amount fades it, the same on its own on the paper.
CAP = max(d[4] for d in setup)
for kind in (1, 4):
    doc, layer, ps = scaled(4.0) if kind == 1 else grown(animMiddle=kind, animEnds=1)
    for frame in range(0, 21, 2):
        shown = dabs(layer, frame)
        assert all(abs(d[4] - CAP) < 1e-6 for d in shown), ("a fading stamp's cap lowered", kind, frame,
                                                            sorted(d[4] / CAP for d in shown)[:4])
doc, layer, ps = scaled(4.0)
assert any(partial(dabs(layer, f)) for f in range(1, 20)), "stamps still fade in, by their amount"
doc, layer, ps = scaled(0.45)
assert any(partial(dabs(layer, f)) for f in range(1, 20)), "and out"

# --- An added stamp has a look of its own, as the brush makes one: not a twin of the neighbour it slides out from ------
# It was a copy of that stamp, its turn, picture and colour the same: with a full turn of rotation jitter and random
# pictures (a brush turning each stamp at random) each new stamp showed as a twin beside it. Now made again from the brush with random
# numbers by its own id: the same on every frame it shows.
doc, layer, ps = fresh(animMiddle=1, jitter=2.0 * math.pi)
draw(STRAIGHT, ps)
laid = dabs(layer, 0)
laid_turns = [d[8] for d in laid]
x0 = layer.points[0][0]
doc.auto_key = True
doc.frame_current = 20
for i, p in enumerate(list(layer.points)):
    if i:
        layer.set_point(i, (x0 + (p[0] - x0) * 4.0, p[1]))
doc.frame_current = 21
doc.auto_key = False
stretched = dabs(layer, 20)
added = [d for d in stretched if min(abs(math.remainder(d[8] - t, 2.0 * math.pi)) for t in laid_turns) > 1e-4]
assert len(stretched) > 3 * len(laid), (len(stretched), len(laid))
assert len(added) > 0.9 * (len(stretched) - len(laid)), ("added stamps turned as their neighbours",
                                                         len(added), len(stretched) - len(laid))
# Spread over the whole turn, as the brush's own.
spread = sorted(math.remainder(d[8], 2.0 * math.pi) for d in added)
assert spread[len(spread) // 10] < -2.0 and spread[-len(spread) // 10] > 2.0, spread[::20]
# The same each time the frame is shown, whichever frame was shown before.
again = dabs(layer, 13)
dabs(layer, 20)
assert dabs(layer, 13) == again
assert dabs(layer, 20) == stretched

# Scattered and sprayed brushes: a place Fade In adds is laid again whole, its stamps each where the brush puts them,
# with their own turns (a copy of the place beside it, the same few stamps in the same spots, repeated along the line).
for kind, extra in (("scattered", {"scattering": 1, "scatterMode": 0, "scatter": 1.0, "scatterBoth": 1, "count": 3}),
                    ("sprayed", {"scattering": 1, "scatterMode": 1, "count": 6})):
    doc, layer, ps = fresh(animMiddle=1, jitter=2.0 * math.pi, **extra)
    draw(STRAIGHT, ps)
    laid = dabs(layer, 0)
    x0 = layer.points[0][0]
    doc.auto_key = True
    doc.frame_current = 20
    for i, p in enumerate(list(layer.points)):
        if i:
            layer.set_point(i, (x0 + (p[0] - x0) * 4.0, p[1]))
    doc.frame_current = 21
    doc.auto_key = False
    stretched = dabs(layer, 20)
    assert len(stretched) > 3 * len(laid), (kind, len(stretched), len(laid))
    # A stamp copied from a laid one has its turn and its place across the line (the line is straight and stays so).
    looks = {(round(d[8], 4), round(d[1] / ps, 3)) for d in laid}
    twins = [d for d in stretched if (round(d[8], 4), round(d[1] / ps, 3)) in looks]
    assert len(twins) < len(laid) + 0.1 * (len(stretched) - len(laid)), (kind, "added places copied",
                                                                         len(twins), len(laid), len(stretched))
    assert dabs(layer, 20) == stretched and dabs(layer, 13) == dabs(layer, 13), kind

# --- Closed shapes: Fade In by default; Along the Stroke round from the first point, its newest stamp Pop or Fade In -----
RING = [(60.0 * math.cos(2.0 * math.pi * i / 40), 60.0 * math.sin(2.0 * math.pi * i / 40)) for i in range(41)]


def ring(**extra):
    doc, layer, ps = fresh(**extra)
    wm.set_draw(fill=True)
    draw(RING, ps)
    assert wm.draw_last()["closed"]
    # Bigger on frame 10: every point out from the middle by 40%.
    doc.auto_key = True
    doc.frame_current = 10
    for i, p in enumerate(list(layer.points)):
        layer.set_point(i, (p[0] * 1.4, p[1] * 1.4))
    doc.frame_current = 11
    doc.frame_current = 10
    doc.auto_key = False
    return doc, layer, ps


doc, layer, ps = ring()
assert len(dabs(layer, 10)) > len(dabs(layer, 0)) + 5, "Fade In by default"
for ends in (0, 1):
    doc, layer, ps = ring(animMiddle=3, animEnds=ends)
    shown = dabs(layer, 10)
    assert len(shown) > len(dabs(layer, 0)) + 5
    spacing = 0.5 * 10.0 * ps * 1.0
    # Its first stamp and its last, nearest the place it closes.
    first, last = shown[0], shown[-1]
    seam = math.hypot(first[0] - last[0], first[1] - last[1])
    if ends == 0:
        assert seam > 0.45 * spacing, ("Pop: none crowds the first", seam / ps)
        assert all(share(d) > 0.97 * FULL for d in shown), "Pop: every stamp whole"

# --- The seam of a closed shape laid once (Carried, Fade In): no stamp crowds the first --------------------------------
# Laid round to where it started, the last stamp fell 0.8 px from the first (5 px apart elsewhere), one dark spot.
for closed in (0, 1):
    doc, layer, ps = ring(animMiddle=closed)
    spacing = 0.5 * 10.0 * ps
    for frame in (0, 10):
        shown = dabs(layer, frame)
        first, last = shown[0], shown[-1]
        seam = math.hypot(first[0] - last[0], first[1] - last[1])
        # Stretched, Fade In slides a stamp out from under the first as from under every place, as it should.
        if frame == 0 or closed != 1:
            assert seam > 0.45 * spacing, ("the seam crowded", closed, frame, seam / ps)
        else:
            # Sliding out from under the first, not lying on it (the place left out at the seam filled from).
            assert seam > 0.15 * spacing, ("the seam crowded", closed, frame, seam / ps)
        assert seam < 2.2 * spacing, ("the seam left open", closed, frame, seam / ps)

def close_to(a, b, px):
    return len(a) == len(b) and all(max(abs(p - q) for p, q in zip(x, y)) <= px * ps for x, y in zip(a, b))


# --- Draw Into Gaps: a gap is drawn into from its end that moved further; drawn and new stamps alike stay put -------
GAP_STEP = 5.0  # the laid spacing in pixels


def keyed(ds):
    """Each stamp by where it is (pixels) and its look (its turn), to find the same stamp on another frame."""
    return {(round(d[0] / ps, 2), round(d[8], 4)) for d in ds}


def drawn_into(shown, carried, laid):
    """The new stamps of `shown` (not in `carried`, the drawn ones as Carried shows them; `laid`, as drawn), each by
    the drawn stamp before it (its number along the line), how many steps it is from whichever end of its gap moved
    further from where it was drawn (the one it is drawn into from), and its look."""
    cx, lx = xs(carried), xs(laid)
    old = keyed(carried)
    out = []
    for d in shown:
        if (round(d[0] / ps, 2), round(d[8], 4)) in old:
            continue
        j = max(i for i, x in enumerate(cx) if x < d[0])
        on = j + 1 if cx[j + 1] - lx[j + 1] > cx[j] - lx[j] + 0.05 * GAP_STEP * ps else j
        out.append((j, abs(d[0] - cx[on]) / (GAP_STEP * ps), round(d[8], 4), share(d)))
    return out


# The same line Carried, each frame (a new document replaces the one before, so read first).
doc, layer, ps = grown(animMiddle=0, jitter=2.0 * math.pi)
CARRIED = [dabs(layer, f) for f in range(0, 11)]
for ends in (0, 1):
    doc, layer, ps = grown(animMiddle=4, animEnds=ends, jitter=2.0 * math.pi)
    drawn = dabs(layer, 0)
    assert close_to(drawn, CARRIED[0], 1e-4), "Draw Into Gaps: at rest as drawn"
    was = set()
    for frame in range(1, 11):
        shown = dabs(layer, frame)
        carried = CARRIED[frame]
        lost = sorted(keyed(carried) - keyed(shown))
        assert not lost, ("Draw Into Gaps: every drawn stamp where its points take it, its look kept", ends, frame,
                          lost[:4])
        new = drawn_into(shown, carried, CARRIED[0])
        for j, steps, turn, strength in new:
            assert abs(steps - round(steps)) < 1e-3 and steps > 0.99, ("a new stamp whole steps from the end of its "
                                                                      "gap that moved further", ends, frame, steps)
        g = gaps(shown)
        assert min(g) > 0.499 * GAP_STEP * ps, ("no new stamp crowds the next drawn one", ends, frame, min(g) / ps)
        if ends == 0:
            assert max(g) < 1.501 * GAP_STEP * ps, ("Pop: no gap past a step and a half", frame, max(g) / ps)
            assert not partial(shown), ("Pop: every stamp whole", frame)
        else:
            whole = [d for d in shown if share(d) > 0.97 * FULL]
            assert max(gaps(whole)) < 2.501 * GAP_STEP * ps, ("Fade In: the newest fading", frame)
        # Never sliding: a new stamp whole on the frame before is there still, as many steps from the same stamp, its
        # look kept.
        now = {(j, round(steps), turn) for j, steps, turn, strength in new}
        slid = sorted(was - now)
        assert not slid, ("Draw Into Gaps: the new stamps stay put", ends, frame, slid[:4])
        was = {(j, round(steps), turn) for j, steps, turn, strength in new if strength > 0.97 * FULL}
    assert len(dabs(layer, 10)) >= len(drawn) + 18, (len(dabs(layer, 10)), len(drawn))
    if ends == 1:
        faint = [partial(dabs(layer, f)) for f in range(1, 11)]
        assert any(faint), "Fade In: a new stamp part way in"

# A new stamp has a look of its own: not a twin of the stamp it is drawn on from.
turns = [round(d[8], 3) for d in dabs(layer, 10)]
assert len(set(turns)) > 0.9 * len(turns), "Draw Into Gaps: each new stamp its own look"

# Squashed: the extras go, as in Fade In (the line's first and last kept).
squashed = {}
for kind in (0, 4):
    doc, layer, ps = fresh(animMiddle=kind)
    draw(STRAIGHT, ps)
    keyed_move(doc, layer, end_points(layer, 150.0, ps), (-8.0 * ps, 0.0))
    squashed[kind] = xs(dabs(layer, 10))
assert len(squashed[4]) < len(squashed[0]), "Draw Into Gaps: a squash thins the stamps"
assert abs(squashed[4][0] - squashed[0][0]) < 1e-5 and abs(squashed[4][-1] - squashed[0][-1]) < 1e-5

# Scattered and sprayed: each new place laid again whole.
for extra in ({"scattering": 1, "scatterMode": 0, "scatter": 1.0, "scatterBoth": 1, "count": 3},
              {"scattering": 1, "scatterMode": 1, "count": 6}):
    doc, layer, ps = grown(animMiddle=4, **extra)
    assert len(dabs(layer, 10)) > len(dabs(layer, 0)) + 5 * extra["count"], ("scattered gaps fill", extra)

# A closed shape: every gap round it drawn into, the closing one too. (Grown 1.4 times, as ring() does, a gap opens to
# 7 px, under the step and a half that brings a stamp: 2.2 times here, 11 px, a new stamp in each.)
doc, layer, ps = fresh(animMiddle=4)
wm.set_draw(fill=True)
draw(RING, ps)
doc.auto_key = True
doc.frame_current = 10
for i, p in enumerate(list(layer.points)):
    layer.set_point(i, (p[0] * 2.2, p[1] * 2.2))
doc.frame_current = 11
doc.frame_current = 10
doc.auto_key = False
drawn = dabs(layer, 0)
shown = dabs(layer, 10)
assert len(shown) > 1.8 * len(drawn), (len(shown), len(drawn))
turns = sorted(math.atan2(d[1], d[0]) for d in shown)
apart = [b - a for a, b in zip(turns, turns[1:])] + [turns[0] + 2.0 * math.pi - turns[-1]]
arc = 132.0 * ps  # the ring's radius on frame 10
# Each gap is drawn into at the spacing it was laid at, so none opens past one and a half of the widest as laid (the
# closing one, between the place before the seam and the first, a little wider than the rest).
laid_turns = sorted(math.atan2(d[1], d[0]) for d in drawn)
laid_apart = [b - a for a, b in zip(laid_turns, laid_turns[1:])] + [laid_turns[0] + 2.0 * math.pi - laid_turns[-1]]
widest_laid = max(laid_apart) * 60.0 * ps
assert widest_laid < 1.5 * GAP_STEP * ps, ("laid: the seam's gap under a step and a half", widest_laid / ps)
assert max(apart) * arc < 1.55 * widest_laid, ("closed: no gap past a step and a half", max(apart) * arc / ps)
assert min(apart) * arc > 0.45 * GAP_STEP * ps, ("closed: none crowds another", min(apart) * arc / ps)

# A point pulled up out of the line's middle: each side's gaps are drawn into from the end nearer the point (the one
# that moved further), so both sides ride up with it alike and new stamps come in where the line stays. (Drawn into
# from the stamp before, the side drawn towards the point hung from its far end and crept while the other rode with
# the point.)
def pulled(kind):
    doc, layer, ps = fresh(animMiddle=kind)
    draw(STRAIGHT, ps)
    middle = min(range(len(layer.points)), key=lambda i: abs(layer.points[i][0]))
    keyed_move(doc, layer, [middle], (0.0, 60.0 * ps))
    return layer, ps, layer.points[middle][0]


layer, ps, top_x = pulled(0)
PULLED_LAID, PULLED_CARRIED = dabs(layer, 0), dabs(layer, 10)
layer, ps, top_x = pulled(4)
shown = dabs(layer, 10)
step = GAP_STEP * ps
# The line shown, finely, to measure along it (a chord across the bend at a leg's foot is short of the line).
LINE = _oanim.layer_shape_outline(layer.id, 0, 256)[0]
LINE_AT = [0.0]
for u, v in zip(LINE, LINE[1:]):
    LINE_AT.append(LINE_AT[-1] + math.hypot(v[0] - u[0], v[1] - u[1]))


def along(d):
    """How far along the line shown a stamp is (its nearest place on it)."""
    best = (1e30, 0.0)
    for k, (u, v) in enumerate(zip(LINE, LINE[1:])):
        ex, ey = v[0] - u[0], v[1] - u[1]
        n = ex * ex + ey * ey
        t = 0.0 if n == 0.0 else max(0.0, min(1.0, ((d[0] - u[0]) * ex + (d[1] - u[1]) * ey) / n))
        far = math.hypot(u[0] + ex * t - d[0], u[1] + ey * t - d[1])
        if far < best[0]:
            best = (far, LINE_AT[k] + t * math.sqrt(n))
    return best[1]




def at(ds, d):
    return min(range(len(ds)), key=lambda i: math.hypot(ds[i][0] - d[0], ds[i][1] - d[1]))


# The drawn stamps in the order shown, each its place in `shown`.
drawn_at = []
for c in PULLED_CARRIED:
    i = at(shown, c)
    assert math.hypot(shown[i][0] - c[0], shown[i][1] - c[1]) < 1e-3 * ps, "every drawn stamp carried"
    drawn_at.append(i)
assert drawn_at == sorted(drawn_at), "the stamps in order along the line"
sides = {"left": 0, "right": 0}
for c in range(len(drawn_at) - 1):
    a, b = drawn_at[c], drawn_at[c + 1]
    if b - a < 2:
        continue
    run = shown[a:b + 1]
    chords = [along(v) - along(u) for u, v in zip(run, run[1:])]
    moved = [math.hypot(PULLED_CARRIED[k][0] - PULLED_LAID[k][0], PULLED_CARRIED[k][1] - PULLED_LAID[k][1])
             for k in (c, c + 1)]
    # Whole steps from the end that moved further; what is left over at the other.
    even = chords[1:] if moved[1] > moved[0] else chords[:-1]
    # (8%: the line is measured in its chords as laid, finer here.)
    assert all(abs(x - step) < 0.08 * step for x in even), ("drawn into from the end that moved further",
                                                             c, [round(x / ps, 2) for x in chords], moved)
    for d in shown[a + 1:b]:
        sides["left" if d[0] < top_x else "right"] += 1
assert sides["left"] > 5 and sides["right"] > 5 and abs(sides["left"] - sides["right"]) <= 2, sides

# --- A brush layer fills in too, with its own brush -------------------------------------------------------------------
# (Fade In made its stamps with the main brush's maker before: a brush layer's added stamps took the main tip's look.)
def layered(frame, **extra):
    """The straight line with a brush layer of its own tip (a quarter turn of jitter), grown at its end; its picture
    on `frame` as uint16 channels by tile."""
    doc, layer, ps = fresh(jitter=2.0 * math.pi, **extra)
    tool("dual", json.dumps({"name": "Round (built-in)", "drawSize": 6.0 * ps, "spacing": 0.5, "falloff": 0,
                             "antiAliasPx": 2.5, "flow": 1.0, "rendering": 2, "jitter": 2.0 * math.pi, "dynamics": "{}"}))
    draw(STRAIGHT, ps)
    keyed_move(doc, layer, end_points(layer, 150.0, ps), (100.0 * ps, 0.0))
    doc.frame_current = frame
    pictures = _oanim.traced_line_pictures(layer.id, every=True, contents=True, fresh=True)
    assert len(pictures) == 1, len(pictures)
    return {k: array.array("H", v) for k, v in pictures[0].items()}


def picture_apart(a, b):
    if a.keys() != b.keys():
        return 65535
    return max(max(abs(p - q) for p, q in zip(a[k], b[k])) for k in a)


for kind in (1, 4):
    assert picture_apart(layered(0, animMiddle=kind), layered(0, animMiddle=0)) <= 2, ("as drawn at rest", kind)
    assert picture_apart(layered(10, animMiddle=kind), layered(10, animMiddle=0)) > 1000, ("a brush layer fills in", kind)

# --- Boil: re-rolled every N frames, on keys, or while moving ---------------------------------------------------------
doc, layer, ps = fresh(boilMode=1, boilEvery=2, jitter=0.5)
draw(STRAIGHT, ps)
f0, f1, f2 = dabs(layer, 0), dabs(layer, 1), dabs(layer, 2)
assert f0 == f1, "held for its N frames"
assert f2 != f0 and len(f2) == len(f0), "re-rolled on the next step"
assert dabs(layer, 3) == f2 and dabs(layer, 2) == f2, "the same each time the frame is shown"
# Shift: each stamp moved up to 15% of the spacing (5 px) from where it is without Boil (a line without scattering
# lays its stamps in the same places whatever its seed).
boiled_layer = layer
assert ops.layer.new() == {"FINISHED"}
tool("boilMode", 0)
draw(STRAIGHT, ps)
unboiled = dabs(oanim.data.layers.active, 2)
moved = [math.hypot(a[0] - b[0], a[1] - b[1]) for a, b in zip(f2, unboiled)]
assert len(f2) == len(unboiled) and 0.0 < max(moved) <= 0.15 * 5.0 * ps * 1.001, ("Shift", max(moved) / ps)
assert sum(1 for m in moved if m > 1e-7) > 0.8 * len(moved), "Amount 100%: nearly every stamp changes"
doc, layer, ps = fresh(boilMode=1, boilEvery=2, boilAmount=0.0, jitter=0.5)
draw(STRAIGHT, ps)
assert dabs(layer, 2) == dabs(layer, 0), "Amount 0: nothing changes"
# Variants: the looks come round again.
doc, layer, ps = fresh(boilMode=1, boilEvery=2, boilVariants=2, jitter=0.5)
draw(STRAIGHT, ps)
assert dabs(layer, 4) == dabs(layer, 0) and dabs(layer, 6) == dabs(layer, 2) and dabs(layer, 2) != dabs(layer, 0)
# Another Seed, other looks.
doc, layer, ps = fresh(boilMode=1, boilEvery=2, boilSeed=7, jitter=0.5)
draw(STRAIGHT, ps)
assert dabs(layer, 2) != f2


def moved_then_held(mode):
    """Two lines in one document, one without Boil and one with Boil `mode`, their ends raised from frame 0 to 10 and
    held to a key on 20. Carried, so each frame has the same stamps in the same order (Fade In adds some mid-line)."""
    doc, plain, ps = fresh(jitter=0.5, animMiddle=0)
    layers = [plain]
    for boil in (0, mode):
        if boil:
            assert ops.layer.new() == {"FINISHED"}
            layers.append(oanim.data.layers.active)
            tool("boilMode", boil)
        layer = layers[-1]
        draw(STRAIGHT, ps)
        pick = end_points(layer, 150.0, ps)
        keyed_move(doc, layer, pick, (0.0, 20.0 * ps), frame=10)
        doc.frame_current = 20
        ops.mesh.select_none()
        layer.select_points(pick)
        assert ops.anim.keyframe_insert() == {"FINISHED"}
    return layers


def boiled(layer, plain, frame):
    """Each stamp's place less where it is without Boil on the same frame: the look alone."""
    return [(a[0] - b[0], a[1] - b[1]) for a, b in zip(dabs(layer, frame), dabs(plain, frame))]


def same_look(a, b):
    """Within float noise (a thousandth of a pixel), as the line moves; the stamps both frames have (Along the Stroke
    adds some at its end as it grows)."""
    return min(len(a), len(b)) > 50 and all(abs(p[0] - q[0]) < 2e-6 and abs(p[1] - q[1]) < 2e-6 for p, q in zip(a, b))


# On Keys: a new look at each key of the layer, held between.
plain, layer = moved_then_held(2)
look = {f: boiled(layer, plain, f) for f in (3, 9, 10, 15, 19, 20)}
assert same_look(look[3], look[9]) and same_look(look[10], look[15]) and same_look(look[10], look[19]), "held"
assert not same_look(look[9], look[10]) and not same_look(look[19], look[20]), "a new look at each key"

# Only While Moving: every N frames (2) while it moves, held still on a hold.
plain, layer = moved_then_held(3)
look = {f: boiled(layer, plain, f) for f in range(0, 21)}
assert all(same_look(look[f], look[10]) for f in range(10, 21)), "still on the hold"
assert same_look(look[4], look[5]) and not same_look(look[4], look[6]) and not same_look(look[6], look[8]),     "re-rolled every 2 frames while it moves"

# --- Saved and opened again: the settings kept ---------------------------------------------------------------------------
doc, layer, ps = fresh(animMiddle=3, animFollow=0.25, animFrom=2, animEnds=1,
                       boilMode=2, boilEvery=3, boilVariants=4, boilAmount=0.5, boilShift=0.3, boilSeed=42)
draw(STRAIGHT, ps)
want = {k: layer.shape_brush(0)[k] for k in ("animMiddle", "animFollow", "animFrom", "animEnds", "boilMode",
                                              "boilEvery", "boilVariants", "boilAmount", "boilShift", "boilSeed")}
assert want["animMiddle"] == 3 and want["animFrom"] == 2, want
assert "animEndKind" not in layer.shape_brush(0) and "animEndLength" not in layer.shape_brush(0), "no Ends"
assert want["boilSeed"] == 42 and abs(want["boilShift"] - 0.3) < 1e-6, want
path = os.path.join(tempfile.mkdtemp(), "stamp_animation.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
again = [l for l in oanim.data.layers if l.name == layer.name][0]
assert {k: again.shape_brush(0)[k] for k in want} == want

# --- Saved before Middle: a way for open lines and one for closed shapes; saved with Ends --------------------------------
# The closed shapes' way is the whole line's (unless only open lines were laid along the stroke); Ends saved are left
# out.
with zipfile.ZipFile(path) as archive:
    entries = {n: archive.read(n) for n in archive.namelist()}
saved = json.loads(entries["document.json"])


def brushes(node):
    if isinstance(node, dict):
        if "animMiddle" in node:
            yield node
        for v in node.values():
            yield from brushes(v)
    elif isinstance(node, list):
        for v in node:
            yield from brushes(v)


OLD = [({"animOpen": 3, "animClosed": 1, "animClosedFollow": 0.5}, (1, 0.5)),
       ({"animOpen": 0, "animClosed": 3, "animOpenFollow": 0.25}, (0, 0.25)),
       ({"animOpen": 3, "animClosed": 3}, (3, 1.0)),
       ({"animOpen": 2, "animClosed": 0, "animClosedFollow": 0.75}, (0, 0.75)),
       ({"animMiddle": 4, "animFollow": 1.0, "animEndKind": 0, "animEndLength": 0.3}, (4, 1.0)),
       # Fill In Without Fade (2), taken out: Fade In.
       ({"animMiddle": 2, "animFollow": 0.5}, (1, 0.5)),
       ({"animOpen": 3, "animClosed": 2}, (1, 1.0))]
for old, (middle, follow) in OLD:
    doc_json = json.loads(json.dumps(saved))
    for b in brushes(doc_json):
        for k in ("animMiddle", "animFollow"):
            b.pop(k)
        b.update(old)
    old_path = os.path.join(tempfile.mkdtemp(), "old_animation.oanim")
    with zipfile.ZipFile(old_path, "w") as archive:
        for n, data in entries.items():
            archive.writestr(n, json.dumps(doc_json).encode("utf-8") if n == "document.json" else data)
    assert ops.wm.open_mainfile(filepath=old_path) == {"FINISHED"}
    got = [l for l in oanim.data.layers if l.name == layer.name][0].shape_brush(0)
    assert (got["animMiddle"], round(got["animFollow"], 4)) == (middle, follow), (old, got["animMiddle"],
                                                                                   got["animFollow"])
    assert "animEndKind" not in got, "Ends saved are left out"

print("test_stamp_animation: OK")
