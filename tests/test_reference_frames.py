"""A live copy of a frame-by-frame layer: what it changed holds for every drawing of its original, on the frames it shows it.
Broken, or its original deleted, it shows on every frame what it showed; pushed, its original shows the same; and Remove Unused
Changes keeps what another drawing than the one shown still has.

Run with:  OpenAnimate --background --python tests/test_reference_frames.py
"""
import math
import os
import tempfile

import oanim

ops, wm, layers, doc = oanim.ops, oanim.wm, oanim.data.layers, oanim.data.document
DONE, NO = {"FINISHED"}, {"CANCELLED"}
RED, BLUE = (.9, .2, .1, 1.), (0., 0., 1., 1.)
FRAMES = range(0, 16)
path = os.path.join(tempfile.mkdtemp(prefix="oanim_copy_frames_"), "scene.oanim")


def named(name):
    return next(l for l in layers.all() if l.name == name)


def only(name):
    ops.layer.select_none()
    layers.active = named(name)
    named(name).selected = True


def go(frame):
    doc.frame_current = frame


def square(x):
    return [(x, 0.), (x + .5, 0.), (x + .5, .5), (x, .5)]


def draw(name, x):
    """A drawing on frames 0, 6 and 12, each further along."""
    for i, frame in enumerate((0, 6, 12)):
        go(frame)
        only(name)
        if frame and len(named(name).drawings) <= i:
            assert ops.fbf.drawing_new(mode="BLANK") == DONE
        named(name).add_curve(square(x + i * .2), closed=True, fill=True)
        named(name).set_shape_style(0, fill=RED, has_outline=True, line=(0, 0, 0, 1), line_width=.02)
    go(0)


