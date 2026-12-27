"""Snap: the viewport header's magnet (Shift Tab) and what it lands on (points, for now). On, a moved point snaps and Ctrl
frees it; off, Ctrl snaps. Its settings are saved with the file; the Bezier Pen's Join Points is its own, apart from Snap."""

import json
import os
import tempfile
import zipfile

import _oanim
import oanim

wm = oanim.wm
ops = oanim.ops
folder = tempfile.mkdtemp(prefix="oanim_snapping_")


def close(a, b, eps=1e-5):
    return all(abs(x - y) <= eps for x, y in zip(a, b))


# --- Off by new, onto points (its only target for now); the pen joins points -----------------------------------
s = wm.snapping()
assert s == {"on": False, "points": True, "pen_join": True}, s

# --- Ctrl turns it round ------------------------------------------------------------------------------------------
assert _oanim.snapping_now(True) is True and _oanim.snapping_now(False) is False, "off: Ctrl snaps"
wm.set_snapping(on=True)
assert _oanim.snapping_now(False) is True and _oanim.snapping_now(True) is False, "on: Ctrl frees"
wm.set_snapping(on=False)

# --- Shift Tab is the magnet --------------------------------------------------------------------------------------
assert wm.event_simulate("TAB", shift=True, area="Viewport")
assert wm.snapping()["on"] is True
assert wm.event_simulate("TAB", shift=True, area="Viewport")
assert wm.snapping()["on"] is False
assert ops.view.snap_toggle() == {'FINISHED'} and wm.snapping()["on"] is True
wm.set_snapping(on=False)

# --- How a move's change lands: the grabbed point onto the nearest point in reach, else where it was taken ------
targets = [(0.3, 0.31), (2.0, 2.0)]
x, y, point = _oanim.snap_move_delta((0.1, 0.1), (0.19, 0.2), targets, 0.05)
assert close((x, y), (0.2, 0.21)) and point, (x, y, point)
for two in ([(0.32, 0.3), (0.3, 0.3)], [(0.3, 0.3), (0.32, 0.3)]):
    x, y, point = _oanim.snap_move_delta((0.0, 0.0), (0.29, 0.3), two, 0.05)
    assert close((x, y), (0.3, 0.3)) and point, ("the nearest of two in reach", two)
x, y, point = _oanim.snap_move_delta((0.1, 0.1), (0.23, 0.48), targets, 0.05)
assert close((x, y), (0.23, 0.48)) and not point, "none in reach: no grid, as it was"

# --- Join Points is the pen's own ---------------------------------------------------------------------------------
assert wm.draw_settings()["pen_join"] is True
wm.set_draw(pen_join=False)
assert wm.snapping()["pen_join"] is False and wm.snapping()["on"] is False, "Snap left as it was"
wm.set_snapping(pen_join=True)
assert wm.draw_settings()["pen_join"] is True

# --- Saved with the file ------------------------------------------------------------------------------------------
wm.set_snapping(on=True, points=False)
saved = os.path.join(folder, "snap.oanim")
assert ops.wm.save_as_mainfile(filepath=saved) == {'FINISHED'}
with zipfile.ZipFile(saved) as z:
    data = json.loads(z.read("document.json"))
assert data["document"]["snapping"] == {"on": True, "points": False}, data["document"]["snapping"]
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
assert wm.snapping()["on"] is False and wm.snapping()["points"] is True
assert ops.wm.open_mainfile(filepath=saved, confirmed="1") == {'FINISHED'}
assert wm.snapping()["on"] is True and wm.snapping()["points"] is False

# A file from before Snap was saved opens with it off, onto points.
del data["document"]["snapping"]
older = os.path.join(folder, "older.oanim")
with zipfile.ZipFile(older, "w") as z:
    z.writestr("document.json", json.dumps(data))
assert ops.wm.open_mainfile(filepath=older, confirmed="1") == {'FINISHED'}
assert wm.snapping()["on"] is False and wm.snapping()["points"] is True

print("Snapping: ok")
