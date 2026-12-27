"""Camera View, each viewport's own: 0, the navigation bar's camera button or View >
Camera View looks through the camera; a pan or zoom with the lock off leaves it where it went; toggled off, the view
goes back to the free view it had. Lock Camera to View makes a pan or zoom move and zoom the camera, one undo step a
gesture, keyed by Auto Keying. Going in and out, Home and Frame All glide there over 0.2 s. Selecting the camera no
longer looks through it. The overlays' Passepartout and Navigation Bar switches and a viewport's Camera View and lock
are saved with the workspace.

Driven through the view.* operators and the functions the viewport calls (_oanim.camera_view_*, a viewport not drawn).

Run with:  OpenAnimate --background --python tests/test_camera_view.py
"""
import json
import os
import tempfile
import zipfile

import _oanim
import oanim

ops = oanim.ops
wm = oanim.wm
doc = oanim.data.document
cam = oanim.data.camera
W, H = 800.0, 600.0


def close(a, b, eps=1e-4):
    if isinstance(a, (tuple, list)):
        return len(a) == len(b) and all(close(x, y, eps) for x, y in zip(a, b))
    return abs(a - b) <= eps * max(1.0, abs(a), abs(b))


def state(now=0.0):
    return _oanim.camera_view_state(now)


def fresh():
    """A new project at frame 0, its camera at rest, and a viewport framing it as a new one does."""
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    doc.frame_current = 0
    cam.position = (0.0, 0.0)
    cam.zoom = 1.0
    cam.roll = 0.0
    _oanim.camera_view_reset(W, H)


def fit_zoom():
    """The zoom that fits the camera's frame in the viewport with its margin: 2 units tall at camera zoom 1."""
    aspect = doc.width / doc.height
    return min(W / (2.0 * aspect * 1.15), H / (2.0 * 1.15)) / cam.zoom


# --- The operators ask the viewport last used; Camera View on shows the camera's frame, off goes back.
fresh()
free = (3.0, -1.0, 40.0)
assert _oanim.camera_view_navigate(*free) is False
s = state()
assert not s["camera_view"] and close(s["view"], free) and close(s["shown"], free), s
assert ops.view.camera_view() == {'FINISHED'}
assert state()["view_request"] != 0, "the operator asks; the viewport carries it out as it draws"
assert _oanim.camera_view_request(now=10.0) is None, "a view, not an edit: no undo step"
s = state(10.0)
assert s["camera_view"] and not s["camera_lock"] and s["view_request"] == 0, s
assert close(s["view"], free), ("the free view is kept while in Camera View", s)
assert state(10.5)["shown"] == state(10.5)["fit"] and close(state(10.5)["fit"], (0.0, 0.0, fit_zoom())), state(10.5)
# The camera moved: Camera View follows it.
cam.position = (1.0, 2.0)
assert close(state(11.0)["shown"], (1.0, 2.0, fit_zoom())), state(11.0)
# Off: back to the view from before.
assert ops.view.camera_view() == {'FINISHED'} and _oanim.camera_view_request(now=20.0) is None
s = state(20.5)
assert not s["camera_view"] and close(s["shown"], free), ("toggled off, the free view it had", s)
assert wm.undo_history()[0][-1:] != ["Camera View"], wm.undo_history()

# --- The glide: 0.2 s, eased, the zoom in steady ratios.
fresh()
_oanim.camera_view_navigate(5.0, 5.0, 10.0)
before = state(0.0)["shown"]
fit = state(0.0)["fit"]
_oanim.camera_view_request("CAMERA_VIEW", now=1.0)
assert close(state(1.0)["shown"], before), "a glide starts where the view was"
early = state(1.02)["shown"]
assert abs(early[0] - before[0]) < 0.05 * abs(fit[0] - before[0]), ("eased in: slow at the start", early)
mid = state(1.1)
assert mid["gliding"], mid
cx, cy, z = mid["shown"]
assert close(cx, (before[0] + fit[0]) / 2) and close(cy, (before[1] + fit[1]) / 2), ("halfway at half time", mid)
assert close(z, (before[2] * fit[2]) ** 0.5), ("the zoom halfway in ratio", z, before[2], fit[2])
assert not state(1.21)["gliding"] and close(state(1.21)["shown"], fit), state(1.21)
# Out again, gliding back.
_oanim.camera_view_request("CAMERA_VIEW", now=3.0)
assert state(3.1)["gliding"] and close(state(3.25)["shown"], before), state(3.25)

