"""A textured line placed Inside or Outside keeps its stamps evenly spread as its points are animated, as a Middle line's
are. Its stamps are laid on the line placed on the setup frame and carried to the same pieces of the line as shown
(anim/line_align.cc): the two were cut further apart from each other, and each piece's handles fitted afresh on every
frame came out any length along a nearly straight side, so from the first frame off the setup stamps bunched up with
gaps between them several times as long as they should be.
"""

import math

import oanim
from oanim import _oanim

ops = oanim.ops
doc = oanim.data.document
FRAMES = (0, 1, 5, 9, 10, 20)
RIGS = [
    ([(0.585, -0.016), (0.005, 0.521), (-0.46, -0.063), (-0.037, -0.55)],
     [(0.624, -0.066), (-0.043, 0.567), (-0.415, -0.074), (-0.062, -0.501)], 0.03),
    ([(0.664, -0.085), (-0.014, 0.489), (-0.768, -0.047), (0.064, -0.490)],
     [(0.684, -0.105), (-0.054, 0.529), (-0.748, -0.087), (0.124, -0.450)], 0.06),
]


def gaps(points, moved, width, align, method):
    """The longest gap between two stamps next to each other, on each frame."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    layer.add_curve(points, closed=True, fill=True)
    layer.select_points(range(len(points)), True)
    assert ops.mesh.peak() == {"FINISHED"}
    ops.mesh.select_all()
    layer.set_shape_style(0, has_outline=True, line=(0, 0, 0, 1), line_width=width)
    for name, value in (("dynamics", "{}"), ("spacing", 0.6), ("jitter", 0), ("scattering", 0), ("animMiddle", method)):
        ops.brush.setting_set(setting=name, value=str(value), target="SHAPES")
    ops.mesh.select_none()
    assert layer.shape_style(0)["brush"], "a textured line"
    layer.set_shape_style(0, line_align=align)
    doc.auto_key = True
    doc.frame_current = 20
    for i, p in enumerate(moved):
        layer.set_point(i, p)
    longest = []
    for frame in FRAMES:
        doc.frame_current = frame
        at = [m[:2] for m in _oanim.traced_line_stamps(layer.id, 0)["middles"]]
        assert len(at) > 50, (align, frame, "its stamps", len(at))
        longest.append(max(math.dist(a, b) for a, b in zip(at, at[1:])))
    return longest


for points, moved, width in RIGS:
    middle = gaps(points, moved, width, "MIDDLE", 0)
    for align in ("INSIDE", "OUTSIDE"):
        placed = gaps(points, moved, width, align, 0)
        for frame, a, b in zip(FRAMES, placed, middle):
            assert a < 1.8 * b, (align, "stamps evenly spread on frame", frame, round(a, 4), "the Middle line's", round(b, 4))

print("test_aligned_stamps_even: ok")
