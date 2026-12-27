"""Cmd on a Mac works as Ctrl does, Ctrl still working, but for the shortcuts macOS has uses of its own for: those stay
Ctrl's alone, and the app does nothing for them with Cmd (wm/mac_keys.hh, the same rule on every system here).

Run with:  OpenAnimate --background --python tests/test_mac_keys.py
"""

import _oanim

key = _oanim.mac_key

# Cmd is Ctrl, alone or with Shift and Alt (Option).
assert key("Z", cmd=True) == ("Z", True, False, False), key("Z", cmd=True)
assert key("Z", cmd=True, shift=True) == ("Z", True, True, False)
assert key("P", cmd=True, alt=True) == ("P", True, False, True)
assert key("Q", cmd=True) == ("Q", True, False, False), "Cmd Q quits, as Ctrl Q does"

# Ctrl, and keys alone, as they were.
assert key("Z", ctrl=True) == ("Z", True, False, False)
assert key("G") == ("G", False, False, False)
assert key("H") == ("H", False, False, False)

# macOS's own: nothing with Cmd, the app's with Ctrl.
for name in ("H", "M", "Space", "W", "`", ".", "Tab"):
    assert key(name, cmd=True) is None, name
    assert key(name, ctrl=True)[1:] == (True, False, False), name
    assert key(name, cmd=True, ctrl=True)[1:] == (True, False, False), name
    assert key(name, cmd=True, shift=True)[1:] == (True, True, False), name
assert key("Q", cmd=True, alt=True) is None
assert key("Q", ctrl=True, alt=True) == ("Q", True, False, True)
assert key("Q", cmd=True, alt=True, shift=True) == ("Q", True, True, True)
assert key("H", cmd=True, alt=True) == ("H", True, False, True)

# The Cmd key itself is a Ctrl key.
assert key("Left GUI", cmd=True)[:2] == ("Left Ctrl", True), key("Left GUI", cmd=True)
assert key("Right GUI", cmd=True)[:2] == ("Right Ctrl", True)

print("test_mac_keys OK")
