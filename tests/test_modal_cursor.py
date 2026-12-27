"""The cursor while a modal holds the mouse, as Transform and number fields hold it: G shows four arrows and R
and S hide it, drawing a dashed line from the pivot with two arrows at the mouse; all three ask the app to wrap
the cursor round inside the viewport (Continuous Grab), the move going on past its edge; a cancel lets go. A number
field's scrub hides the cursor and shows it again where the drag would have taken it, kept inside the field.

Run with:  OpenAnimate --background --python tests/test_modal_cursor.py
"""

import oanim

_oanim = oanim._oanim
layers = oanim.data.layers
ops = oanim.ops
OK = {'FINISHED'}
oanim.data.document.frame_current = 0


def near(a, b, eps=2e-3):
    return len(a) == len(b) and all(abs(x - y) < eps for x, y in zip(a, b))


class Push(oanim.types.Operator):
    """An undo step of the document as it is."""
    idname = "test.push"
    label = "Push"

    def execute(self, context):
        layers.active.name = layers.active.name
        return {"FINISHED"}


oanim.utils.register_class(Push)


def points():
    return [tuple(p[:2]) for p in layers.active.points]


# --- Where a wrapped cursor goes: round to the other side, two pixels clear of each edge ------------------------------
wrap = _oanim.cursor_wrap
assert wrap(50.0, 0.0, 100.0) == 50.0
assert abs(wrap(-5.0, 0.0, 100.0) - 91.0) < 1e-4, wrap(-5.0, 0.0, 100.0)
assert abs(wrap(103.0, 0.0, 100.0) - 7.0) < 1e-4, wrap(103.0, 0.0, 100.0)
assert abs(wrap(1.0, 0.0, 100.0) - 97.0) < 1e-4, "on the edge itself it goes round too"
assert abs(wrap(250.0, 0.0, 100.0) - 58.0) < 1e-4, "past more than a whole width"
for v in (-1000.0, -3.0, 0.0, 2.0, 98.0, 99.5, 1000.0):
    assert 2.0 <= wrap(v, 0.0, 100.0) <= 98.0, v

# --- G, R and S on points ---------------------------------------------------------------------------------------------
SHAPE = [(-1.0, -0.5), (1.0, -0.5), (1.0, 0.5), (-1.0, 0.5)]
layer = layers.active
layer.add_curve(SHAPE)
layer.select_points(list(range(len(SHAPE))))
assert ops.test.push() == OK
VIEW = (0.0, 0.0, 800.0, 600.0)

# G: the four arrows (shown, not hidden), wrapping in the viewport; nothing drawn for it; the mouse past the
# viewport's edge (as the wrap gives it) moves the points on.
frames = _oanim.modal_cursor("G", [(400.0, 300.0), (450.0, 300.0), (900.0, 300.0), (1500.0, 300.0)], False)
assert all(f["grab"] == 0 and f["running"] for f in frames), frames
assert all(near(f["box"], VIEW) for f in frames), frames
assert all(f["drawn"] == 0 for f in frames), "G draws no line"
assert near(points()[0], (-1.0 + 11.0, -0.5)), ("eleven units on, past the viewport", points())
assert ops.ed.undo() == OK and near(points()[0], (-1.0, -0.5))

# R and S: hidden, the dashed line and arrows drawn, wrapping too.
for kind in ("R", "S"):
    frames = _oanim.modal_cursor(kind, [(500.0, 300.0), (500.0, 250.0), (560.0, 240.0)], False)
    assert all(f["grab"] == 1 for f in frames), (kind, frames)
    assert all(f["drawn"] > 0 for f in frames[1:]), (kind, "the helpline", frames)
    assert ops.ed.undo() == OK and near(points()[0], (-1.0, -0.5)), kind

# Cancelled: let go the frame after, nothing moved.
frames = _oanim.modal_cursor("G", [(400.0, 300.0), (470.0, 330.0)], True)
assert frames[1]["grab"] == 0 and frames[-1]["grab"] == -1 and not frames[-1]["running"], frames
assert near(points()[0], (-1.0, -0.5)), points()

# --- A number field's scrub ---------------------------------------------------------------------------------------------
number_type = _oanim.number_type
X, Y = 100.0, 18.0
# Dragged right further than the field: back at its right end, a little in.
frames = number_type(1.0, [(X, Y, False, "", False), (X, Y, True, "", False), (X + 10, Y, True, "", False),
                           (X + 400, Y, True, "", False), (X + 400, Y, False, "", False), (X + 400, Y, False, "", False)])
assert frames[3]["grab"], ("scrubbing holds the mouse", frames[3])
lo_x, lo_y, hi_x, hi_y = frames[-1]["box"]
back = frames[-1]["back"]
assert not frames[-1]["grab"]
assert abs(back[0] - (hi_x - 4.0)) < 1e-3 and lo_y <= back[1] <= hi_y, ("kept inside the field", back, frames[-1]["box"])
# A short drag left: where the drag took it.
frames = number_type(1.0, [(X, Y, False, "", False), (X, Y, True, "", False), (X - 6, Y, True, "", False),
                           (X - 20, Y, True, "", False), (X - 20, Y, False, "", False), (X - 20, Y, False, "", False)])
assert abs(frames[-1]["back"][0] - (X - 20)) < 1e-3, ("where the drag went, not the press", frames[-1]["back"])

print("modal cursor OK")
