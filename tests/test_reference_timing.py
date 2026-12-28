"""What a live copy moves is timed as it was once it is the drawing's own (Break Reference, Push to Original, the original
deleted): Step, Bounce, a hold, on 2s, a Cycle. On the main timeline and in an action, whatever is set for new keys when it is
done, and where the original moves as well.

Run with:  OpenAnimate --background --python tests/test_reference_timing.py
"""
import math

import oanim

ops, wm, layers, doc = oanim.ops, oanim.wm, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
FRAMES = range(0, 25)
SQUARE = [(0., 0.), (.6, 0.), (.6, .6), (0., .6)]
LINEAR = dict(interp="LINEAR")


def named(name):
    return next(l for l in layers.all() if l.name == name)


def only(name):
    ops.layer.select_none()
    layers.active = named(name)
    named(name).selected = True


def go(frame):
    doc.frame_current = frame


def new_keys(**settings):
    ops.anim.keys_deselect_all()
    assert ops.anim.keys_interpolation_set(**{"hold": "0", "interval": "1", **settings}) == DONE


def loop_from(frame):
    """The copy's keys on `frame`, its last, made Cycles (new keys can't be)."""
    ops.anim.keys_deselect_all()
    assert ops.anim.keys_select(layers=str(named("Copy").id), frame_start=str(frame), frame_end=str(frame)) == DONE
    assert ops.anim.keys_interpolation_set(interp="CYCLE") == DONE
    ops.anim.keys_deselect_all()


def action(name):
    if doc.action != name:
        only("Rig")
        assert ops.anim.action_set(name=name) == DONE


def scene(frames=False, rig=False, whole=True):
    """Art, a square, and Copy, its live copy with its points unlocked; in a bone layer with a bone, Lever."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_freeze_keys, doc.frame_end = True, False, 24
    new_keys(**LINEAR)
    go(0)
    ops.layer.select_none()
    assert (ops.layer.new_fbf_vector() if frames else ops.layer.new()) == DONE
    layers.active.name = "Art"
    named("Art").add_curve(SQUARE, closed=True, fill=True)
    # (Else what keeps the rest of the drawing keyed with a point would shake it with a Noisy key.)
    named("Art").key_whole_drawing = whole
    if rig:
        assert ops.layer.new_bone() == DONE
        layers.active.name = "Rig"
        assert ops.armature.bone_add(name="Lever", head_x="0", head_y="0", tail_x="0.5", tail_y="0", parent="") == DONE
        only("Art")
        assert ops.layer.move_to_group(group=str(named("Rig").id)) == DONE
    only("Art")
    assert ops.layer.make_reference() == DONE
    layers.active.name = "Copy"
    only("Copy")
    assert ops.layer.reference_set(edit_points="1") == DONE


def move(name, frame, x, y=.2, handle=False):
    go(frame)
    only(name)
    if handle:
        named(name).move_handle(0, 1, "OUT", (x, y))
    else:
        named(name).set_point(1, (x, y))
    go(0)


def film(name):
    """Its second point and that point's handles on each frame."""
    out = []
    for f in FRAMES:
        go(f)
        _, handle_in, handle_out = named(name).curve_handles(0)[1]
        out.append(tuple(named(name).shown()[0][1][:2]) + tuple(handle_in) + tuple(handle_out))
    go(0)
    return out


def apart(a, b):
    return [(f, round(math.dist(p, q), 3)) for f, p, q in zip(FRAMES, a, b) if math.dist(p, q) > 2e-3]


def take(how):
    """The copy's changes put into a layer's own keys: the layer."""
    only("Art" if how == "delete" else "Copy")
    done = {"break": ops.layer.break_reference, "delete": ops.layer.delete}.get(how)
    assert (done() if done else ops.layer.reference_apply(kind="ALL")) == DONE
    return "Art" if how == "push" else "Copy"


def moving(was):
    return len({tuple(round(v, 3) for v in shown) for shown in was}) > 1


TIMINGS = [LINEAR, dict(interp="STEP"), dict(interp="BOUNCE"), dict(interp="LINEAR", hold="2"), dict(interp="LINEAR", interval="2"),
           dict(interp="CYCLE"), dict(interp="NOISY"), dict(interp="SMOOTH")]

