"""Each viewport has its own Local View (/ or Numpad /): the key changes the viewport the mouse is over, another
viewport keeps showing every layer (or its own picks), a split starts with the Local View of the one it came from, and
oanim.wm.local_view() is the viewport last used's.

Run with:  OpenAnimate --background --python tests/test_local_view_viewports.py
"""

import os
import tempfile

import oanim
from oanim import _oanim

ops, layers, wm = oanim.ops, oanim.data.layers, oanim.wm

assert ops.wm.read_homefile() == {'FINISHED'}
assert ops.layer.new() == {"FINISHED"}
assert len([l for l in layers.all() if l.type == "VECTOR"]) >= 2


def local(*a):
    """Viewport a[0] draws in UI frame a[1] (a[2]: the mouse over it, a[3]: just split off viewport 1): how many layers
    its Local View shows alone, and whether it is the one in use."""
    r = _oanim.area_shading_draw(*a)
    return r[4], r[1]


assert local(1, 10, False, False) == (0, True), "the first drawn is the one in use, every layer shown"
assert local(2, 10, False, False) == (0, False)

# / over viewport 1: only it shows the picked layer alone.
assert ops.view.local_view() == {'FINISHED'} and len(wm.local_view()) == 1
assert local(1, 11, True, False) == (1, True)
assert local(2, 11, False, False) == (0, False), "the other viewport still shows every layer"
assert len(wm.local_view()) == 1, "drawing another leaves the one in use's"

# The mouse over viewport 2: its own (none), and / there leaves viewport 1's alone.
assert local(1, 12, False, False) == (1, True) and local(2, 12, True, False) == (0, True)
assert wm.local_view() == [], "the mouse over the other: its Local View is the key's"
assert ops.view.local_view() == {'FINISHED'} and len(wm.local_view()) == 1
assert local(1, 13, False, False) == (1, False) and local(2, 13, False, False) == (1, True)
assert ops.view.local_view() == {'FINISHED'} and wm.local_view() == [], "/ again: every layer, there alone"
assert local(1, 14, False, False) == (1, False), "viewport 1 still in Local View"
assert local(2, 14, False, False) == (0, True)

# Back over viewport 1: / leaves it; a split of it starts as a copy.
assert local(1, 15, True, False) == (1, True) and len(wm.local_view()) == 1
assert local(3, 15, False, True) == (1, False), "a split starts with the Local View of the one it came from"
assert ops.view.local_view() == {'FINISHED'} and wm.local_view() == []
assert local(1, 16, False, False) == (0, True) and local(3, 16, False, False) == (1, False)
assert local(2, 16, False, False) == (0, False)

# Another file opened with no workspaces of its own (a script's, an older one): its layers' ids are others', so no viewport,
# the one in use or another, keeps the last file's.
path = os.path.join(tempfile.mkdtemp(prefix="oanim_local_view_"), "plain.oanim")
assert ops.wm.save_copy(filepath=path) == {'FINISHED'}
assert local(1, 17, True, False) == (0, True)
assert ops.view.local_view() == {'FINISHED'} and local(1, 18, True, False) == (1, True)
assert local(3, 18, False, False) == (1, False)
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
assert wm.local_view() == [], wm.local_view()
assert local(1, 19, False, False)[0] == 0 and local(3, 19, False, False)[0] == 0

print("Local View per viewport tests passed")