def scene():
    """Art, a frame-by-frame drawing, and Copy, its live copy with its points unlocked."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key = True
    doc.auto_freeze_keys = False
    go(0)
    assert ops.layer.new_fbf_vector() == DONE
    layers.active.name = "Art"
    draw("Art", -.8)
    copy()


def copy():
    only("Art")
    assert ops.layer.make_reference() == DONE
    layers.active.name = "Copy"
    only("Copy")
    assert ops.layer.reference_set(edit_points="1") == DONE


def film(name):
    """What a layer shows on each frame: its points, handles and colour."""
    out, now = [], doc.frame_current
    for frame in FRAMES:
        go(frame)
        l = named(name)
        s = l.shape_style(0)
        numbers = [v for p in l.shown()[0] for v in p[:2]] + list(s["fill"]) + [s["line_width"]]
        for _, handle_in, handle_out in l.curve_handles(0):
            numbers += list(handle_in) + list(handle_out)
        out.append(numbers)
    go(now)
    return out


def off(a, b):
    """The frames two films differ on."""
    return [f for f, x, y in zip(FRAMES, a, b)
            if len(x) != len(y) or max(math.fabs(p - q) for p, q in zip(x, y)) > 2e-3]


def move(at, x=-1.2):
    go(at)
    only("Copy")
    named("Copy").set_point(0, (x, -.6))
    go(0)


def turn(at):
    go(at)
    only("Copy")
    named("Copy").move_handle(0, 1, "OUT", (-.1 - at / 50, .4))
    go(0)


def recolour(at):
    go(at)
    named("Copy").set_shape_style(0, fill=BLUE, line_width=.06)
    go(0)


def swap(at):
    go(at)
    only("Copy")
    assert ops.layer.reference_swap_color(**{"from": ",".join(map(str, RED)), "to": ",".join(map(str, BLUE))}) == DONE
    go(0)


# (what is changed, how many drawings more it takes to show it: a point moved over the frames a drawing is held on.)
CHANGES = [([(move, 0)], 0), ([(move, 6)], 5), ([(move, 3)], 3), ([(move, 0), (lambda at: move(at, -.9), 9)], 8), ([(turn, 0)], 0),
           ([(turn, 6)], 5), ([(recolour, 6)], 0), ([(swap, 0)], 0)]

# --- Broken, or the original deleted, on any frame: it shows what it showed, once saved and opened again too -----------------------
for changes, more in CHANGES:
    for at in (0, 6, 8):
        for how in ("break", "delete"):
            what = ([(c.__name__, f) for c, f in changes], at, how)
            scene()
            for change, frame in changes:
                change(frame)
            before, art = film("Copy"), film("Art")
            assert off(before, art), what
            go(at)
            only("Copy" if how == "break" else "Art")
            assert (ops.layer.break_reference() if how == "break" else ops.layer.delete()) == DONE
            assert named("Copy").reference_source is None, what
            assert not off(before, film("Copy")), (what, off(before, film("Copy")))
            assert len(named("Copy").drawings) == 3 + more, (what, len(named("Copy").drawings))
            if how == "break":
                assert not off(art, film("Art")) and len(named("Art").drawings) == 3, what
            assert ops.wm.save_as_mainfile(filepath=path) == DONE
            assert ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
            assert not off(before, film("Copy")), (what, "opened again", off(before, film("Copy")))

# --- Undone and redone ----------------------------------------------------------------------------------------------------------
scene()
move(6)
before = film("Copy")
go(6)
only("Copy")
assert ops.layer.break_reference() == DONE
ops.ed.undo()
assert named("Copy").reference_source and not off(before, film("Copy")) and len(named("Art").drawings) == 3
ops.ed.redo()
assert named("Copy").reference_source is None and not off(before, film("Copy")) and len(named("Copy").drawings) == 8

# --- A drawing shown twice, a point moved between: each time as it was -------------------------------------------------------------
scene()
go(12)
only("Art")
assert ops.fbf.drawing_place(drawing="1", frame="12") == DONE
move(12)
before = film("Copy")
only("Copy")
assert ops.layer.break_reference() == DONE
assert not off(before, film("Copy")), off(before, film("Copy"))

# --- Pushed: the original shows what the copy showed, and the copy goes on showing it -----------------------------------------------
for changes, more in CHANGES:
    for at in (0, 6):
        what = ([(c.__name__, f) for c, f in changes], at)
        scene()
        for change, frame in changes:
            change(frame)
        before, art = film("Copy"), film("Art")
        go(at)
        only("Copy")
        assert ops.layer.reference_apply(kind="ALL") == DONE
        assert not off(before, film("Copy")), (what, off(before, film("Copy")))
        assert not off(before, film("Art")), (what, off(before, film("Art")))
        own = named("Copy").reference_overrides()
        assert not own["points"] and not own["looks"], (what, own)
        assert len(named("Art").drawings) == 3 + more, (what, len(named("Art").drawings))
        ops.ed.undo()
        assert not off(before, film("Copy")) and not off(art, film("Art")), (what, "undone")

# --- Pushed to a layer of a frame-by-frame group: the drawings its points move over are the group's, its other layer as it was -------
assert ops.wm.read_homefile(confirmed="1") == DONE
doc.auto_key = True
go(0)
assert ops.layer.new_fbf_group() == DONE
group = layers.active.id
for name, x in (("Art", -.8), ("Beside", .3)):
    only(next(l.name for l in layers.all() if l.id == group))
    assert ops.layer.new_fbf_vector() == DONE
    layers.active.name = name
    if named(name).parent is None or named(name).parent.id != group:
        assert ops.layer.move_to_group(group=str(group)) == DONE
    draw(name, x)
copy()
assert named("Copy").parent is None or named("Copy").parent.id != group
move(6)
before, beside, art = film("Copy"), film("Beside"), film("Art")
go(6)
only("Copy")
assert ops.layer.reference_apply(kind="POINTS") == DONE
assert not off(before, film("Copy")) and not off(before, film("Art")), (off(before, film("Copy")), off(before, film("Art")))
assert not off(beside, film("Beside")), off(beside, film("Beside"))
assert next(len(l.drawings) for l in layers.all() if l.id == group) == 8
# (Broken instead, the drawings more are its own.)
ops.ed.undo()
assert not off(art, film("Art"))
go(6)
only("Copy")
assert ops.layer.break_reference() == DONE
assert not off(before, film("Copy")), off(before, film("Copy"))
assert next(len(l.drawings) for l in layers.all() if l.id == group) == 3 and not off(beside, film("Beside"))

# --- A Cycle goes on past its last key, to the end of the animation, its drawings by turns ------------------------------------------------
for how in ("break", "delete", "push"):
    for end, stops in ((15, 15), (9, 12)):
        scene()
        doc.frame_end = end
        ops.anim.keys_deselect_all()
        assert ops.anim.keys_interpolation_set(interp="LINEAR", hold="0", interval="1") == DONE
        only("Copy")
        move(2, -.9)
        move(4)
        ops.anim.keys_deselect_all()
        assert ops.anim.keys_select(layers=str(layers.active.id), frame_start="4", frame_end="4") == DONE
        assert ops.anim.keys_interpolation_set(interp="CYCLE") == DONE
        ops.anim.keys_deselect_all()
        before = film("Copy")
        only("Art" if how == "delete" else "Copy")
        done = {"break": ops.layer.break_reference, "delete": ops.layer.delete}.get(how, lambda: ops.layer.reference_apply(kind="ALL"))
        assert done() == DONE
        said = wm.banner_report()[3]
        name = "Art" if how == "push" else "Copy"
        differ = off(before, film(name))
        # (As far as its last drawing starts, where that is past the animation's end.)
        assert not [f for f in differ if f <= stops], (how, end, differ)
        assert "Cycle goes on to frame %d " % stops in said, (how, end, said)
        # Four places on each of its three drawings: none more for going round again.
        assert len(named(name).drawings) <= 12, (how, end, len(named(name).drawings))

# --- In a frame-by-frame group, where no drawing has to be added: it shows its drawing at once, with no frame changed, and what is drawn on
# it then joins that drawing -------------------------------------------------------------------------------------------------------------
for grouped in (True, False):
    for acted in (False, True):
        for at in (0, 7):
            for how in ("break", "delete"):
                what = (grouped, acted, at, how)
                scene()
                if grouped:
                    only("Copy")
                    assert ops.layer.delete() == DONE
                    ops.layer.select_none()
                    assert ops.layer.new_fbf_group() == DONE
                    layers.active.name = "Page"
                    only("Art")
                    assert ops.layer.move_to_group(group=str(named("Page").id)) == DONE
                    copy()
                if acted:
                    assert ops.layer.new_bone() == DONE
                    layers.active.name = "Rig"
                    only("Page" if grouped else "Art")
                    assert ops.layer.move_to_group(group=str(named("Rig").id)) == DONE
                    if not grouped:
                        only("Copy")
                        assert ops.layer.move_to_group(group=str(named("Rig").id)) == DONE
                    only("Rig")
                    assert ops.armature.bone_add(name="Lever", head_x="0", head_y="0", tail_x="0.5", tail_y="0", parent="") == DONE
                    named("Rig").select_bone("Lever")
                    assert ops.anim.action_new(name="Wave") == DONE
                    move(9)
                    only("Rig")
                    assert ops.anim.action_set(name="") == DONE
                else:
                    ops.anim.keys_deselect_all()
                    assert ops.anim.keys_interpolation_set(interp="STEP") == DONE
                    move(6)
                    ops.anim.keys_deselect_all()
                    assert ops.anim.keys_interpolation_set(interp="LINEAR") == DONE
                go(at)
                shown = named("Copy").shown()[0]
                only("Art" if how == "delete" else "Copy")
                assert (ops.layer.delete() if how == "delete" else ops.layer.break_reference()) == DONE
                now = named("Copy").shown()[0]
                assert len(now) == len(shown) == 4, (what, len(now))
                assert max(math.dist(p[:2], q[:2]) for p, q in zip(shown, now)) < 1e-4, what
                more = len(named("Copy").drawings)
                only("Copy")
                named("Copy").add_curve(square(.9), closed=True, fill=True)
                ops.layer.select_none()
                assert named("Copy").shape_count == 2 and len(named("Copy").drawings) == more, what
                go(at + 1)
                assert named("Copy").shape_count == 2, what

# --- An action playing by its own Frame picks the drawing from frame 6 on: a point moved on the main timeline is where it was on that one
# too; moved in the action before its first drawing, on the main timeline's. Moved while the action holds one drawing, it is said ------
for grouped in (False, True):
    for how in ("break", "delete", "push"):
        for moved in ("as it picks", "in the action", "as it holds"):
            what = (grouped, how, moved)
            scene()
            only("Copy")
            assert ops.layer.delete() == DONE
            if grouped:
                ops.layer.select_none()
                assert ops.layer.new_fbf_group() == DONE
                layers.active.name = "Page"
                only("Art")
                assert ops.layer.move_to_group(group=str(named("Page").id)) == DONE
            ops.layer.select_none()
            assert ops.layer.new_bone() == DONE
            layers.active.name = "Rig"
            only("Page" if grouped else "Art")
            assert ops.layer.move_to_group(group=str(named("Rig").id)) == DONE
            copy()
            ops.anim.keys_deselect_all()
            assert ops.anim.keys_interpolation_set(interp="STEP") == DONE
            only("Rig")
            assert ops.anim.action_new(name="Wave") == DONE
            go(5)
            only("Art")
            assert ops.fbf.drawing_new(mode="BLANK") == DONE
            named("Art").add_curve(square(1.5), closed=True, fill=True)
            if moved == "in the action":
                go(2)
                only("Copy")
                x, y = named("Copy").shown()[0][1][:2]
                named("Copy").set_point(1, (x + .3, y))
            only("Rig")
            assert ops.anim.action_set(name="") == DONE
            plays = {"name": "Wave", "layer": str(named("Rig").id)}
            go(6)
            assert ops.anim.action_play_set(frame="3" if moved == "in the action" else "5", **plays) == DONE
            if moved != "in the action":
                go(9 if moved == "as it holds" else 6)
                only("Copy")
                x, y = named("Copy").shown()[0][0][:2]
                named("Copy").set_point(0, (x - .3, y))
            go(0)
            was = film("Copy")
            assert off(was, film("Art")), (what, "moved")
            assert (was[6][0] > 1) == (moved != "in the action"), (what, "the action's drawing shows")
            go(8)
            only("Art" if how == "delete" else "Copy")
            done = {"break": ops.layer.break_reference, "delete": ops.layer.delete}.get(how)
            assert (done() if done else ops.layer.reference_apply(kind="ALL")) == DONE
            said = wm.banner_report()[3]
            now = film("Art" if how == "push" else "Copy")
            if moved == "as it holds":
                assert "while an action holds a drawing" in said, (what, said)
                assert off(was, now) == [6, 7, 8], (what, off(was, now))
            else:
                assert not off(was, now), (what, off(was, now))
                assert ("while an action holds" in said) == (moved == "in the action"), (what, said)

# --- Moved in an action a bone plays, which no drawing can take on the main timeline, whether or not the action has a drawing of its
# own: the push leaves the copy its change, and what is broken says so, the action open as it is done or not -----------------------------
def lever(own_drawing):
    scene()
    assert ops.layer.new_bone() == DONE
    rig = layers.active.id
    layers.active.name = "Rig"
    assert ops.armature.bone_add(name="Lever", head_x="0", head_y="0", tail_x="0.5", tail_y="0", parent="") == DONE
    for name in ("Art", "Copy"):
        only(name)
        assert ops.layer.move_to_group(group=str(rig)) == DONE
    only("Rig")
    named("Rig").select_bone("Lever")
    assert ops.anim.action_new(name="Lever") == DONE
    go(10)
    named("Rig").bone_set("Lever", angle=1.)
    if own_drawing:
        only("Art")
        go(5)
        assert ops.fbf.drawing_new(mode="DUPLICATE") == DONE
    go(10)
    named("Copy").set_point(0, (-1.2, -.6))
    go(9)
    main_timeline()
    go(10)
    only("Rig")
    named("Rig").bone_set("Lever", angle=1.)
    go(0)


def main_timeline():
    if doc.action:
        only("Rig")
        assert ops.anim.action_set(name="") == DONE


for own_drawing in (False, True):
    for opened in (False, True):
        for how in ("push", "break", "delete"):
            what = (own_drawing, opened, how)
            lever(own_drawing)
            before, art = film("Copy"), film("Art")
            assert off(before, art), what
            if opened:
                only("Rig")
                assert ops.anim.action_set(name="Lever") == DONE
                inside = film("Copy")
            only("Art" if how == "delete" else "Copy")
            if how == "push":
                assert ops.layer.reference_apply(kind="ALL") == NO, what
                assert len(named("Copy").reference_overrides()["points"]) == 1, what
            else:
                assert (ops.layer.break_reference() if how == "break" else ops.layer.delete()) == DONE
            said = wm.banner_report()[3]
            assert "moved in actions" in said, (what, said)
            if opened and own_drawing:
                # (With drawings of its own it shows still while it is open.)
                assert not off(inside, film("Copy")), (what, off(inside, film("Copy")))
            main_timeline()
            if how == "push":
                assert not off(before, film("Copy")) and not off(art, film("Art")), (what, off(before, film("Copy")), off(art, film("Art")))

# --- Remove Unused Changes: what a drawing not shown has is used, what none has goes --------------------------------------------------
scene()
go(6)
only("Art")
wm.set_edit_mode("EDIT_FRAME_0")
named("Art").add_curve(square(.2), closed=True, fill=True)
go(6)
only("Copy")
named("Copy").set_shape_style(1, fill=BLUE)
named("Copy").set_point(4, (1.2, 1.))
go(0)
own = named("Copy").reference_overrides()
assert len(own["points"]) == 1 and len(own["looks"]) == 1, own
only("Copy")
assert ops.layer.reference_remove_unused() == NO
assert named("Copy").reference_overrides() == own
go(6)
only("Art")
assert ops.fbf.drawing_delete() == DONE
go(0)
only("Copy")
assert ops.layer.reference_remove_unused() == DONE
own = named("Copy").reference_overrides()
assert not own["points"] and not own["looks"], own

print("test_reference_frames: OK")
