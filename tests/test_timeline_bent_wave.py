"""A stretch whose motion path bends between its keys (path handles of their own at either end, or control points in
it) gets a wave between its keys in the timeline, in place of the tick under a key: grey (Bent Path), the picked keys' orange with both
its keys picked, a light teal on a picked stretch of the path, starting after its first key's hold. Step stretches never wave. Too short for a wave, one small bump.

Run with:  OpenAnimate --background --python tests/test_timeline_bent_wave.py
"""

import os

import _oanim
import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops


def mover(keys):
    ops.layer.new()
    lay = layers.active
    lay.add_curve([(0.0, 0.0), (0.1, 0.0)])
    lay.key_whole_drawing = False
    doc.frame_current = 0
    lay.location_x, lay.location_y = -5.0, -5.0
    for other in layers:
        other.selected = other.id == lay.id
    layers.active = lay
    for f, (x, y) in sorted(keys.items()):
        assert ops.anim.motion_path_move(frame=str(f), x=str(x), y=str(y), layer=str(lay.id)) == {'FINISHED'}
        lay.keyframe_set("position", f, interp="LINEAR")
    return lay


def bents(lay):
    return [tuple(b) for b in _oanim.layers_bent_stretches([lay.id])]


doc.auto_key = False
doc.motion_paths = True
doc.path_before, doc.path_after = 60, 60
assert ops.wm.tool_motion_path() == {'FINISHED'}

ball = mover({10: (0.0, 0.0), 20: (2.0, 0.0), 30: (4.0, 1.0), 40: (6.0, 0.0), 50: (8.0, 2.0)})
# --- new keys are corners: nothing bends
assert bents(ball) == [], bents(ball)

# --- control points bend their own stretch only
assert ops.anim.motion_path_control_add(frame="15", layer=str(ball.id)) == {'FINISHED'}
assert bents(ball) == [(10, 10, 20, False)], bents(ball)

# --- path handles of its own bend both stretches either side of a key
ball.keyframe_set("position", 30, use_handles=True)
ball.keyframe_set("position", 30, path_handles="ALIGNED")
assert bents(ball) == [(10, 10, 20, False), (20, 20, 30, False), (30, 30, 40, False)], bents(ball)
# Auto handles (Use Handles on but none of its own) bend nothing: 30 to 40 straight again. 20 to 30 still bends, by
# the out handle 20 was given when the control point split 10 to 20, which now shapes it (Use Handles is the stretch's)
ball.keyframe_set("position", 30, path_handles="AUTO")
assert bents(ball) == [(10, 10, 20, False), (20, 20, 30, False)], bents(ball)
ball.keyframe_set("position", 30, path_handles="ALIGNED")

# --- a Step stretch jumps: no wave even with handles of its own at its start
ball.keyframe_set("position", 40, use_handles=True)
ball.keyframe_set("position", 40, path_handles="ALIGNED")
assert (40, 40, 50, False) in bents(ball), bents(ball)
ball.keyframe_set("position", 50, interp="STEP")
assert [b for b in bents(ball) if b[0] == 40] == [], bents(ball)

# --- the wave starts after its first key's hold
ball.keyframe_set("position", 20, hold=3)
assert (20, 23, 30, False) in bents(ball), bents(ball)

# --- marked selected with both its keys picked, and only then
assert ops.anim.keys_deselect_all() == {'FINISHED'}
assert ops.anim.keys_select(frame_start=10, frame_end=20) == {'FINISHED'}
got = {(b[0], b[2]): b[3] for b in bents(ball)}
assert got[(10, 20)] is True and got[(20, 30)] is False and got[(30, 40)] is False, got
assert ops.anim.keys_deselect_all() == {'FINISHED'}


def waves():
    """The ball's position row's waves as the timeline colours them: {(from, to): look}."""
    for i, row in enumerate(oanim.wm.timeline_row_details(as_shown=True)):
        if row["stretch_pickable"] and row["waves"]:
            return i, {(w[0], w[1]): w[2] for w in row["waves"]}
    raise AssertionError("no row with waves")


# --- the timeline's look: grey, orange with both keys picked, light teal on a picked stretch (winning over keys)
for fold in ("layer:", "props:"):
    oanim.wm.set_ui_open("Timeline/" + fold + str(ball.id), True)  # open: its Position row shows