# --- On the main timeline: the original still, keyed between, on the same frames, or past the copy's keys ------------------------------
for handle in (False, True):
    for art in ((), (4,), (6, 10), (15,)):
        for timing in TIMINGS:
            if timing["interp"] == "SMOOTH" and art and not handle:
                # (Two easings through keys of their own become one through all of them and a few more, half a pixel off at the most.)
                continue
            for how in ("break", "push", "delete"):
                for then in ("LINEAR", "STEP"):
                    what = ("handle" if handle else "point", art, timing, how, then)
                    scene(whole=timing["interp"] != "NOISY")
                    for i, frame in enumerate(art):
                        move("Art", frame, .9 + i * .2, .3, handle)
                    loops = timing["interp"] == "CYCLE"
                    new_keys(**(LINEAR if loops else timing))
                    move("Copy", 6, 1.2, .4, handle)
                    new_keys(**(LINEAR if loops else timing))
                    move("Copy", 10, 1.5, .7, handle)
                    if loops:
                        loop_from(10)
                    was = film("Copy")
                    assert moving(was), what
                    new_keys(interp=then)
                    now = film(take(how))
                    assert not apart(was, now), (what, apart(was, now))

# --- In an action, open or not as it is done, an ordinary drawing's and a frame-by-frame one's --------------------------------------------
for frames in (False, True):
    for timing in TIMINGS:
        for how in ("break", "push", "delete"):
            for opened in (False, True):
                what = ("frame by frame" if frames else "ordinary", timing, how, "open" if opened else "")
                scene(frames, rig=True, whole=timing["interp"] != "NOISY")
                only("Rig")
                assert ops.anim.action_new(name="Wave") == DONE
                if frames:
                    go(8)
                    only("Art")
                    assert ops.fbf.drawing_new(mode="DUPLICATE") == DONE
                loops = timing["interp"] == "CYCLE"
                new_keys(**(LINEAR if loops else timing))
                move("Copy", 5, 1.2, .8)
                new_keys(**(LINEAR if loops else timing))
                move("Copy", 10, 1.5, 1.)
                if loops:
                    loop_from(10)
                new_keys(**LINEAR)
                action("")
                action("Wave")
                was = film("Copy")
                assert moving(was), what
                if not opened:
                    action("")
                name = take(how)
                action("Wave")
                now = film(name)
                # (Drawings going on past the action's last frame would make it longer: they go as far as it plays.)
                ends = 11 if frames and loops else len(FRAMES)
                assert not apart(was[:ends], now[:ends]), (what, apart(was, now))

# --- A key's settings come with it: nothing keyed more where only the copy moved ---------------------------------------------------------
scene()
new_keys(interp="BOUNCE")
move("Copy", 10, 1.5)
new_keys(**LINEAR)
take("break")
keys = named("Copy").keyframes("points[1].pos")
assert [(k["frame"], k["interp"]) for k in keys][1:] == [(10, "BOUNCE")], keys
for setting, value in (("hold", 2), ("interval", 2)):
    scene()
    new_keys(**LINEAR, **{setting: str(value)})
    move("Copy", 6, 1.2)
    move("Copy", 12, 1.5)
    new_keys(**LINEAR)
    take("break")
    keys = named("Copy").keyframes("points[1].pos")
    assert [(k["frame"], k["interp"], k[setting]) for k in keys][1:] == [(6, "LINEAR", value), (12, "LINEAR", value)], keys

# --- Both easing through their keys, the default: a Smooth key wherever either had one, and as few more as hold it near what it was -------
scene(whole=False)
new_keys(interp="SMOOTH")
move("Art", 12, .9)
move("Copy", 6, 1.2)
move("Copy", 12, 1.5)
new_keys(interp="STEP")
was = film("Copy")
take("break")
keys = [(k["frame"], k["interp"]) for k in named("Copy").keyframes("points[1].pos")]
assert {(6, "SMOOTH"), (12, "SMOOTH")} <= set(keys[1:]) and {interp for _, interp in keys} == {"SMOOTH"}, keys
assert 3 < len(keys) < 11 and not apart(was, film("Copy")), (keys, apart(was, film("Copy")))

