"""[ and ] size the active tool's brush a step smaller or larger: times 0.9 and 1/0.9, a pixel at least,
held to the tool's limits (the Draw tool's pens in the header's pixels, Sculpt's radius on vector and raster layers,
Annotate's thickness or its eraser's radius). A tool without a brush leaves them to the switch layers' [ ].

Run with:  OpenAnimate --background --python tests/test_brush_size_keys.py
"""

import oanim

wm = oanim.wm
ops = oanim.ops
doc = oanim.data.document


def close(a, b):
    return abs(a - b) < 1e-3


def press(key):
    return wm.event_simulate(key, area="Viewport")


# --- Sculpt on a vector layer: its radius in screen pixels.
assert ops.wm.tool_sculpt() == {'FINISHED'}
wm.set_sculpt(radius=60)
assert press("RIGHT_BRACKET"), "] runs over the viewport"
assert close(wm.sculpt_settings()["radius"], 60 / 0.9), wm.sculpt_settings()["radius"]
assert press("LEFT_BRACKET")
assert close(wm.sculpt_settings()["radius"], 60), "[ takes it back"
wm.set_sculpt(radius=5)
assert press("LEFT_BRACKET") and close(wm.sculpt_settings()["radius"], 4), "a small brush still moves a pixel"
wm.set_sculpt(radius=2.5)
assert press("LEFT_BRACKET") and close(wm.sculpt_settings()["radius"], 2), "held at its least, 2"
r = ops.brush.size_decrease()
assert r == {'CANCELLED'} and close(wm.sculpt_settings()["radius"], 2), ("at its least: nothing to do", r)
wm.set_sculpt(radius=990)
assert press("RIGHT_BRACKET") and close(wm.sculpt_settings()["radius"], 1000), "held at its most, 1000"
wm.set_sculpt(radius=60)
assert ops.brush.size_increase(scalar="2") == {'FINISHED'} and close(wm.sculpt_settings()["radius"], 120), "scalar="
assert ops.brush.size_increase(scalar="0.5") == {'CANCELLED'}, "an increase must grow it"
assert ops.brush.size_decrease(scalar="nan") == {'FINISHED'} and close(wm.sculpt_settings()["radius"], 108), "nan: the 0.9 step"

# --- The Draw tool: the header's Size, pixels of the document's height.
assert ops.wm.tool_draw() == {'FINISHED'}
px = doc.height * 0.5
width = wm.draw_settings()["line_width"]
assert press("RIGHT_BRACKET")
assert close(wm.draw_settings()["line_width"] * px, max(width * px / 0.9, width * px + 1)), (width, wm.draw_settings())
grown = wm.draw_settings()["line_width"] * px
assert press("LEFT_BRACKET")
assert close(wm.draw_settings()["line_width"] * px, max(1.0, min(grown * 0.9, grown - 1))), (grown, wm.draw_settings())

# --- Annotate: a note's thickness, or with Erase on the eraser's radius; its guides have no brush.
assert ops.wm.tool_annotate(mode="DRAW") == {'FINISHED'}
wm.set_annotate(thickness=3, erase=False, radius=20)
assert press("RIGHT_BRACKET") and close(wm.annotate_settings()["thickness"], 4), "3 grows by a pixel at least"
wm.set_annotate(erase=True)
assert press("RIGHT_BRACKET") and close(wm.annotate_settings()["radius"], 20 / 0.9), "the eraser's radius"
assert close(wm.annotate_settings()["thickness"], 4), "not the thickness"
assert ops.wm.tool_annotate(mode="GUIDE_LINE") == {'FINISHED'}
before = wm.annotate_settings()
assert ops.brush.size_increase() == {'CANCELLED'} and wm.annotate_settings() == before, "guides have no brush"

# --- A tool without a brush: [ and ] stay the switch layers' (Window), the brush operators refuse.
assert ops.wm.tool_select() == {'FINISHED'}
assert ops.brush.size_increase() == {'CANCELLED'}
assert ("Window", "layer.switch_next") in [(k, i) for k, i, _ in oanim.keymap.items()], "] still steps switches"

# --- Sculpt on a raster layer: the liquify brush's radius.
assert ops.layer.new_raster() == {'FINISHED'}
assert ops.wm.tool_sculpt() == {'FINISHED'}
wm.set_raster_sculpt(radius=60)
assert press("RIGHT_BRACKET") and close(wm.raster_sculpt_settings()["radius"], 60 / 0.9)

print("brush size keys: ok")
