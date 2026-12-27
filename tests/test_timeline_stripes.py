"""Alternate Row Colours (the timeline's View menu, saved with the preferences): the timeline's rows striped every other row, names and
keys, on to the bottom, as the Layers editor's are. On by default, saved with the preferences; its stripes are named
colours a step lighter than what they lie on, as the Layers editor's every other row is. The stripes themselves are
checked by eye in a window (a background run draws no timeline).

Run with:  OpenAnimate --background --python tests/test_timeline_stripes.py
"""

import json

import _oanim

prefs = json.loads(_oanim.preferences_json())
assert prefs["timeline_alternate_rows"] is True, "on by default"
prefs["timeline_alternate_rows"] = False
assert _oanim.preferences_load_json(json.dumps(prefs))
assert json.loads(_oanim.preferences_json())["timeline_alternate_rows"] is False, "turned off, it stays off"

# Frame Gaps While Moving, beside it in the View menu: on by default, saved with the preferences.
assert prefs["timeline_move_gaps"] is True, "the gaps show while keys move, by default"
prefs["timeline_move_gaps"] = False
assert _oanim.preferences_load_json(json.dumps(prefs))
assert json.loads(_oanim.preferences_json())["timeline_move_gaps"] is False
assert "Alternate Row Colours" not in _oanim.preferences_search_rows("Alternate"), "in the View menu, not Preferences"


def grey(name):
    c = _oanim.theme_color(name)
    return (c >> 16) & 255, (c >> 8) & 255, c & 255


def lighter(a, b):
    return all(x > y for x, y in zip(grey(a), grey(b)))


assert lighter("timeline.row.alt", "timeline.region"), "every other row of keys a step lighter"
assert lighter("timeline.channels_alt", "timeline.channels"), "and of names"
assert lighter("list.row_alt", "list.back"), "as the Layers editor's"
try:
    _oanim.theme_color("timeline.row.tint")
    raise AssertionError("off, no rows are tinted: the old tint on every other row of keys is gone")
except AssertionError:
    raise
except Exception:
    pass

print("timeline stripes: ok")