# --- A pan or zoom with the lock off leaves Camera View, the view where it went; the camera stays.
fresh()
_oanim.camera_view_request("CAMERA_VIEW", now=0.0)
assert _oanim.camera_view_navigate(0.5, 0.25, 200.0, now=1.0) is False
s = state(1.0)
assert not s["camera_view"] and close(s["view"], (0.5, 0.25, 200.0)) and close(s["shown"], s["view"]), s
assert close(cam.position, (0.0, 0.0)) and close(cam.zoom, 1.0), "the camera didn't move"
# A pan mid-glide stops the glide where the pan put it.
_oanim.camera_view_request("CAMERA_VIEW", now=2.0)
_oanim.camera_view_navigate(-1.0, 1.0, 90.0, now=2.1)
assert not state(2.1)["gliding"] and close(state(2.1)["shown"], (-1.0, 1.0, 90.0)), state(2.1)

# --- Lock Camera to View: only in Camera View; turning it on goes there; a pan or zoom moves and zooms the camera.
fresh()
doc.auto_key = True
assert ops.view.camera_lock() == {'FINISHED'} and _oanim.camera_view_request(now=0.0) is None
s = state(1.0)
assert s["camera_view"] and s["camera_lock"], ("the lock turns Camera View on", s)
steps = len(wm.undo_history()[0])
doc.frame_current = 12
fit0 = fit_zoom()
# A pan in steps, one gesture: the camera follows; one undo step at its end.
assert _oanim.camera_view_navigate(0.5, 0.0, fit0, now=1.0, end=False) is True
assert _oanim.camera_view_navigate(1.0, 0.5, fit0, now=1.1, end=True) is True
assert close(cam.position, (1.0, 0.5)) and close(cam.zoom, 1.0), (cam.position, cam.zoom)
names = wm.undo_history()[0]
assert len(names) == steps + 1 and names[-1] == "Move Camera", names
assert [k["frame"] for k in cam.keyframes("position")] == [0, 12], ("keyed by Auto Keying", cam.keyframes("position"))
s = state(1.2)
assert s["camera_view"] and s["camera_lock"] and close(s["shown"], (1.0, 0.5, fit0)), ("still in Camera View", s)
# A zoom in by 2 zooms the camera in by 2: Camera View shows the same, the camera's frame half the size.
assert _oanim.camera_view_navigate(1.0, 0.5, fit0 * 2.0, now=2.0) is True
assert close(cam.zoom, 2.0), cam.zoom
assert close(state(2.0)["shown"], (1.0, 0.5, fit0 * 2.0)), state(2.0)
assert [k["frame"] for k in cam.keyframes("zoom")] == [0, 12], cam.keyframes("zoom")
# Undone, the camera goes back a gesture at a time.
assert ops.ed.undo() == {'FINISHED'}
assert close(cam.zoom, 1.0) and close(cam.position, (1.0, 0.5)), (cam.zoom, cam.position)
# Camera View off turns the lock off.
_oanim.camera_view_request("CAMERA_VIEW", now=3.0)
assert not state(3.5)["camera_view"] and not state(3.5)["camera_lock"]
# The lock pressed again turns off, Camera View staying on.
_oanim.camera_view_request("CAMERA_LOCK", now=4.0)
_oanim.camera_view_request("CAMERA_LOCK", now=5.0)
s = state(5.5)
assert s["camera_view"] and not s["camera_lock"], s

# --- The mouse wheel in Camera View zooms at the mouse from what is shown (the camera's frame fitted), not the free
# view kept for going back (it used the free view's zoom: locked, each click threw the camera most of the way to the
# mouse, or away from it). The point under the mouse stays there; a click in and one out come back.
def screen_offset(at, shown):
    return ((at[0] - shown[0]) * shown[2], (at[1] - shown[1]) * shown[2])


