"""Points moved to another layer (P) stay where they show on the frame they are moved on: where the layer's own keyed frames, put
on them as it is keyed whole, would have them somewhere else there, they are keyed on that frame. Their other keys stay as they
were, and a move that shifts nothing adds no key.

Run with:  OpenAnimate --background --python tests/test_move_to_layer_holds.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {"FINISHED"}


def by_name(name):
    return [l for l in layers.all() if l.name == name][0]


def pose(layer, frame, dx, turn=0):
    doc.frame_current = frame
    layers.active = layer
    ops.mesh.select_none()
    layer.select_points(range(layer.point_count))
    assert ops.mesh.translate(move_x=str(dx), move_y="0.1") == FIN
    if turn:
        assert ops.mesh.rotate(angle=str(turn)) == FIN
    ops.mesh.select_none()


def shown(layer, frames, count):
    """The last `count` points and their handles' ends, on each frame."""
    out = {}
    for f in frames:
        doc.frame_current = f
        points, curves = layer.shown()
        first = len(points) - count
        out[f] = [p[:2] for p in points[first:]] + [e for cps, _ in curves for cp in cps if cp[0] >= first for e in cp[1:3]]
    return out


for whole_from in (True, False):
    for auto in (True, False):
        for others in ((), (15,), (12, 25)):
            assert ops.wm.read_homefile(confirmed="1") == FIN
            doc.frame_current = 0
            doc.auto_key = True
            for name in ("From", "To"):
                assert ops.layer.new() == FIN
                layers.active.name = name
            by_name("From").key_whole_drawing, by_name("To").key_whole_drawing = whole_from, True
            source, to = by_name("From"), by_name("To")
            source.add_curve([(-0.4, 0.0), (-0.2, 0.3), (0.1, 0.1), (0.4, 0.3)])
            to.add_curve([(-0.4, -0.5), (0.4, -0.5)])
            pose(source, 20, 0.4, 60)
            pose(source, 30, -0.3)
            for f in others:
                pose(to, f, 0.1)
            name = (whole_from, auto, others)
            was = shown(source, (0, 10, 20, 30), 4)
            doc.frame_current = 10
            doc.auto_key = auto
            layers.active = source
            source.select_points(range(4))
            assert ops.mesh.move_to_layer(target="To") == FIN
            to = by_name("To")
            assert by_name("From").point_count == 0 and to.point_count == 6
            for visited in ((10,), (0, 10, 20, 30)):
                now = shown(to, visited, 4)
                for f in visited:
                    off = max(math.dist(p, q) for p, q in zip(was[f], now[f]))
                    assert off < 1e-4, (name, "frame", f, "off by", off)
            if whole_from and not others:
                assert to.key_frames == [0, 20, 30], (name, to.key_frames)
            assert ops.ed.undo() == FIN and by_name("From").point_count == 4

print("test_move_to_layer_holds: ok")
