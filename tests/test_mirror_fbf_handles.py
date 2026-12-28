"""Mirror X on a Frame by Frame layer, whose points have no setup of their own: turning or scaling one side turns the handles of the
other with it, lines and closed shapes, as on an ordinary layer.

Run with:  OpenAnimate --background --python tests/test_mirror_fbf_handles.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def segments(layer):
    """Every line's segments: both ends and where their handles show."""
    out = []
    for c in range(layer.curve_count):
        ids = layer.curve_points(c)
        handles = layer.curve_handles(c)
        n = len(ids)
        for i in range(n if layer.curve_closed(c) else n - 1):
            a, b = ids[i], ids[(i + 1) % n]
            out.append((layer.points[a][:2], handles[i][2], handles[(i + 1) % n][1], layer.points[b][:2]))
    return out


for fbf in (False, True):
    for closed in (False, True):
        for turned in (True, False):
            assert ops.wm.read_homefile(confirmed="1") == DONE
            if fbf:
                assert ops.layer.new_fbf_vector() == DONE
            assert ops.layer.mirror_x_set(on="1") == DONE
            layer = layers.active
            layer.add_curve([(.2, -.2), (.6, .1)] + ([(.3, .4)] if closed else []), closed=closed)
            doc.frame_current = doc.frame_current
            ops.mesh.select_none()
            layer = layers.active
            layer.select_points([i for i, p in enumerate(layer.points) if p[0] > 1e-3])
            assert (ops.mesh.rotate(angle="40") if turned else ops.mesh.resize(scale_x="1.4", scale_y=".7")) == DONE
            all_ = segments(layers.active)
            for s in all_:
                image = [(-x, y) for x, y in s]
                off = min(max(math.dist(p, q) for p, q in zip(image, way)) for t in all_ for way in (t, t[::-1]))
                assert off < 1e-3, ("frame by frame" if fbf else "ordinary", closed, "turned" if turned else "scaled", off)

print("mirror fbf handles: ok")
