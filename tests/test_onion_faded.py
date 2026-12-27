"""Faded onion skins (onion_style FADED): the ghosts as pictures of the drawings, tinted to their side's colour, each
faded as one (what overlaps inside it doesn't show through), under the layer being edited and over what is below it;
raster layers too; kept while what they are drawn from stays the same.

The pictures need OpenGL: a background run without it checks the settings and which layers have ghosts. In a window (a
private copy, over remote control):
    OpenAnimate --python tests/test_onion_faded.py
"""

import os
import shutil
import tempfile

import oanim
import _oanim

ops, wm = oanim.ops, oanim.wm
FIN = {"FINISHED"}
W, H, ZOOM = 400, 300, 100.0
BLUE, GREEN, WHITE = (0.0, 0.0, 1.0, 1.0), (0.0, 1.0, 0.0, 1.0), (1.0, 1.0, 1.0, 1.0)


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key = True
    doc.frame_current = 0
    wm.set_onion_colors(before=(1.0, 0.0, 0.0, 1.0), after=(0.0, 1.0, 0.0, 1.0))
    doc.onion_skin, doc.onion_mode, doc.onion_before, doc.onion_after = True, "KEYFRAMES", 1, 0
    doc.onion_tint, doc.onion_opacity, doc.onion_fade = 0.5, 0.5, True


def box(name, x0, x1, y0=-0.2, y1=0.2, color=BLUE):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=False)
    return l


def pick(layer):
    layers.active = layer
    for l in layers.all():
        l.select = l.id == layer.id


def canvas(**how):
    return _oanim.onion_canvas(W, H, ZOOM, **how)


def at(picture, x, y):
    i = (int(H / 2 - y * ZOOM) * W + int(W / 2 + x * ZOOM)) * 4
    return tuple(picture[0][i:i + 4])


def near(got, want, most=2):
    """`want` is 0-1, premultiplied."""
    return all(abs(g - w * 255.0) <= most for g, w in zip(got, want))


