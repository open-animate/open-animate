"""What waits or is kept for one project doesn't go on in the next one opened: a click waited for (Inside..., Behind..., Pick
Layer), the motion paths' Snapshot, and the frame Tab goes back to from frame 0.

Run with:  OpenAnimate --background --python tests/test_opened_after_picks.py
"""

import os
import tempfile

import oanim
from oanim import _oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {"FINISHED"}
path = os.path.join(tempfile.mkdtemp(prefix="oanim_opened_after_"), "next.oanim")


def two():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    layers.active.add_primitive("BOX", [(-0.9, -0.5), (-0.2, 0.5)], fill=True)
    assert ops.layer.new() == FIN
    layers.active.add_primitive("BOX", [(0.2, -0.5), (0.9, 0.5)], fill=True)
    doc.frame_end = 20


def next_opened():
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


two()
assert ops.wm.save_as_mainfile(filepath=path) == FIN

for name, ask in (("Inside...", lambda: ops.mask.pick(mode="INSIDE")),
                  ("Behind...", lambda: ops.layer.draw_order_pick(mode="BEHIND"))):
    two()
    assert ask() == FIN and _oanim.layer_click_waits(), name
    next_opened()
    assert not _oanim.layer_click_waits(), (name, "still waits for its click in the next project")
two()
ops.mask.pick(mode="INSIDE")
assert ops.wm.read_homefile(confirmed="1") == FIN and not _oanim.layer_click_waits(), "nor in a new one"

two()
doc.frame_end = 60
for frame, x in ((1, -0.4), (44, 0.4)):
    doc.frame_current = frame
    layers.active.location_x = x
doc.motion_paths = True
assert ops.wm.tool_motion_path() == FIN and ops.anim.motion_path_snapshot() == FIN
assert _oanim.motion_path_snapshot()
next_opened()
assert _oanim.motion_path_snapshot() == [], "the last project's paths are drawn over this one"

two()
doc.frame_end = 60
doc.frame_current = 44
assert ops.screen.frame_setup_toggle() == FIN and doc.frame_current == 0
next_opened()
doc.frame_current = 0
assert ops.screen.frame_setup_toggle() == FIN
assert doc.frame_current == doc.frame_start, ("Tab goes to the last project's frame", doc.frame_current)
print("Opened after picks: OK")
