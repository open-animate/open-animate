"""A live copy with changes of its own in an action an action bone plays: broken, its original deleted, pushed to its original or
reset to it, on any frame, it takes what it was given and not what the action adds on the frame shown.

Run with:  OpenAnimate --background --python tests/test_reference_action_bones.py
"""
import os
import tempfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
FRAMES = (0, 5, 10, 15)
path = os.path.join(tempfile.mkdtemp(prefix="oanim_action_"), "scene.oanim")


def by_id(i):
    return next(l for l in layers.all() if l.id == i)


def only(i):
    ops.layer.select_none()
    layers.active = by_id(i)
    by_id(i).selected = True


def go(frame):
    doc.frame_current = frame


def rigged(in_action, on_main=None, original=None):
    """A drawing and its live copy in a rig, what `in_action` does to the copy (and `original` to the drawing) keyed on frame 10 of
    the action the Lever plays as it turns, what `on_main` does on frame 10 of the main timeline, where the Lever turns too."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    go(0)
    doc.auto_key = True
    assert ops.layer.new_bone() == DONE
    rig = layers.active.id
    assert ops.armature.bone_add(name="Lever", head_x="0", head_y="0", tail_x="0.5", tail_y="0", parent="") == DONE
    ops.armature.select_none()
    assert ops.layer.new() == DONE
    art = layers.active.id
    by_id(art).add_curve([(0, 0), (.4, 0), (.4, .4), (0, .4)], closed=True, fill=True)
    if by_id(art).parent is None:
        only(art)
        assert ops.layer.move_to_group(group=str(rig)) == DONE
    only(art)
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    assert by_id(copy).parent.id == rig
    assert ops.layer.reference_set(edit_points="1") == DONE
    only(rig)
    by_id(rig).select_bone("Lever")
    assert ops.anim.action_new(name="Lever") == DONE
    go(10)
    by_id(rig).bone_set("Lever", angle=1.)
    in_action(by_id(copy))
    if original:
        original(by_id(art))
    go(9)
    assert ops.anim.action_set(name="") == DONE
    go(10)
    only(rig)
    by_id(rig).bone_set("Lever", angle=1.)
    if on_main:
        on_main(by_id(copy))
    go(0)
    return art, copy, rig


def shown(i):
    """What a layer shows on each frame: its place, turn and opacity, and its points and handles."""
    out = []
    for frame in FRAMES:
        go(frame)
        l = by_id(i)
        points, curves = l.shown()
        out.append([l.location_x, l.location_y, l.rotation, l.opacity] + [v for p in points for v in p] +
                   [v for places, _ in curves for place in places for end in place[1:3] for v in end])
    return out


def off(a, b):
    return max(abs(x - y) for one, other in zip(a, b) for x, y in zip(one, other))


# --- A point and a handle moved in the action, and some more on the main timeline ---
def point_moved(l):
    l.set_point(0, (-.7, .1))


def handle_turned(l):
    l.place_handle(0, 1, "OUT", (.6, .3), True)


def both(l):
    point_moved(l)
    handle_turned(l)


for change, on_main, original in ((both, None, None), (both, lambda l: l.set_point(0, (-.4, .5)), None),
                                  (both, None, lambda l: l.set_point(0, (.2, -.3))),
                                  (point_moved, lambda l: l.set_point(0, (-.4, .5)), lambda l: l.set_point(0, (.2, -.3)))):
    for way in ("broken", "original deleted", "pushed"):
        for frame in (0, 5, 10):
            art, copy, rig = rigged(change, on_main, original)
            was = shown(copy)
            assert off(was[:1], was[2:3]) > .3, was
            go(frame)
            only(art if way == "original deleted" else copy)
            assert (ops.layer.break_reference() if way == "broken" else ops.layer.delete() if way == "original deleted" else
                    ops.layer.reference_apply(kind="POINTS")) == DONE
            now = shown(copy)
            # (A handle turned in the action adds to its original's as a line does, near enough between its keys.)
            assert off(was, now) < .002, (way, frame, original is not None, off(was, now), was, now)
            if way == "pushed":
                assert off(shown(art), was) < .002, (frame, "the original too")
            assert ops.ed.undo() == DONE
            assert off(shown(copy), was) < 1e-5, (way, frame, "undone")

# --- Where it is, its turn and its opacity: pushed on any frame, the original goes as the copy did ---
def moved(l):
    l.location_x, l.rotation, l.opacity = .7, 30, .4


for on_main in (None, lambda l: setattr(l, "location_x", .9)):
    for frame in (0, 5, 10):
        art, copy, rig = rigged(moved, on_main)
        was, stood = shown(copy), shown(art)
        assert off(was[2:3], stood[2:3]) > .5, (was, stood)
        go(frame)
        only(copy)
        assert ops.layer.reference_apply(kind="CHANNELS") == DONE
        assert not by_id(copy).reference_overrides()["channels"]
        assert off(shown(copy), was) < 1e-4 and off(shown(art), was) < 1e-4, (frame, was, shown(copy), shown(art))
        assert ops.ed.undo() == DONE
        assert off(shown(copy), was) < 1e-5 and off(shown(art), stood) < 1e-5, (frame, "undone")

# --- Reset to its original, its keys in the action go too: it stands with it on every frame, opened again and the action visited ---
for reset in (lambda: ops.layer.reference_sync(path="position"), lambda: ops.layer.reference_revert(kind="CHANNELS")):
    for frame in (0, 5, 10):
        art, copy, rig = rigged(lambda l: setattr(l, "location_x", .7))
        was, stood = shown(copy), shown(art)
        assert off(was, stood) > .5, (was, stood)
        go(frame)
        only(copy)
        assert reset() == DONE
        assert off(shown(copy), stood) < 1e-5, (frame, stood, shown(copy))
        go(frame)
        assert ops.ed.undo() == DONE
        assert off(shown(copy), was) < 1e-5, (frame, "undone")
        go(frame)
        assert ops.ed.redo() == DONE
        assert off(shown(copy), stood) < 1e-5, (frame, "redone")
        for then in ("the action opened and left", "opened again"):
            if then == "opened again":
                assert ops.wm.save_copy(filepath=path) == DONE
                assert ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
            else:
                only(rig)
                assert ops.anim.action_set(name="Lever") == DONE
                go(10)
                assert abs(by_id(copy).location_x) < 1e-5, (frame, "in the action", by_id(copy).location_x)
                assert ops.anim.action_set(name="") == DONE
            assert off(shown(copy), stood) < 1e-5, (frame, then, stood, shown(copy))

# --- One that doesn't follow its original's animation keeps the setup shape it shows, broken on any frame
for original in (None, lambda l: (l.set_point(2, (.9, .9)), l.place_handle(0, 3, "OUT", (.5, .9), True))):
    for frame in (0, 5, 10):
        art, copy, rig = rigged(point_moved, None, lambda l: l.set_point(1, (.8, -.3)))
        go(10)
        original and original(by_id(art))
        go(0)
        only(copy)
        assert ops.layer.reference_set(follow_animation="0") == DONE
        was = shown(copy)
        go(frame)
        only(copy)
        assert ops.layer.break_reference() == DONE
        assert off(shown(copy), was) < .002, (frame, original is not None, was, shown(copy))
        # Nor does what the original was at on that frame become part of the copy's own rest.
        for later in (0, 10, 5, 0):
            go(later)
            assert off(shown(copy), was) < .002, (frame, later, original is not None, was, shown(copy))
            assert not list(by_id(copy).key_frames), (frame, later, original is not None, "keyed by itself")

print("reference action bones: ok")
