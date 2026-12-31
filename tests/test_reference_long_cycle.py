"""A live copy whose points play a Cycle over an original that moves, made ordinary in a long animation: the Cycle is keyed to the
animation's end without taking many times longer than the keys are more, editing stays quick after, and in a drawing with so many
points that the keys would make each edit slow it stops sooner, saying so.

Run with:  OpenAnimate --background --python tests/test_reference_long_cycle.py
"""
import math
import time

import oanim

ops, wm, layers, doc = oanim.ops, oanim.wm, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def only(name):
    ops.layer.select_none()
    layers.active = named(name)
    named(name).selected = True


def scene(points, end, frames=False, rests=False):
    """Art, a ring, moving as it goes (not frame by frame), and Copy, its live copy, half its points in a Cycle from frame 50 (`rests`:
    from 1000, one that adds nothing for 900 frames each time round, then moves to and fro)."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.auto_freeze_keys, doc.frame_end = True, False, end

    def move(name, frame, wide, high=1.):
        doc.frame_current = frame
        only(name)
        layer = named(name)
        for i in range(0, points, 2):
            layer.set_point(i, (wide * math.cos(i * math.tau / points), high * math.sin(i * math.tau / points)))

    def new_keys(interp):
        ops.anim.keys_deselect_all()
        assert ops.anim.keys_interpolation_set(interp=interp, hold="0", interval="1") == DONE

    ops.layer.select_none()
    assert (ops.layer.new_fbf_vector() if frames else ops.layer.new()) == DONE
    layers.active.name = "Art"
    named("Art").add_curve([(math.cos(i * math.tau / points), math.sin(i * math.tau / points)) for i in range(points)],
                           closed=True, fill=True)
    new_keys("LINEAR")
    for frame in () if frames else range(10, 241, 46):
        move("Art", frame, 1 + .01 * frame)
    doc.frame_current = 0
    only("Art")
    assert ops.layer.make_reference() == DONE
    layers.active.name = "Copy"
    only("Copy")
    assert ops.layer.reference_set(edit_points="1") == DONE
    new_keys("LINEAR")
    # (At an even speed: few keys a time round, whose first peak alone was found at each look along the animation.)
    # (`rests`: moved away first where it is to be as Art is, for every point to have a key.)
    ends = 1000 if rests else 50
    for frame, wide in (((900, 3.), *((f, 4. if f % 4 else 3.4) for f in range(900, 1000, 2)), (1000, 3.), (1000, 3.4)) if rests else
                        ((10, 1.6), (20, 1.7), (40, 1.9), (50, 2.))):
        move("Copy", frame, wide)
    ops.anim.keys_deselect_all()
    assert ops.anim.keys_select(layers=str(named("Copy").id), frame_start=str(ends), frame_end=str(ends)) == DONE
    assert ops.anim.keys_interpolation_set(interp="CYCLE") == DONE
    doc.frame_current = 0
    only("Copy")


def shape():
    return [(x, y) for x, y, *_ in named("Copy").shown()[0]]


def film(frames):
    out = []
    for frame in frames:
        doc.frame_current = frame
        out.append(shape())
    doc.frame_current = 0
    return out


def timed(do, times=1):
    best = math.inf
    for _ in range(times):
        start = time.perf_counter()
        do()
        best = min(best, time.perf_counter() - start)
    return best


def there_and_back():
    doc.frame_current = 7
    doc.frame_current = 0


def broken():
    assert ops.layer.break_reference() == DONE


# --- Ten times the frames, not a hundred times as long: to be done, and to work with after ----------------------------
took, went = {}, {}
for end in (1000, 10000):
    scene(20, end)
    frames = [*range(0, 160, 3), *range(end - 45, end + 1, 2)]
    was = film(frames)
    took[end] = timed(broken)
    # (The quickest of three: another program running at the time makes one slow.)
    for _ in range(2):
        assert ops.ed.undo() == DONE
        only("Copy")
        took[end] = min(took[end], timed(broken))
    text = wm.banner_report()[3]
    assert f"to frame {end}" in text and " of " + str(end) not in text and "slow" not in text, text
    off = max(math.dist(p, q) for a, b in zip(was, film(frames)) for p, q in zip(a, b))
    assert off < 2e-3, (end, off)
    went[end] = timed(there_and_back, 12)
assert took[10000] < 17 * took[1000], took
assert went[10000] < 28 * went[1000], went

# --- Many points: keyed as far as the keys fit, and it says where it stops; as it was until there ---------------------
scene(400, 6000)
frames = [0, 5, 33, 77, 500, 1000, 1240]
was = film(frames)
broken()
text = wm.banner_report()[3]
assert "to frame 1250 of 6000" in text and "slow" in text, text
# (A warning: found by looking on past the Cycle's rest, which lasts longer than anything else that is still for good.)
assert wm.banner_report()[1] == "WARNING", wm.banner_report()
off = max(math.dist(p, q) for a, b in zip(was, film(frames)) for p, q in zip(a, b))
assert off < 2e-3, off

# --- So many keys a time round that not one more fits, and a rest as each begins: found as it moves again, and said -------------
scene(400, 6000, rests=True)
frames = [0, 100, 910, 1000, 1400, 1900, 1910]
was = film(frames)
broken()
kind, text = wm.banner_report()[1], wm.banner_report()[3]
off = {f: max(math.dist(p, q) for p, q in zip(a, b)) for f, a, b in zip(frames, was, film(frames))}
assert all(off[f] < 2e-3 for f in frames if f <= 1900) and off[1910] > .3, off
assert kind == "WARNING", wm.banner_report()

# --- Frame by frame its drawings take turns, which costs nothing: to the end ------------------------------------------
scene(400, 6000, frames=True)
frames = [0, 5, 33, 77, 2490, 5000, 5987]
was = film(frames)
broken()
text = wm.banner_report()[3]
assert "to frame 6000" in text and "slow" not in text, text
off = max(math.dist(p, q) for a, b in zip(was, film(frames)) for p, q in zip(a, b))
assert off < 2e-3, off

print("test_reference_long_cycle: OK", {k: round(v, 3) for k, v in took.items()}, {k: round(v, 4) for k, v in went.items()})
