"""Toggle Sculpt (wm.tool_sculpt_toggle, on no key of its own since Ctrl Tab opens the tool pie) goes into Sculpt from
any tool, and back to that tool.

Run with:  OpenAnimate --background --python tests/test_sculpt_toggle.py
"""

import oanim

wm = oanim.wm
ops = oanim.ops
oanim.data.document.frame_current = 0


def toggle():
    assert ops.wm.tool_sculpt_toggle() == {'FINISHED'}


ops.layer.new()
assert ops.wm.tool_transform_points() == {'FINISHED'}
assert wm.tool() == "TRANSFORM_POINTS"
toggle()
assert wm.tool() == "SCULPT", wm.tool()
toggle()
assert wm.tool() == "TRANSFORM_POINTS", ("back to the tool before", wm.tool())

# From the Select tool, and back.
ops.wm.tool_select()
toggle()
assert wm.tool() == "SCULPT"
toggle()
assert wm.tool() == "SELECT"

# Sculpt picked from the tool bar: it goes back to the tool before the toggle last went in from.
ops.wm.tool_cursor()
toggle()
toggle()
assert wm.tool() == "CURSOR"
ops.wm.tool_sculpt()
toggle()
assert wm.tool() == "CURSOR", wm.tool()

print("sculpt toggle: ok")
