"""Bring to Front, Send to Back and a step either way get there past layers with a draw order of their own.

Run with:  OpenAnimate --background --python tests/test_draw_order_past_rules.py
"""
import random

import oanim

doc, L, ops = oanim.data.document, oanim.data.layers, oanim.ops
OK, NO = {"FINISHED"}, {"CANCELLED"}


def scene(names):
    ops.wm.read_homefile(confirmed="1")
    out = {}
    for n in names:
        ops.layer.new()
        out[n] = L.active
        out[n].name = n
        out[n].add_curve([(0, 0), (1, 0), (1, 1)], closed=True, fill=True)
    return out


def order():
    return list(oanim.data.draw_order)


def run(layer, what):
    ops.layer.select_none()
    L.active = layer
    return getattr(ops.layer, "draw_order_" + what)()


# --- In front of a layer itself brought to the front
by = scene("abcde")
assert run(by["d"], "front") == OK and order()[-1] == "d"
assert run(by["b"], "front") == OK and order()[-1] == "b", order()
by = scene("abcde")
assert run(by["b"], "back") == OK and order()[0] == "b"
assert run(by["d"], "back") == OK and order()[0] == "d", order()

# --- FINISHED only where it got there
done = 0
for seed in range(12):
    r = random.Random(seed)
    by = scene("abcde")
    for _ in range(8):
        n, what = r.choice("abcde"), r.choice(("front", "back", "forward", "backward"))
        was = order()
        got = run(by[n], what)
        now = order()
        at, to = was.index(n), now.index(n)
        if got == NO:
            assert now == was, (seed, n, what, was, now)
            continue
        done += 1
        there = {"front": to == len(now) - 1, "back": to == 0, "forward": to > at, "backward": to < at}[what]
        assert there, (seed, n, what, was, now)
assert done > 50, done

# --- Several picked go together, over each other as they were
def scene_of(names):
    """The same with no other layer."""
    out = scene(names[1:])
    first = next(l for l in L.all() if l not in out.values())
    first.name = names[0]
    first.add_curve([(0, 0), (1, 0), (1, 1)], closed=True, fill=True)
    return {**out, names[0]: first}


def together(names, what, active=None):
    ops.layer.select_none()
    for n in names:
        by[n].selected = True
    L.active = by[active or names[-1]]
    return getattr(ops.layer, "draw_order_" + what)()


for active in "bc":
    for frame in (0, 12):
        for what, want in (("front", "adebc"), ("back", "bcade"), ("forward", "adbce"), ("backward", "bcade")):
            by = scene_of("abcde")
            doc.frame_current = frame
            assert together("bc", what, active) == OK
            assert "".join(order()) == want, (what, frame, active, order())
            got = together("bc", what, active)
            if what != "forward":
                assert got == NO and "".join(order()) == want, ("again", what, order())
            else:
                assert got == OK and "".join(order()) == "adebc", ("again", what, order())
by = scene_of("abcde")
assert together("ace", "front") == OK and "".join(order()) == "bdace", order()
by = scene_of("abcde")
assert together("ace", "back") == OK and "".join(order()) == "acebd", order()
by = scene_of("abcde")
assert together("de", "front") == NO and order() == list("abcde"), order()
assert together("ab", "backward") == NO and order() == list("abcde"), order()
# Any three, with no rules yet; then with one from before (a layer told to keep to one of them goes along with it, so not all
# can end side by side).
for rules, most in ((0, 0), (1, 10)):
    off = 0
    for seed in range(150):
        r = random.Random(seed * 7 + rules)
        by = scene_of("abcdef")
        for _ in range(rules):
            run(by[r.choice("abcdef")], r.choice(("front", "back", "forward", "backward")))
        names = r.sample("abcdef", 3)
        was = [n for n in order() if n in names]
        what = r.choice(("front", "back"))
        together(names, what)
        now = order()
        off += (now[-3:] if what == "front" else now[:3]) != was
    assert off <= most, (rules, off)

print("ok")
