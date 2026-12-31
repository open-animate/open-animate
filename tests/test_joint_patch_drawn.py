"""How two layers joined by a Joint Patch are drawn: a mask on the lower one that covers everything cuts nothing off the
outline; creases with flat ends that meet or lie over each other leave the line whole; a see-through line of the lower one
is as dark over the front one as beside it; in Local View a piece alone has its whole outline.

The pixels need GL: run it in a window too (a private copy).

Run with:  OpenAnimate --background --python tests/test_joint_patch_drawn.py
"""

import oanim
from oanim import _oanim

mask, layer = oanim.ops.mask, oanim.ops.layer
layers, doc = oanim.data.layers, oanim.data.document
DONE = {'FINISHED'}
W = 400
GL = _oanim.render_kept(W, W, 200.0, 0.0, 0.0) is not None


class Push(oanim.types.Operator):
    """An undo step of what Python set."""
    idname = "test.push"
    label = "Push"

    def execute(self, context):
        layers.active.name = layers.active.name
        return {'FINISHED'}


oanim.utils.register_class(Push)


def fresh():
    global layers, doc
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0


def find(name):
    return next(l for l in layers.all() if l.name == name)


def shape(name, kind, corner, other, line=(0.0, 0.0, 0.0, 1.0), width=0.08, outline=True):
    assert layer.select_none() == DONE
    assert layer.new() == DONE
    l = layers.active
    l.name = name
    assert l.add_primitive(kind, [corner, other], fill=True)
    l.set_shape_style(0, fill=(1.0, 0.8, 0.6, 1.0), has_outline=outline, line=line, line_width=width)
    return l


def picture(solid=False, only=()):
    return _oanim.render_kept(W, W, 200.0, 0.0, 0.0, fresh=True, touch=True, solid=solid,
                              local_view=[find(n).id for n in only])[0]


def unlike(a, b, by=60):
    return sum(any(abs(a[i + k] - b[i + k]) > by for k in range(4)) for i in range(0, W * W * 4, 4))


def dark(p, x0, x1, row):
    """How dark on white the picture is round `row`, 0 to 255."""
    v = [255 - (p[i] + 255 - p[i + 3]) for y in range(row - 6, row + 6) for x in range(x0, x1) for i in [(y * W + x) * 4]]
    return sum(v) / len(v)


def pictures(only=()):
    return [picture(solid, only) for solid in (True, False)] if GL else []


# --- A mask over everything, on either piece or a group round it ----------------------------------------------------------
for how in ("lower", "alpha", "group", "both", "front"):
    for turn in (0, 60):
        fresh()
        shape("all", "BOX", (-1.9, -1.2), (1.9, 1.2), outline=False)
        find("all").visible = False
        shape("lower", "BOX", (-0.9, -0.15), (0.1, 0.15))
        shape("front", "BOX", (-0.15, -0.15), (0.9, 0.15))
        find("front").rotation = turn
        if how == "group":
            layer.select_none()
            layers.active = find("lower")
            assert layer.group() == DONE
            layers.active.name = "round"
        assert mask.joint_add(layers="lower|front", length="0", crease="ALWAYS") == DONE
        before = pictures()
        for on in {"group": ["round"], "both": ["lower", "front"], "front": ["front"]}.get(how, ["lower"]):
            assert mask.add(layer=on, kind="ALPHA" if how == "alpha" else "SHAPE", sources="all", mode="ADD") == DONE
        off = [unlike(a, b) for a, b in zip(before, pictures())]
        print("joint patch drawn: mask on", how, "turned", turn, "pixels changed", off)
        assert all(n <= 8 for n in off), (how, turn, off)

