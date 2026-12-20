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

print("ok")
