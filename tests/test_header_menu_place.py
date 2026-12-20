"""Header dropdowns (View, Select, Add, ...) drop from under their button, never where the mouse was;
above it when the screen has no room below; kept on the screen. The live menus were checked in a window.

Run with:  OpenAnimate --background --python tests/test_header_menu_place.py
"""

import _oanim

place = _oanim.header_menu_place
screen = ((0.0, 0.0), (1920.0, 1080.0))

# Under the button, left edges lined up: wherever on the button it was clicked, the same place.
assert place((100.0, 30.0), (150.0, 51.0), (180.0, 200.0), *screen) == (100.0, 51.0)
# A header at the bottom of the screen: the menu opens upward, its bottom on the button's top.
assert place((100.0, 1050.0), (150.0, 1071.0), (180.0, 200.0), *screen) == (100.0, 850.0)
# Too tall for either side: below.
assert place((100.0, 500.0), (150.0, 521.0), (180.0, 900.0), *screen) == (100.0, 521.0)
# A button near the right edge: moved left to stay on the screen.
assert place((1850.0, 30.0), (1900.0, 51.0), (180.0, 200.0), *screen) == (1740.0, 51.0)
# Not measured yet (its first frame): still under the button.
assert place((100.0, 30.0), (150.0, 51.0), (0.0, 0.0), *screen) == (100.0, 51.0)
# A window not at the screen's corner.
assert place((40.0, 130.0), (90.0, 151.0), (180.0, 200.0), (50.0, 100.0), (1000.0, 900.0)) == (50.0, 151.0)

print("Header menu place tests passed")
