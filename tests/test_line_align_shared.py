"""Lines placed Inside or Outside (anim/line_align.hh) are worked out once for every view showing the document as it is
now at the same pixel: Camera detail's views at one level (a test rig's three Solid views each placed every line again,
about 80 of a new frame's 150 ms). Another document state, or another pixel, places them anew; what each view shows is
what a renderer placing them itself shows.

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_line_align_shared.py   (or run_python over remote control)
"""

import oanim
from oanim import _oanim

ops = oanim.ops
W, H = 400, 300
ZOOM = 180.0

ops.wm.read_homefile(confirmed="1")
L = oanim.data.layers.active
L.add_primitive("BOX", [(-0.6, -0.5), (0.6, 0.5)], fill=True)
L.set_shape_style(0, line_width=0.12, line_align="INSIDE")
STAMP = 0x5EED1234


def made():
    return _oanim.aligned_lines_made()


if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, content=STAMP) is None:
    assert made() >= 0
    print("line align shared: no OpenGL here, skipped")
else:
    # --- Another view of the document as it is, at the same pixel: placed once ---------------------------------------
    start = made()
    other = _oanim.render_kept(W, H, ZOOM, 0.3, -0.1, fresh=True, content=STAMP)[0]
    assert made() == start, ("placed once for both views", made() - start)
    own = _oanim.render_kept(W, H, ZOOM, 0.3, -0.1, fresh=True)[0]
    assert made() == start + 1, "a renderer not told the document is the same places them itself"
    assert other == own, "what it shows is what placing them itself shows"
    # --- The document changed: placed anew ---------------------------------------------------------------------------
    L.set_shape_style(0, line_width=0.2)
    start = made()
    _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, touch=True, content=STAMP + 1)
    assert made() == start + 1, "placed anew for the document as it is now"
    # --- Another pixel: placed anew for it ---------------------------------------------------------------------------
    start = made()
    _oanim.render_kept(W, H, ZOOM * 4.0, 0.0, 0.0, fresh=True, content=STAMP + 1)
    assert made() == start + 1, "placed anew for another pixel"
    print("line align shared ok")