# --- Flat ends that meet, or lie over each other ----------------------------------------------------------------------------
for length in ("0.5", "0.6", "0.8", "1"):
    fresh()
    shape("post", "CIRCLE", (-0.15, -0.8), (0.15, 0.8), width=0.05)
    shape("disc", "CIRCLE", (-0.8, -0.25), (0.8, 0.25), width=0.05)
    before = pictures()
    assert mask.joint_add(layers="post|disc", length=length, side="0.5", crease="ALWAYS", ends="FLAT") == DONE
    inside = [(y * W + x) * 4 for y in range(141, 260) for x in range(176, 225)]
    gone = [sum(a[i] < 60 and a[i + 3] > 200 and b[i] > 150 for i in inside) for a, b in zip(before, pictures())]
    print("joint patch drawn: flat ends, length", length, "line pixels gone", gone)
    assert all(n <= 8 for n in gone), (length, gone)
# Apart, each still ends straight: no line between them.
fresh()
shape("post", "CIRCLE", (-0.15, -0.8), (0.15, 0.8), width=0.05)
shape("disc", "CIRCLE", (-0.8, -0.25), (0.8, 0.25), width=0.05)
assert mask.joint_add(layers="post|disc", length="0.3", side="0.5", crease="ALWAYS", ends="FLAT") == DONE
for p in pictures():
    assert dark(p, 198, 202, 150) < 60, "a gap in the middle"

# --- A see-through line, beside the front one and over it --------------------------------------------------------------------
for alpha in (0.4, 1.0):
    fresh()
    shape("lower", "BOX", (-0.9, -0.15), (0.4, 0.15), line=(0.0, 0.0, 0.0, alpha))
    shape("front", "BOX", (-0.1, -0.15), (0.9, 0.4))
    assert mask.joint_add(layers="lower|front", length="0", crease="ALWAYS") == DONE
    for p in pictures():
        row = max((170, 230), key=lambda r: dark(p, 206, 216, r))
        beside, over = dark(p, 60, 150, row), dark(p, 206, 216, row)
        print("joint patch drawn: line at", alpha, "beside", round(beside, 1), "over", round(over, 1))
        assert beside > 90 and abs(over - beside) < 12, (alpha, beside, over)
# With a layer between the two over the lower one's line, only the line drawn again shows there: at its whole width.
fresh()
shape("lower", "BOX", (-0.9, -0.15), (0.4, 0.15), line=(0.0, 0.0, 0.0, 0.4))
shape("between", "BOX", (0.0, -0.4), (0.2, 0.6), outline=False)
shape("front", "BOX", (-0.1, -0.15), (0.9, 0.4))
assert mask.joint_add(layers="lower|front", length="0", crease="ALWAYS") == DONE
for p in pictures():
    row = max((170, 230), key=lambda r: dark(p, 206, 216, r))
    outside = row - 4 if row == 170 else row + 4
    i = (outside * W + 210) * 4
    assert p[i] < 190, "the line's outer half, over the layer between"

# That layer coming and going, only what changed drawn again: as drawn anew.
for solid in (True, False):
    for y in (0.0, 1.5, 0.0, 1.5) if GL else ():
        find("between").location_y = y
        oanim.ops.test.push()
        kept, anew = (_oanim.render_kept(W, W, 200.0, 0.0, 0.0, fresh=f, solid=solid, renderer=1 + solid)[0] for f in (False, True))
        assert unlike(kept, anew, 12) <= 8, ("between at", y, unlike(kept, anew, 12))

# --- Local View: a piece alone is joined to nothing ----------------------------------------------------------------------------
fresh()
shape("lower", "BOX", (-0.9, -0.3), (0.1, 0.3))
shape("front", "BOX", (-0.2, -0.3), (0.9, 0.3))
assert mask.joint_add(layers="lower|front", length="0", crease="ALWAYS") == DONE
joined = pictures()
for alone, other in (("front", "lower"), ("lower", "front")):
    find(other).visible = False
    eye = pictures()
    find(other).visible = True
    off = [unlike(a, b) for a, b in zip(eye, pictures((alone,)))]
    print("joint patch drawn: Local View of", alone, "pixels unlike its own outline", off)
    assert all(n <= 8 for n in off), (alone, off)
assert all(unlike(a, b) <= 8 for a, b in zip(joined, pictures(("lower", "front")))), "both in Local View: joined"
print("joint patch drawn: ok", "" if GL else "(no GL here, so no pixels)")