# --- A handle moved both by a key and in an action a bone plays: what a layer's own keys can't add up as the copy did is said, and nothing
# where only one moves it -------------------------------------------------------------------------------------------------------------------
for keyed in (False, True):
    for acted in (False, True):
        for how in ("break", "push", "delete"):
            what = (keyed, acted, how)
            scene(rig=True)
            if keyed:
                move("Copy", 10, .3, .9, handle=True)
            only("Rig")
            named("Rig").select_bone("Lever")
            assert ops.anim.action_new(name="Lever") == DONE
            go(10)
            named("Rig").bone_set("Lever", angle=1.)
            if acted:
                move("Copy", 10, 1.4, .4, handle=True)
            else:
                move("Copy", 10, 1.4, .4)
            action("")
            go(10)
            only("Rig")
            named("Rig").bone_set("Lever", angle=1.)
            go(0)
            was = film("Copy")
            now = film(take(how))
            told = "a handle moved both by keys and in an action" in wm.banner_report()[3]
            assert told == (keyed and acted), (what, wm.banner_report())
            assert told or not apart(was, now), (what, apart(was, now))

# --- Moved in the pose on frame 0, and later: the pose is kept apart from the setup --------------------------------------------------------
def film_posed(name):
    go(0)
    wm.set_edit_mode("POSE")
    _, handle_in, handle_out = named(name).curve_handles(0)[1]
    posed = tuple(named(name).shown()[0][1][:2]) + tuple(handle_in) + tuple(handle_out)
    wm.set_edit_mode("EDIT")
    return [posed] + film(name)


for handle in (False, True):
    for art in ((), (10,)):
        for how in ("break", "push", "delete"):
            what = ("handle" if handle else "point", art, how)
            scene()
            for frame in art:
                move("Art", frame, .9, .3, handle)
            go(0)
            only("Copy")
            wm.set_edit_mode("POSE")
            if handle:
                named("Copy").move_handle(0, 1, "OUT", (.4, .9))
            else:
                named("Copy").set_point(1, (1.1, .3))
            go(0)
            wm.set_edit_mode("EDIT")
            move("Copy", 8, 1.4, .5, handle)
            was = film_posed("Copy")
            assert math.dist(was[0], was[1]) > .1, what
            now = film_posed(take(how))
            assert math.dist(was[0], now[0]) < 2e-3 and not apart(was[1:], now[1:]), (what, was[0], now[0], apart(was[1:], now[1:]))

# --- A handle turned in an action a bone plays: at the action's whole frames as it was, and between them, where no key can go, said; nothing
# where it is only made longer; the same said with the action itself open ------------------------------------------------------------------
for turned, opened in ((False, False), (True, False), (False, True), (True, True)):
    for how in ("break", "push", "delete"):
        scene(rig=True)
        only("Rig")
        named("Rig").select_bone("Lever")
        assert ops.anim.action_new(name="Lever") == DONE
        go(10)
        named("Rig").bone_set("Lever", angle=1.)
        go(5)
        only("Copy")
        x, y = named("Copy").shown()[0][1][:2]
        hx, hy = named("Copy").curve_handles(0)[1][2]
        named("Copy").move_handle(0, 1, "OUT", (x - .9 * (hx - x) - .1, y - .9 * (hy - y)) if turned else (x + 2 * (hx - x), y + 2 * (hy - y)))
        action("")
        go(10)
        only("Rig")
        named("Rig").bone_set("Lever", angle=.5)
        go(0)
        was = film("Copy")
        if opened:
            action("Lever")
            go(5)
        name = take(how)
        said = wm.banner_report()[3]
        action("")
        off = apart(was, film(name))
        assert ("between the action's frames" in said) == turned, (turned, opened, how, said)
        assert bool(off) == turned and all(frame % 2 for frame, _ in off), (turned, opened, how, off)

# --- A copy with a place, turn or opacity of its own, its original moved in an action: pushed, the original stands as the copy did in that
# action too, which is said; a copy that moves in the action itself takes its own keys there along, with nothing said ----------------------
def looks(name):
    out = []
    for f in FRAMES:
        go(f)
        out.append([v for p in named(name).shown()[0] for v in p[:2]] + [named(name).opacity])
    go(0)
    return out


def same(a, b):
    return all(math.dist(p, q) < 2e-3 for p, q in zip(a, b))