for free_zoom in (0.2, 5.0):  # the free view zoomed out further than Camera View, and in further
    for locked in (True, False):
        fresh()
        fit0 = fit_zoom()
        # The free view somewhere else, then Camera View (locked or not) over it, the glide over.
        assert _oanim.camera_view_navigate(3.0, -2.0, fit0 * free_zoom, now=0.0) is False
        _oanim.camera_view_request("CAMERA_LOCK" if locked else "CAMERA_VIEW", now=1.0)
        s = state(2.0)
        assert s["camera_view"] and s["camera_lock"] == locked and close(s["shown"], (0.0, 0.0, fit0)), s
        at = (1.0, 0.5)
        before = screen_offset(at, s["shown"])
        assert _oanim.camera_view_wheel(at[0], at[1], 1.0, now=2.0) is locked
        shown = state(2.0)["shown"]
        label = ("locked" if locked else "unlocked", free_zoom)
        assert close(shown[2], fit0 * 1.15), (label, shown)
        assert close(screen_offset(at, shown), before), (label, "the point under the mouse stays", before, shown)
        if locked:
            assert close(cam.zoom, 1.15) and close(cam.position, (shown[0], shown[1])), (label, cam.position, cam.zoom)
            assert _oanim.camera_view_wheel(at[0], at[1], -1.0, now=2.5) is True
            assert close(cam.zoom, 1.0) and close(cam.position, (0.0, 0.0), 1e-3), (label, "back", cam.position)
        else:
            assert not state(2.0)["camera_view"] and close(cam.position, (0.0, 0.0)), (label, "the camera stays")

# --- Align Camera to View (Ctrl Alt 0): the camera put where the view looks, one undo step.
fresh()
doc.auto_key = False
_oanim.camera_view_navigate(2.0, -1.0, fit_zoom() * 4.0)
assert ops.view.camera_to_view() == {'FINISHED'}
assert _oanim.camera_view_request(now=0.0) == "Align Camera to View"
assert wm.undo_history()[0][-1] == "Align Camera to View"
assert close(cam.position, (2.0, -1.0)) and close(cam.zoom, 4.0), (cam.position, cam.zoom)
_oanim.camera_view_request("CAMERA_VIEW", now=1.0)
assert close(state(2.0)["shown"], (2.0, -1.0, state(2.0)["view"][2])), ("Camera View shows what the view did", state(2.0))

# --- Frame Camera (Home): the free view framing the camera, gliding; Frame All (Shift Home): everything drawn too.
fresh()
cam.position = (4.0, 3.0)
_oanim.camera_view_navigate(-6.0, 0.0, 7.0)
assert ops.view.frame_camera() == {'FINISHED'} and _oanim.camera_view_request(now=0.0) is None
assert state(0.1)["gliding"] and close(state(0.3)["shown"], (4.0, 3.0, fit_zoom())), state(0.3)
assert not state(0.3)["camera_view"], "Home frames the camera without looking through it"
assert ops.view.frame_all() == {'FINISHED'}
_oanim.camera_view_request(now=1.0, content=(-20.0, -2.0, -10.0, 2.0))
s = state(2.0)
aspect = doc.width / doc.height
lo_x, hi_x = -20.0, 4.0 + aspect
lo_y, hi_y = -2.0, 4.0
assert close(s["view"][:2], ((lo_x + hi_x) / 2, (lo_y + hi_y) / 2)), s
assert close(s["view"][2], 0.92 * min(W / (hi_x - lo_x), H / (hi_y - lo_y))), s
# Frame All from Camera View leaves it.
_oanim.camera_view_request("CAMERA_VIEW", now=3.0)
_oanim.camera_view_request("FRAME_ALL", now=4.0)
assert not state(5.0)["camera_view"]
# Frame Camera in Camera View keeps the free view as it was (Camera View already frames the camera).
_oanim.camera_view_request("CAMERA_VIEW", now=6.0)
kept = state(6.0)["view"]
_oanim.camera_view_request("FRAME_CAMERA", now=7.0)
assert state(8.0)["camera_view"] and close(state(8.0)["view"], kept), state(8.0)

# --- Selecting the camera no longer looks through it.
fresh()
cam.selected = True
s = state(1.0)
assert not s["camera_view"] and close(s["shown"], s["view"]), s
cam.selected = False