ops.anim.motion_path_select(none="1")  # the control point added is picked: its stretch would be shaded
doc.frame_current = 5  # before the first key: no stretch shaded for the playhead
ball_row, looks = waves()
assert set(looks.values()) == {"PLAIN"}, looks
assert ops.anim.keys_select(frame_start=10, frame_end=20) == {'FINISHED'}
looks = waves()[1]
assert looks[(10, 20)] == "KEYS" and looks[(20, 30)] == "PLAIN", looks
assert ops.anim.keys_deselect_all() == {'FINISHED'}
assert oanim.wm.timeline_row_alt_click(ball_row, 25)
looks = waves()[1]
assert looks[(20, 30)] == "STRETCH" and looks[(10, 20)] == "PLAIN" and looks[(30, 40)] == "PLAIN", looks
assert oanim.wm.timeline_row_alt_click(ball_row, 15, shift=True)
looks = waves()[1]
assert looks[(10, 20)] == "STRETCH" and looks[(20, 30)] == "STRETCH", looks
ops.anim.motion_path_select(none="1")
assert set(waves()[1].values()) == {"PLAIN"}, waves()

# --- only traced places wave: opacity keys with handles have no path
assert all(b[0] in (10, 20, 30) for b in bents(ball))

# --- the wave's shape: 3 px high and a wave every 11 px for keys 4 px from middle to top, starting on the middle
pts = _oanim.timeline_bent_wave_points(100.0, 200.0, 50.0, 4.0)
assert len(pts) > 20, len(pts)
assert abs(pts[0][0] - 100.0) < 1e-4 and abs(pts[-1][0] - 200.0) < 1e-4
assert abs(pts[0][1] - 50.0) < 1e-4, pts[0]
ys = [p[1] for p in pts]
assert 2.9 < max(ys) - 50.0 <= 3.0001 and 2.9 < 50.0 - min(ys) <= 3.0001, (min(ys), max(ys))
# a whole wave later it is back on the middle, going the same way
x_back = 100.0 + 11.0
near = min(pts, key=lambda p: abs(p[0] - x_back))
assert abs(near[1] - 50.0) < 0.6, near
# too short for a wave: one bump up in the middle, its ends a hair below
bump = _oanim.timeline_bent_wave_points(100.0, 108.0, 50.0, 4.0)
assert len(bump) >= 3
mid = bump[len(bump) // 2]
assert abs(mid[0] - 104.0) < 0.6 and mid[1] < 49.5, mid
assert bump[0][1] > 50.0 and bump[-1][1] > 50.0
# nothing where there is no room at all
assert _oanim.timeline_bent_wave_points(100.0, 100.0, 50.0, 4.0) == []

# --- keys of one value whose path bends between them move: no hold bar there, only the wave
still = mover({60: (1.0, 1.0)})
doc.frame_current = 70
still.keyframe_insert("position", 70)
assert [tuple(s) for s in _oanim.timeline_hold_spans()] == [(60, 70)], _oanim.timeline_hold_spans()
assert bents(still) == [], bents(still)
assert ops.anim.motion_path_control_add(frame="65", layer=str(still.id)) == {'FINISHED'}
assert bents(still) == [(60, 60, 70, False)], bents(still)
assert [tuple(s) for s in _oanim.timeline_hold_spans()] == [], _oanim.timeline_hold_spans()

# --- the colour, and no tick left
for name in ("timeline.key.bent_path", "timeline.key.bent_path_picked", "timeline.path.stretch",
             "timeline.path.stretch_other", "timeline.key_header.path", "timeline.key_header.path_hover",
             "timeline.key_header.path_curve", "timeline.key_header.path_text"):
    assert _oanim.theme_color(name) is not None, name
# orange with its keys picked: the picked keys' own colour unless a theme says otherwise
assert _oanim.theme_color("timeline.key.bent_path_keys") == _oanim.theme_color("timeline.key.selected")
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "editors", "timeline.cc"),
           encoding="utf-8").read()
assert "TimelineKeyPathHandles" not in src and "sum.bent" not in src
assert "path_pick_col(0x" not in src, "motion path teals come from the theme"

# A Summary gathering the same stretch from several rows (one drawing bent 0-5, another 0-6 and
# 6-9) draws each part once, or the copies' soft edges stack into a heavier line than the rows'. As (index, from, to).
pieces = _oanim.timeline_wave_pieces([(0, 50, 0), (0, 60, 0), (60, 90, 0)])
assert [(i, round(a), round(b)) for i, a, b in pieces] == [(0, 0, 50), (1, 50, 60), (2, 60, 90)], (
    "the earliest drawn whole, the longer one only past it", pieces)
assert len(_oanim.timeline_wave_pieces([(10, 40, 0), (10, 40, 0)])) == 1, "the same wave twice is drawn once"
pieces = _oanim.timeline_wave_pieces([(0, 100, 0), (20, 40, 2)])
assert [(i, round(a), round(b)) for i, a, b in pieces] == [(1, 20, 40), (0, 0, 20), (0, 40, 100)], (
    "a picked stretch wins where they overlap, the grey one cut round it", pieces)
assert _oanim.timeline_wave_pieces([(0, 10, 0), (20, 30, 0)]) == [(0, 0.0, 10.0), (1, 20.0, 30.0)], "apart: both whole"

print("timeline bent wave ok")