for channel, there, own in (("location_x", .5, .3), ("rotation", 40, 20), ("opacity", .3, .7)):
    for opened in (False, True):
        for keyed in (False, True):
            what = (channel, opened, keyed)
            scene(rig=True)
            only("Rig")
            assert ops.anim.action_new(name="Wave") == DONE
            go(10)
            setattr(named("Art"), channel, there)
            action("")
            assert ops.anim.action_play_set(name="Wave", layer=str(named("Rig").id), frame="8") == DONE
            go(0)
            setattr(named("Copy"), channel, own)
            if keyed:
                action("Wave")
                go(10)
                setattr(named("Copy"), channel, own * 1.5)
                action("")
            was = looks("Copy")
            assert not same(looks("Art"), was), what
            if opened:
                action("Wave")
            only("Copy")
            assert ops.layer.reference_apply(kind="ALL") == DONE
            said = wm.banner_report()[3]
            action("")
            assert same(looks("Copy"), was) and same(looks("Art"), was), what
            assert ("lost 1 key of its own in actions" in said) != keyed, (what, said)

# --- A copy outside the bone layer, pushed while an action is open there: its keys are the main timeline's, not that action's --------------
for change in ("place", "placed still", "point"):
    scene(rig=True)
    only("Rig")
    assert ops.anim.action_new(name="Wave") == DONE
    action("")
    only("Copy")
    assert ops.layer.move_to_group(group="0") == DONE and named("Copy").parent is None
    go(6 if change != "placed still" else 0)
    if change != "point":
        named("Copy").location_x = .4
    else:
        named("Copy").set_point(1, (1., .3))
    go(0)
    was = looks("Copy")
    action("Wave")
    only("Copy")
    assert ops.layer.reference_apply(kind="ALL") == DONE
    assert doc.action == "Wave", change
    now = looks("Art")
    assert same(now, [now[0]] * len(now)), (change, "nothing keyed in the action")
    action("")
    assert same(looks("Copy"), was) and same(looks("Art"), was), change

# (The original keyed in that action: it is where the copy was at rest, in the action too.)
scene(rig=True)
only("Rig")
assert ops.anim.action_new(name="Wave") == DONE
go(10)
named("Art").location_x = .5
action("")
only("Copy")
assert ops.layer.move_to_group(group="0") == DONE
go(0)
named("Copy").location_x = .4
action("Wave")
only("Copy")
assert ops.layer.reference_apply(kind="ALL") == DONE
at = [round(named("Art").location_x, 4)]
go(10)
go(0)
at.append(round(named("Art").location_x, 4))
action("")
at.append(round(named("Art").location_x, 4))
assert at == [.4] * 3, at

# --- A copy that doesn't follow its original's animation: what it moves by keys stays its own when it is pushed, as it would show it no more
# in the original's keys; what it moves with none goes --------------------------------------------------------------------------------------
for handle in (False, True):
    for acted in (False, True):
        for frames in (False, True):
            what = ("handle" if handle else "point", "in an action" if acted else "", "frame by frame" if frames else "")
            scene(frames, rig=True)
            if not frames:
                move("Art", 6, .9, .3, handle)
            only("Copy")
            assert ops.layer.reference_set(follow_animation="0") == DONE
            if acted:
                only("Rig")
                assert ops.anim.action_new(name="Wave") == DONE
            move("Copy", 10, 1.4, .4, handle)
            go(0)
            only("Copy")
            named("Copy").set_point(3, (-.3, .8))
            was, art = film("Copy"), film("Art")
            assert moving(was), what
            only("Copy")
            assert ops.layer.reference_apply(kind="ALL") == DONE
            assert "stay" in wm.banner_report()[3], (what, wm.banner_report())
            assert not apart(was, film("Copy")), (what, apart(was, film("Copy")))
            assert not apart(art, film("Art")) or handle, (what, apart(art, film("Art")))
            assert math.dist(named("Art").shown()[0][3][:2], (-.3, .8)) < 2e-3, what
            assert ops.layer.reference_apply(kind="ALL") == {"CANCELLED"}, what
            if not frames and not acted:
                # (Following it, it goes as any copy's does.)
                assert ops.layer.reference_set(follow_animation="1") == DONE
                was = film("Copy")
                assert ops.layer.reference_apply(kind="ALL") == DONE and not apart(was, film("Art")), what

print("test_reference_timing: OK")
