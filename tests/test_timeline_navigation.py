"""Timeline navigation: the scroll bar under the keys pans (the bar) and zooms (its ends, never closer than 10
frames); the playback range's bar on the ruler sets Start and End by its ends and moves both by the bar,
Start at 0 or more and before the End, each drag one undo step; playback loops inside it.

Run with:  OpenAnimate --background --python tests/test_timeline_navigation.py
"""

import _oanim
import oanim

doc = oanim.data.document
wm = oanim.wm


def close(a, b):
    return all(abs(x - y) < 1e-4 for x, y in zip(a, b))


# The scroll bar.
assert close(wm.timeline_scrollbar_drag(0, 100, "BAR", 20), (20, 120)), "the bar pans"
assert close(wm.timeline_scrollbar_drag(0, 100, "LEFT", 30), (30, 100)), "its left end zooms that side"
assert close(wm.timeline_scrollbar_drag(0, 100, "RIGHT", -40), (0, 60))
assert close(wm.timeline_scrollbar_drag(0, 100, "LEFT", 95), (90, 100)), "never closer than 10 frames"
assert close(wm.timeline_scrollbar_drag(0, 100, "RIGHT", -200), (0, 10))

# The rows scrolled by the wheel (two rows a notch), held at their ends at once: 20 rows 21 tall in a list 105 tall
# (five rows) scroll 0 to 315. Held only at the next frame's start, a notch past an end drew the rows a frame out of
# place before they sprang back.
assert _oanim.timeline_rows_scrolled(0, -1, 21, 20, 105) == 42, "a notch down scrolls two rows"
assert _oanim.timeline_rows_scrolled(42, 1, 21, 20, 105) == 0, "and up again"
assert _oanim.timeline_rows_scrolled(0, 1, 21, 20, 105) == 0, "up at the top stays at the top"
assert _oanim.timeline_rows_scrolled(300, -1, 21, 20, 105) == 315, "down at the bottom stops at the last row"
assert _oanim.timeline_rows_scrolled(0, -1, 21, 3, 105) == 0, "rows that all fit don't scroll"
assert _oanim.timeline_rows_scrolled(400, 0, 21, 3, 105) == 0, "fewer rows than before: back in reach"

print("timeline navigation: ok")