# --- The overlays' Passepartout and Navigation Bar, and a viewport's Camera View and lock, saved with the workspace.
fresh()
o = wm.overlays()
assert o["passepartout"] is True and o["navigation_bar"] is True, o
# With the overlays off it goes with them, but for Camera View or a picked camera, or kept (off to start with).
assert o["passepartout_kept"] is False, o
shown = oanim._oanim.passepartout_shown
assert shown(False) and shown(True)
wm.set_overlay("camera_frame", False)
assert shown(False), "without the frame too"
wm.set_overlay("camera_frame", True)
wm.set_overlay("show", False)
assert not shown(False) and shown(True)
wm.set_overlay("passepartout_kept", True)
assert shown(False) and shown(True)
wm.set_overlay("passepartout", False)
assert not shown(False) and not shown(True), "off is off"
wm.set_overlay("passepartout", True)
wm.set_overlay("show", True)
assert wm.overlays()["passepartout_kept"] is True
wm.set_overlay("passepartout", False)
wm.set_overlay("navigation_bar", False)
o = wm.overlays()
assert o["passepartout"] is False and o["navigation_bar"] is False, o
folder = tempfile.mkdtemp(prefix="oanim_camera_view_")
plain = os.path.join(folder, "plain.oanim")
assert ops.wm.save_as_mainfile(filepath=plain) == {'FINISHED'}
with zipfile.ZipFile(plain) as z:
    data = json.loads(z.read("document.json"))
overlays = dict(wm.overlays(), raster_mask_color=[1.0, 0.0, 0.0], passepartout=False, passepartout_kept=True,
                navigation_bar=False)
data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
    {"name": "Layout", "kind": "LAYOUT", "areas": [
        {"id": 1, "type": "VIEWPORT", "center": [1.5, -2.0], "zoom": 300.0, "overlays": overlays,
         "camera_view": True, "camera_lock": True},
        {"id": 2, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 80.0, "overlays": dict(overlays, passepartout=True),
         "camera_lock": True}]}]}
made = os.path.join(folder, "made.oanim")
with zipfile.ZipFile(made, "w") as z:
    z.writestr("document.json", json.dumps(data))
assert ops.wm.open_mainfile(filepath=made, confirmed="1") == {'FINISHED'}
areas = wm.workspaces()["list"][0]["areas"]
one, two = areas[0], areas[1]
assert one.get("camera_view") is True and one.get("camera_lock") is True, one
assert "camera_view" not in two and "camera_lock" not in two, ("the lock only in Camera View", two)
assert one["overlays"]["passepartout_kept"] is True, one["overlays"]
assert one["overlays"]["passepartout"] is False and one["overlays"]["navigation_bar"] is False, one["overlays"]
assert two["overlays"]["passepartout"] is True, two["overlays"]
again = os.path.join(folder, "again.oanim")
assert ops.wm.save_as_mainfile(filepath=again) == {'FINISHED'}
with zipfile.ZipFile(again) as z:
    saved = json.loads(z.read("document.json"))["document"]["workspaces"]["list"][0]["areas"]
assert saved[0].get("camera_view") is True and saved[0].get("camera_lock") is True, saved[0]
assert saved[0]["overlays"]["passepartout"] is False and saved[0]["overlays"]["navigation_bar"] is False

# --- The keymap: 0 and Numpad 0, Ctrl Alt 0, Home and Shift Home in the viewport, nothing else of the Viewport's on them.
import oanim_keymap_default as km
viewport = [(op, key, tuple(sorted(mods.items()))) for space, op, key, mods in km.KEYMAP if space == "Viewport"]
for op, key, mods in [("view.camera_view", "0", ()), ("view.camera_view", "NUMPAD_0", ()),
                      ("view.camera_to_view", "0", (("alt", True), ("ctrl", True))),
                      ("view.camera_to_view", "NUMPAD_0", (("alt", True), ("ctrl", True))),
                      ("view.frame_camera", "HOME", ()), ("view.frame_all", "HOME", (("shift", True),))]:
    taken = [o for o, k, m in viewport if k == key and m == mods]
    assert taken == [op], (key, mods, taken)

print("test_camera_view: OK")
