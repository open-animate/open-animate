"""A piece of a drawing that a Curve, Mesh or Cage Deform bends, copied or taken out of it, lies just on what it was made from,
on every frame.

Run with:  OpenAnimate --background --python tests/test_copies_under_deform.py
"""

import math

import oanim

ops, wm = oanim.ops, oanim.wm
FIN = {'FINISHED'}
FRAMES = (0, 5, 10, 15)
# Well under half a pixel of a 1080 pixel high picture (2 high).
CLOSE = 4e-4

# Each deform: its shape at rest, whether that is closed, and where its points go on frame 10.
BOX = [(-.93, -.75), (.85, -.8), (.9, .85), (-.8, .8)]
SIX = [(-.93, -.75), (.03, -.79), (.88, -.8), (.9, .85), (-.07, .8), (-.8, .8)]
LINE = [(-.8, -.13), (-.21, .11), (.33, -.04), (.83, .09)]
BENDS = (
    ("CURVE_DEFORM", {}, LINE, False, {0: (-.93, -.06), 2: (.46, -.16)}),
    ("MESH_DEFORM", {"mesh_method": "POINTS"}, SIX, True, {0: (-1.07, -.585), 2: (1.04, -.68)}),
    ("MESH_DEFORM", {"mesh_method": "CELLS"}, SIX, True, {0: (-1.07, -.585), 2: (1.04, -.68)}),
    ("CAGE_DEFORM", {"cage_method": "ENVELOPE"}, BOX, True, {0: (-1.07, -.585), 1: (1.04, -.68)}),
    ("CAGE_DEFORM", {"cage_method": "MEAN_VALUE"}, BOX, True, {0: (-1.07, -.585), 1: (1.04, -.68)}),
)


class Record(oanim.types.Operator):
    """What scripts changed, taken in as an edit of its own (operators take in only their own)."""
    idname = "test.record"
    label = "Record"

    def execute(self, context):
        return {'FINISHED'}


oanim.utils.register_class(Record)


def go(frame):
    doc.frame_current = frame


def bent(kind, options, shape, closed, moved, keyed=False):
    """A drawing (a closed fill, then a line) bent on frame 10 by a shape of its own layer; with `keyed`, a point of it moved
    there too."""
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key = True
    go(0)
    art = layers.active
    art.name = "Art"
    art.add_curve([(.17 + .33 * math.cos(i * math.pi / 3 + .2), .05 + .27 * math.sin(i * math.pi / 3 + .2))
                   for i in range(6)], closed=True, fill=True)
    art.add_curve([(-.45, -.25), (-.2, .17), (.03, -.13), (.31, -.31)], closed=False)
    ops.mesh.select_none()
    ops.test.record()
    ops.layer.select_none()
    ops.layer.new()
    layers.active.name = "Bend"
    layers["Bend"].add_curve(shape, closed=closed, fill=False)
    ops.mesh.select_none()
    ops.test.record()
    ops.layer.select_none()
    layers.active = layers["Art"]
    assert ops.object.modifier_add(type=kind) == FIN
    art = layers["Art"]
    art.modifier_set(len(art.modifiers) - 1, layer="Bend", shape=layers["Bend"].shapes[0][0], **options)
    ops.test.record()
    go(10)
    layers.active = layers["Bend"]
    for i, place in moved.items():
        layers["Bend"].set_point(i, place)
    ops.test.record()
    ops.layer.select_none()
    layers.active = layers["Art"]
    if keyed:
        x, y = layers["Art"].points[1][:2]
        layers["Art"].set_point(1, (x + .06, y + .04))
        ops.test.record()


