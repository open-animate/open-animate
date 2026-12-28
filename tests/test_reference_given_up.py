"""A number of a live copy changed and put back before the change is recorded (dragged in Properties, then Esc or a right click)
follows its original on, as before it. One kept is the copy's own, and what was its own already stays so.

Run with:  OpenAnimate --background --python tests/test_reference_given_up.py
"""
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def scene(group):
    """Art, or a group of it, moving on frame 20, and Copy, its live copy."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key = True
    doc.frame_current = 0
    assert ops.layer.new() == DONE
    layers.active.add_curve([(0, 0), (.4, 0), (.4, .4), (0, .4)], closed=True, fill=True)
    if group:
        assert ops.layer.group() == DONE
    layers.active.name = "Art"
    for frame, x in ((1, -1.), (20, .5)):
        doc.frame_current = frame
        art = named("Art")
        art.location_x, art.rotation, art.scale_x, art.opacity = x, 10 * x, 1.5 + x / 4, .7 + x / 5
    doc.frame_current = 1
    layers.active = named("Art")
    assert ops.layer.make_reference() == DONE
    layers.active.name = "Copy"


def own():
    return sorted(named("Copy").reference_overrides()["channels"])


def values(name):
    l = named(name)
    return [round(v, 4) for v in (l.location_x, l.location_y, l.rotation, l.scale_x, l.opacity)]


def drag(field, by):
    """A number dragged, the app reading it between as it does every frame; what it was."""
    was = getattr(named("Copy"), field)
    for t in (.3, .7, 1.):
        setattr(named("Copy"), field, was + by * t)
        assert own(), field
    return was


FIELDS = {"location_x": "position", "location_y": "position", "rotation": "rotation", "scale_x": "scale", "opacity": "opacity"}
for group in (False, True):
    for field, channel in FIELDS.items():
        what = (group, field)
        # --- Given up: it follows on, on this frame and on the others, and when the original is changed ------------------------
        scene(group)
        setattr(named("Copy"), field, drag(field, .2))
        assert own() == [], (what, own())
        for frame in (20, 10, 1):
            doc.frame_current = frame
            assert values("Copy") == values("Art"), (what, frame, values("Copy"), values("Art"))
        doc.frame_current = 20
        setattr(named("Art"), field, .35)
        doc.frame_current = 1
        doc.frame_current = 20
        assert values("Copy") == values("Art") and own() == [], (what, "the original changed")

        # --- Kept: its own, and still when another change of it is given up -------------------------------------------------------
        doc.frame_current = 1
        kept = drag(field, .2) + .2
        doc.frame_current = 20
        doc.frame_current = 1
        assert own() == [channel] and abs(getattr(named("Copy"), field) - kept) < 1e-4, (what, own())
        setattr(named("Copy"), field, drag(field, .1))
        assert own() == [channel], (what, own())
        doc.frame_current = 20
        doc.frame_current = 1
        assert own() == [channel] and abs(getattr(named("Copy"), field) - kept) < 1e-4, (what, own())

# --- One recorded, not keyed, and set to what the original has in a later edit stays its own ------------------------------------------
scene(False)
doc.auto_key = False
before = named("Copy").opacity
named("Copy").opacity = .2
doc.frame_current = 2
doc.frame_current = 1
named("Copy").opacity = before
assert own() == ["opacity"]

print("test_reference_given_up: OK")
