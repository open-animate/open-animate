"""Thickness on the setup frame shows at once: it changes each point's own size, which the kept picture of a brushed line
must be made again for (it used to show only once the line's shape changed too). The same for a point's own flow.

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_thickness_redrawn.py
"""

import oanim
from oanim import _oanim

ops = oanim.ops
W, H = 320, 240
ZOOM = H / 2.0


def shown(fresh=False):
    return _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=fresh, touch=not fresh)[0]


def ink(picture):
    """How much of the picture the line covers: its pixels' alpha added up."""
    return sum(picture[3::4]) / 255


ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("thickness redrawn: no OpenGL here, skipped")
else:
    PS = 2.0 / doc.height
    for frame in (0, 10):
        ops.wm.read_homefile(confirmed="1")
        doc = oanim.data.document
        doc.frame_current = 0
        assert ops.layer.new() == {'FINISHED'}
        ops.wm.tool_draw(mode="FREEHAND")
        assert ops.brush.preset_load(preset="Ink", library="1", target="TOOL") == {'FINISHED'}
        oanim.wm.set_draw(line_width=40 * PS)
        samples = ";".join("%r,0.0,0.6,%r,0.0,0.0" % ((-300 + 12.0 * i) * PS, 0.012 * i) for i in range(51))
        assert ops.draw.stroke(samples=samples, pixel=PS) == {'FINISHED'}
        doc.frame_current = frame
        before = shown()
        assert ink(before) > 100, ("the line shows", ink(before))
        for n in range(3):
            assert ops.sculpt.stroke(brush="THICKNESS", path="0,0", radius=0.4, strength=1.0) == {'FINISHED'}
        after = shown()
        assert ink(after) > ink(before) * 1.1, ("thicker at once on frame", frame, ink(before), ink(after))
        fresh = shown(fresh=True)
        assert max(abs(a - b) for a, b in zip(after, fresh)) <= 1, ("as a fresh renderer draws it", frame)
    print("thickness redrawn ok")
