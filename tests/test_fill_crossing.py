"""An outline crossing itself fills as it is, not up to a straight line between its ends: two lines of a thin shape bent
across each other (a mouth's closed lip line under a mesh) filled a wedge as big as the mouth, flickering as they crossed.
A background run draws nothing, so this reads the area the fill's triangles cover (oanim.wm.fill_covers).

Run with:  OpenAnimate --background --python tests/test_fill_crossing.py
"""

import math

import oanim

covers = oanim.wm.fill_covers


def close(a, b, eps=1e-3):
    return abs(a - b) < eps


# Outlines that don't cross fill as ever.
assert close(covers([(0, 0), (2, 0), (2, 2), (0, 2)]), 4.0)
assert close(covers([(0, 2), (2, 2), (2, 0), (0, 0)]), 4.0), "either way round"
assert close(covers([(0, 0), (2, 0), (2, 1), (1, 1), (1, 2), (0, 2)]), 3.0), "with a notch in it"
assert close(covers([(0, 0), (1, 0), (2, 0)]), 0.0), "with no area"

# A figure of eight: both its loops, nothing else.
assert close(covers([(0, 0), (2, 2), (2, 0), (0, 2)]), 2.0), covers([(0, 0), (2, 2), (2, 0), (0, 2)])

# Two lines from corner to corner, a hair apart, arched together and crossing in the middle, as a thin shape's are when a
# mesh bends it. Earcut alone filled this about 80 times too much (0.02).
N, GAP = 24, 0.0002
arch = [0.3 * math.sin(math.pi * i / N) for i in range(N + 1)]
apart = [GAP * math.sin(2.0 * math.pi * i / N) for i in range(N + 1)]
outline = ([(i / N, arch[i] + apart[i]) for i in range(N + 1)] +
           [(i / N, arch[i] - apart[i]) for i in range(N - 1, 0, -1)])
between = sum(2.0 * abs(d) / N for d in apart)
assert close(covers(outline), between, 0.05 * between), ("filled far past the shape", covers(outline), between)

print("crossing fills: all good")
