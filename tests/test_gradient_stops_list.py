"""The gradient's Stops list (editors/gradient_panel.cc): dragging a row moves its colour to
that place in the order (gradient.stop_move), the stops' places on the path and each span's blend staying where they
are; Reverse Stops runs the colours the other way with each span's blend mirrored; Duplicate Stop adds one of its colour
at the tick after it (before it for the last); a tick picks the stop before it, so the panel shows a stop and the blend
after it together. Each is one undo step; one that would change nothing, or names a stop not there, is refused.

Run with:  OpenAnimate --background --python tests/test_gradient_stops_list.py
"""

import oanim

ops, L = oanim.ops, oanim.data.layers
RED, GREEN, BLUE, CLEAR = "#ff0000ff", "#00ff00ff", "#0000ffff", "#ffffff00"


def scene():
    """Four stops red, green, blue, clear white along (-1, 0) to (1, 0), spans blended unevenly."""
    ops.wm.read_homefile(confirmed="1")
    assert ops.layer.new_gradient(x1="-1", y1="0", x2="1", y2="0", color1=RED, color2=CLEAR) == {'FINISHED'}
    g = L.active
    assert ops.gradient.stop_add(span="0") == {'FINISHED'}
    assert ops.gradient.stop_add(span="1") == {'FINISHED'}
    for i, c in ((1, GREEN), (2, BLUE)):
        assert ops.gradient.stop_set(stop=str(i), color=c) == {'FINISHED'}
    assert ops.gradient.span_set(span="0", midpoint="0.3", falloff="HARD") == {'FINISHED'}
    assert ops.gradient.span_set(span="2", midpoint="0.8", falloff="LINEAR") == {'FINISHED'}
    return g


def info(g):
    return g.gradient


def colors(g):
    return [tuple(round(v, 3) for v in s["color"]) for s in info(g)["stops"]]


def places(g):
    """Each stop's point and where it is, and each span's blend: what a colour move leaves alone."""
    pts = [(round(p[0], 5), round(p[1], 5)) for p in g.points]
    return [(s["point"], pts, round(s["midpoint"], 4), s["falloff"]) for s in info(g)["stops"]]


R, G_, B, W = (1.0, 0.0, 0.0, 1.0), (0.0, 1.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0), (1.0, 1.0, 1.0, 0.0)

# --- A colour dragged down the list: the others shift up one, places and blends stay ---------------------------------------
g = scene()
assert colors(g) == [R, G_, B, W], colors(g)
before = places(g)
assert ops.gradient.stop_move(stop="0", to="2") == {'FINISHED'}
assert colors(g) == [G_, B, R, W], colors(g)
assert places(g) == before, ("the stops' places and the spans' blends stay", places(g), before)
assert info(g)["active_stop"] == 2, "picked where it went"
ops.ed.undo()
assert colors(g) == [R, G_, B, W], ("one undo step", colors(g))
# Up the list.
assert ops.gradient.stop_move(stop="3", to="1") == {'FINISHED'}
assert colors(g) == [R, W, G_, B], colors(g)
assert places(g) == before, (places(g), before)
# Refused: where it is, past the end, no to=.
had = colors(g)
assert ops.gradient.stop_move(stop="1", to="1") == {'CANCELLED'}
assert ops.gradient.stop_move(stop="1", to="4") == {'CANCELLED'}
assert ops.gradient.stop_move(stop="-1", to="0") == {'CANCELLED'}
assert ops.gradient.stop_move(stop="1") == {'CANCELLED'}
assert colors(g) == had

# --- Reverse: colours end to end, each span's blend mirrored, the places kept -----------------------------------------------
g = scene()
pts_before = [p[:2] for p in places(g)]
blends = [(s["midpoint"], s["falloff"]) for s in info(g)["stops"]][:3]
ops.gradient.pick(stop="1")
assert ops.gradient.stops_reverse() == {'FINISHED'}
assert colors(g) == [W, B, G_, R], colors(g)
assert [p[:2] for p in places(g)] == pts_before
got = [(round(s["midpoint"], 4), s["falloff"]) for s in info(g)["stops"]][:3]
want = [(round(1.0 - m, 4), f) for m, f in reversed(blends)]
assert got == want, ("span i is span n-2-i turned round", got, want)
assert info(g)["active_stop"] == 2, "the picked colour stays picked"
# Twice is where it started, so the gradient looks the same at every place.
samples = [g.gradient_sample(x, 0.0)["color"] for x in (-0.9, -0.4, 0.1, 0.6)]
assert ops.gradient.stops_reverse() == {'FINISHED'}
assert colors(g) == [R, G_, B, W]
ops.gradient.stops_reverse()
assert [g.gradient_sample(x, 0.0)["color"] for x in (-0.9, -0.4, 0.1, 0.6)] == samples
ops.ed.undo()
ops.ed.undo()
ops.ed.undo()
assert colors(g) == [R, G_, B, W], ("each Reverse is one step", colors(g))

# --- Duplicate: its colour at the tick after it; the last stop's before it --------------------------------------------------
g = scene()
assert ops.gradient.stop_duplicate(stop="1") == {'FINISHED'}
assert colors(g) == [R, G_, G_, B, W], colors(g)
assert info(g)["active_stop"] == 2
g = scene()
assert ops.gradient.stop_duplicate(stop="3") == {'FINISHED'}
assert colors(g) == [R, G_, B, W, W], colors(g)
assert info(g)["active_stop"] == 3
assert ops.gradient.stop_duplicate(stop="9") == {'CANCELLED'}

# --- A tick picks the stop before it -----------------------------------------------------------------------------------------
g = scene()
ops.gradient.pick(stop="0")
assert ops.gradient.pick(span="2") == {'FINISHED'}
assert info(g)["active_stop"] == 2 and info(g)["active_span"] == 2, info(g)
ops.gradient.pick(stop="3")
assert info(g)["active_stop"] == 3 and info(g)["active_span"] == 2, ("the last stop: the span before it", info(g))

print("gradient stops list: ok")
