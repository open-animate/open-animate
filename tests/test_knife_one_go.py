"""The Knife (K, the Vector menu) and Select Layer (the Select menu) are used for one go: picked, they come back to the
tool before after a click (Shift-click keeps them; Esc or right-click goes back). Neither is on the tool bar or in the
tool pie. With no layer active, the Select tool picks layers, as Select Layer did when it was the fallback.

The clicks themselves need a window (a private copy, over remote control): here, the operators and what the tool bar
does each frame.

Run with:  OpenAnimate --background --python tests/test_knife_one_go.py
"""

import oanim

wm, ops = oanim.wm, oanim.ops
doc, layers = oanim.data.document, oanim.data.layers


def frame():
    """What the viewport's tool bar does each frame."""
    wm.tool_follow_layer()


ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
ops.layer.new()
frame()

# --- The Knife: picked for one go, the tool before kept as the one in use ---------------------------------------------
assert ops.wm.tool_sculpt() == {'FINISHED'}
frame()
assert ops.mesh.knife() == {'FINISHED'}
frame()
assert wm.tool() == "KNIFE", wm.tool()
assert wm.tool_pie()["last"] == "SELECT", "the Knife isn't a change of tool: Sculpt is still the one in use"
# K again while it is on: still going back to Sculpt, not to the Knife.
assert ops.mesh.knife() == {'FINISHED'}
frame()
assert wm.tool() == "KNIFE"
# Another tool picked meanwhile ends it.
assert ops.wm.tool_pie_pick(slot="0") == {'FINISHED'}
frame()
assert wm.tool() == "SELECT"

# Setup frame only, as drawing tools are.
doc.frame_current = 5
assert ops.mesh.knife() == {'CANCELLED'}
assert wm.tool() == "SELECT"
doc.frame_current = 0

# --- Select Layer: for one go too, on any frame -----------------------------------------------------------------------
doc.frame_current = 5
assert ops.wm.tool_select_layer() == {'FINISHED'}
frame()
assert wm.tool() == "SELECT_LAYER"
doc.frame_current = 0
# Kept while another kind of layer becomes active (Shift-clicks picking more): it goes on, back to that kind's tool.
ops.layer.new_bone()
frame()
assert wm.tool() == "SELECT_LAYER", wm.tool()

# --- Neither can go in the tool pie ------------------------------------------------------------------------------------
for name in ("KNIFE", "SELECT_LAYER"):
    assert ops.wm.tool_pie_assign(slot="1", tool=name) == {'CANCELLED'}, name

# --- No layer active: Select picks layers (Select Layer was the fallback) ---------------------------------------------
assert ops.wm.tool_transform_layer() == {'FINISHED'}
frame()
while len(layers.all()):
    layers.active = layers.all()[0]
    assert ops.layer.delete() == {'FINISHED'}
frame()
assert layers.active is None
assert wm.tool() == "SELECT", wm.tool()

# The menus' operators: the Knife is mesh.knife, on K.
assert oanim.ops.mesh.knife.poll()
print("knife one go: OK")