def curve_shown(layer, index):
    """Places along a curve as it shows, ten a segment."""
    points = layer.shown()[0]
    ids = layer.curve_points(index)
    handles = layer.evaluated_handles(index, shown=True)
    count = len(ids)
    places = []
    for a in range(count if layer.shown()[1][index][1] else count - 1):
        b = (a + 1) % count
        four = (points[ids[a]][:2], layer.to_document(handles[a][2])[:2], layer.to_document(handles[b][1])[:2], points[ids[b]][:2])
        for step in range(11):
            t = step / 10
            w = ((1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t * t, t ** 3)
            places.append(tuple(sum(w[k] * four[k][axis] for k in range(4)) for axis in (0, 1)))
    return places


def every_frame(name, index):
    was = doc.frame_current
    places = {}
    for frame in FRAMES:
        go(frame)
        places[frame] = curve_shown(layers[name], index)
    go(was)
    return places


def apart(a, b):
    return {frame: max(math.dist(p, q) for p, q in zip(a[frame], b[frame], strict=True)) for frame in a}


def edit(mode, frame):
    go(frame)
    wm.set_edit_mode(mode)
    layers.active = layers["Art"]


# --- Edit Frame 0 on a bent frame: Shift D and Separate ----------------------------------------------------------------
for bend in BENDS:
    for keyed in (False, True):
        for frame in (10, 5):
            what = (bend[0], bend[1], "keyed" if keyed else "", frame)
            # Copied, nothing moved: the copy on the original.
            bent(*bend, keyed=keyed)
            before = [every_frame("Art", 0), every_frame("Art", 1)]
            points = [tuple(p) for p in layers["Art"].points]
            edit("EDIT_FRAME_0", frame)
            layers["Art"].select_points(list(layers["Art"].curve_points(0)))
            assert ops.mesh.duplicate_move() == FIN, what
            ops.test.record()
            off = apart(before[0], every_frame("Art", 2))
            assert max(off.values()) < CLOSE, (what, "a copy", off)
            for index in (0, 1):
                off = apart(before[index], every_frame("Art", index))
                assert max(off.values()) < CLOSE, (what, "what was copied from", index, off)
            go(0)
            art = layers["Art"]
            if not keyed:
                # At rest to the last digit.
                assert [tuple(p)[:2] for p in art.points][len(points):] == [p[:2] for p in points][:6], what
            # Taken out into a layer of its own.
            bent(*bend, keyed=keyed)
            edit("EDIT_FRAME_0", frame)
            layers["Art"].select_points(list(layers["Art"].curve_points(0)))
            assert ops.mesh.separate() == FIN, what
            ops.test.record()
            piece = next(l.name for l in layers.all() if l.name not in ("Art", "Bend"))
            off = apart(before[0], every_frame(piece, 0))
            assert max(off.values()) < CLOSE, (what, "a piece taken out", off)
            off = apart(before[1], every_frame("Art", 0))
            assert max(off.values()) < CLOSE, (what, "what it was taken out of", off)
            # One step, there and back.
            assert ops.ed.undo() == FIN
            off = apart(before[0], every_frame("Art", 0))
            assert max(off.values()) < CLOSE, (what, "undone", off)

    # Part of a curve, copied: its two ends are open now, the line between them the same.
    bent(*bend)
    before = every_frame("Art", 1)
    edit("EDIT_FRAME_0", 10)
    layers["Art"].select_points(list(layers["Art"].curve_points(1))[1:3])
    assert ops.mesh.duplicate_move() == FIN
    ops.test.record()
    after = every_frame("Art", 2)
    off = apart({f: places[11:22] for f, places in before.items()}, after)
    assert max(off.values()) < CLOSE, (bend[:2], "part of a line", off)



# --- Ctrl C, Ctrl V without keys: as it looked -------------------------------------------------------------------------
def pasted(into, mode, frame, points=None):
    """Art's fill (or `points` of it) copied on `frame` and pasted into layer `into`."""
    edit(mode, frame)
    layers["Art"].select_points(points or list(layers["Art"].curve_points(0)))
    assert ops.mesh.copy() == FIN
    ops.layer.select_none()
    layers.active = layers[into]
    # (Picking a layer goes back to Pose.)
    wm.set_edit_mode(mode)
    assert ops.mesh.paste(keyframes="0") == FIN
    ops.test.record()
    return layers[into].curve_count - 1


for bend in BENDS:
    for keyed in (False, True):
        for mode in ("POSE", "EDIT_FRAME_0"):
            what = (bend[0], bend[1], "keyed" if keyed else "", mode)
            # Into the same drawing: on the original, on every frame where that has no keys of its own.
            bent(*bend, keyed=keyed)
            before = [every_frame("Art", 0), every_frame("Art", 1)]
            off = apart(before[0], every_frame("Art", pasted("Art", mode, 10)))
            assert (off[10] if keyed else max(off.values())) < CLOSE, (what, "the same drawing", off)
            for index in (0, 1):
                off = apart(before[index], every_frame("Art", index))
                assert max(off.values()) < CLOSE, (what, "what was copied", index, off)
            assert ops.ed.undo() == FIN
            assert layers["Art"].curve_count == 2, what

            # Into another one bent the same, turned otherwise in the scene: its own bend, but it looks as it did.
            # Into one nothing bends: its lines as the bend drew them.
            bent(*bend, keyed=keyed)
            go(0)
            layers.active = layers["Art"]
            assert ops.layer.duplicate() == FIN
            layers.active.name = "Same"
            ops.layer.select_none()
            ops.layer.new()
            layers.active.name = "Plain"
            layers["Plain"].rotation = 30
            ops.test.record()
            off = apart(before[0], every_frame("Same", pasted("Same", mode, 10)))
            assert (off[10] if keyed else max(off.values())) < CLOSE, (what, "a drawing bent the same", off)
            off = apart(before[0], every_frame("Plain", pasted("Plain", mode, 10)))
            assert off[10] < CLOSE, (what, "a drawing nothing bends", off)

    # Copied from a drawing nothing bends into one that is bent (evenly there: where a bend turns sharply no line it draws may
    # look like this one).
    bent(*bend)
    go(0)
    ops.layer.select_none()
    layers.active = layers["Bend"]
    ops.layer.new()
    layers.active.name = "Plain"
    layers["Plain"].add_curve([(-.12, .05), (0, .09), (.12, .03)], closed=False)
    ops.test.record()
    before = every_frame("Plain", 0)
    edit("POSE", 10)
    ops.layer.select_none()
    layers.active = layers["Plain"]
    ops.mesh.select_all()
    assert ops.mesh.copy() == FIN
    ops.layer.select_none()
    layers.active = layers["Art"]
    assert ops.mesh.paste(keyframes="0") == FIN
    ops.test.record()
    off = apart(before, every_frame("Art", 2))
    even = bend[0] == "CURVE_DEFORM" or bend[1].get("mesh_method") == "CELLS" or bend[1].get("cage_method") == "MEAN_VALUE"
    assert off[10] < (CLOSE if even else .08), (bend[:2], "from a drawing nothing bends", off)

    # Move to Layer in Edit Frame 0, into one nothing bends: its lines as the bend drew them.
    bent(*bend)
    go(0)
    ops.layer.select_none()
    layers.active = layers["Bend"]
    ops.layer.new()
    layers.active.name = "Plain"
    layers["Plain"].add_curve([(-.5, .5), (0, .6), (.4, .5)], closed=False)
    ops.test.record()
    before = every_frame("Art", 0)
    edit("EDIT_FRAME_0", 10)
    ops.layer.select_none()
    layers.active = layers["Art"]
    layers["Art"].select_points(list(layers["Art"].curve_points(0)))
    wm.set_edit_mode("EDIT_FRAME_0")
    assert ops.mesh.move_to_layer(target="Plain") == FIN
    ops.test.record()
    off = apart(before, every_frame("Plain", 1))
    assert off[10] < CLOSE, (bend[:2], "moved to a layer nothing bends", off)

print("copies under deforms OK")