# --- The settings, and which layers have ghosts -------------------------------------------------------------------------
fresh()
assert doc.onion_style == "FADED"
ops.layer.new_raster()
raster = layers.active
raster.name = "Paint"
doc.frame_current = 10
raster.location_x = 0.5
doc.frame_current = 20
raster.location_x = 1.0
pick(raster)
assert [g["frame"] for g in wm.onion_frames()] == [10], wm.onion_frames()
raster.locked = True
assert wm.onion_frames() == [], "a locked one isn't being edited"
raster.locked = False
doc.onion_style = "WIREFRAME"
assert wm.onion_frames() == [], "a raster layer has no wires"
doc.onion_tint, doc.onion_opacity = 0.25, 0.75
folder = tempfile.mkdtemp(prefix="oanim_onion_")
path = os.path.join(folder, "onion.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == FIN
fresh()
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
doc = oanim.data.document
assert (doc.onion_style, doc.onion_tint, doc.onion_opacity) == ("WIREFRAME", 0.25, 0.75)
shutil.rmtree(folder, ignore_errors=True)

fresh()
if canvas() is None:
    print("onion faded: no OpenGL, the pictures not checked")
    print("onion faded: ok")
    raise SystemExit(0)


def moving():
    """Below (green, all along the row), Mover (two blue boxes, one over the other, at -1 on frame 10 and at +1 on 20), Above
    (white, over the ghost's right end)."""
    fresh()
    box("Below", -1.8, 1.8, -0.05, 0.05, GREEN)
    mover = box("Mover", -0.3, 0.3)
    assert mover.add_primitive("BOX", [(-0.1, -0.1), (0.1, 0.1)], fill=True)
    mover.set_shape_style(1, fill=BLUE, has_outline=False)
    box("Above", -0.8, -0.6, -0.2, 0.2, WHITE)
    for frame, x in ((10, -1.0), (20, 1.0)):
        doc.frame_current = frame
        mover.location_x = x
    pick(mover)
    return mover


# --- Tinted, faded as one, over what is below, under what is above ------------------------------------------------------
for runs in (True, False):
    mover = moving()
    for again in range(3):  # (drawn whole, then from the layers' kept images)
        got = canvas(runs=runs)
        assert near(at(got, -1.2, 0.15), (0.25, 0.0, 0.25, 0.5)), (runs, again, at(got, -1.2, 0.15))
        assert near(at(got, -1.0, 0.08), (0.25, 0.0, 0.25, 0.5)), ("overlapping shapes show through", at(got, -1.0, 0.08))
        assert near(at(got, -1.2, 0.0), (0.25, 0.5, 0.25, 1.0)), ("over the layer below", at(got, -1.2, 0.0))
        assert near(at(got, 0.3, 0.0), GREEN), ("the layer below has no ghost", at(got, 0.3, 0.0))
        assert near(at(got, -0.75, 0.15), (1, 1, 1, 1)), ("under the layer above", at(got, -0.75, 0.15))
        assert near(at(got, 1.0, 0.0), BLUE), ("the drawing itself", at(got, 1.0, 0.0))
        assert at(got, 0.3, 0.15) == (0, 0, 0, 0), at(got, 0.3, 0.15)

# The drawing over its ghost where they overlap; the ghost gone with onion skins off.
doc.frame_current = 20
mover.location_x = -0.9
got = canvas()
assert near(at(got, -1.0, 0.15), BLUE), at(got, -1.0, 0.15)
assert near(at(got, -1.25, 0.15), (0.25, 0.0, 0.25, 0.5)), at(got, -1.25, 0.15)
doc.onion_skin = False
assert at(canvas(), -1.25, 0.15) == (0, 0, 0, 0)
doc.onion_skin = True

# --- Tint and Opacity, without drawing the ghosts again ------------------------------------------------------------------
moving()
canvas()
for tint, opacity, want in ((0.0, 1.0, (0, 0, 1, 1)), (1.0, 1.0, (1, 0, 0, 1)), (1.0, 0.2, (0.2, 0, 0, 0.2))):
    doc.onion_tint, doc.onion_opacity = tint, opacity
    got = canvas()
    assert near(at(got, -1.2, 0.15), want), (tint, opacity, at(got, -1.2, 0.15))
    assert got[1] == 0, "drawn again"

# --- Before and after, fainter further away, the nearest on top ----------------------------------------------------------
fresh()
mover = box("Mover", -0.1, 0.1)
for frame, x in ((10, -1.0), (20, -0.5), (30, 0.0), (40, 0.5), (50, 0.55)):
    doc.frame_current = frame
    mover.location_x = x
pick(mover)
doc.frame_current = 30
doc.onion_before = doc.onion_after = 2
doc.onion_tint, doc.onion_opacity = 1.0, 1.0
got = canvas()
assert near(at(got, -0.5, 0.0), (1, 0, 0, 1)) and near(at(got, -1.0, 0.0), (0.3, 0, 0, 0.3)), at(got, -1.0, 0.0)
assert near(at(got, 0.5, 0.0), (0, 1, 0, 1)), ("the nearest on top", at(got, 0.5, 0.0))
assert near(at(got, 0.63, 0.0), (0, 0.3, 0, 0.3)), at(got, 0.63, 0.0)
doc.onion_fade = False
assert near(at(canvas(), -1.0, 0.0), (1, 0, 0, 1))
# (The far one before over the near one after, in two colours, so which is on top shows.)
doc.onion_fade = True
doc.frame_current = 10
mover.location_x = 0.5
doc.frame_current = 30
got = canvas()
assert near(at(got, 0.5, 0.0), (0, 1, 0, 1)), ("the nearest on top", at(got, 0.5, 0.0))

# --- Kept while what they are drawn from stays the same --------------------------------------------------------------------
moving()
canvas()
doc.frame_current = 20
mover = [l for l in layers.all() if l.name == "Mover"][0]
mover.location_x = 0.8
assert canvas()[1] == 0, "this frame's edit drew the ghost again"
doc.frame_current = 10
mover.location_x = -1.1
doc.frame_current = 20
got = canvas()
assert got[1] == 1 and near(at(got, -1.35, 0.15), (0.25, 0.0, 0.25, 0.5)), (got[1], at(got, -1.35, 0.15))
# (Undone, it is the first picture again, still kept.)
doc.frame_current = 10
mover.location_x = -1.0
doc.frame_current = 20
got = canvas()
assert got[1] == 0 and at(got, -1.35, 0.15) == (0, 0, 0, 0), (got[1], at(got, -1.35, 0.15))

# --- Where the layer isn't drawn on this frame, its ghosts still are -----------------------------------------------------------
mover = moving()
mover.keyframe_insert("opacity", 10)
doc.frame_current = 20
mover.opacity = 0.0
got = canvas()
assert near(at(got, -1.2, 0.15), (0.25, 0.0, 0.25, 0.5)), at(got, -1.2, 0.15)
assert at(got, 1.2, 0.15) == (0, 0, 0, 0)

# --- Inside a group drawn as one (faded), under the group ------------------------------------------------------------------------
mover = moving()
assert ops.layer.new_group() == FIN
group = layers.active
layers.active = mover
assert ops.layer.move_to_group(group=str(group.id)) == FIN
doc.frame_current = 0
doc.auto_key = False
group.opacity = 0.5
doc.auto_key = True
doc.frame_current = 20
pick(mover)
got = canvas()
assert near(at(got, -1.2, 0.15), (0.125, 0.0, 0.125, 0.25)), ("as faded as it is shown", at(got, -1.2, 0.15))
assert near(at(got, 1.2, 0.15), (0, 0, 0.5, 0.5)), at(got, 1.2, 0.15)

# --- Frame-by-frame raster drawings ----------------------------------------------------------------------------------------------
fresh()
assert ops.layer.new_fbf_raster() == FIN
layer = layers.active


def paint(y):
    rows = ["%f,%f,1.0,%f" % (-0.5 + i / 39, y, i / 100) for i in range(40)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=1.0 / ZOOM) == FIN


ops.draw.preset_load(name="Ink")
doc.frame_current = 1
paint(0.5)
assert ops.fbf.drawing_new(step="2") == FIN
paint(-0.5)
doc.frame_current = 3
doc.onion_tint, doc.onion_opacity = 1.0, 1.0
assert [g["frame"] for g in wm.onion_frames()] == [1], wm.onion_frames()
got = canvas()
ghost, own = (max((at(got, 0.0, y + i / ZOOM) for i in range(-3, 4)), key=lambda c: c[3]) for y in (0.5, -0.5))
assert ghost[0] == ghost[3] > 60 and ghost[1] == ghost[2] == 0, ghost
assert own[3] > 60 and own[:3] == (0, 0, 0), own

print("onion faded: ok")
