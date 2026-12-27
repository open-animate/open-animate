"""Viewport Shading: Wireframe (test_wireframe_view.py), Solid or Rendered (and Solid's Clip Line Art Lines, Rendered's quality), its renderer (GPU
Geometry by default, or Classic) and Performance options, saved with the project and set from Python.
view.shading_toggle flips between Solid and Rendered."""
import json
import os
import tempfile
import zipfile

import oanim

assert oanim.wm.shading() == {"layer_caching": True, "frame_cache": True, "mode": "SOLID", "solid_line_art": True,
                              "random_wire_colors": False,
                              "gpu_geometry": True, "camera_quality": "DEFAULT"}, \
    "GPU Geometry, Layer Caching, Frame Cache on and Solid (clipping Line Art lines) in a new project"
oanim.wm.set_shading("layer_caching", False)
oanim.wm.set_shading("frame_cache", False)
oanim.wm.set_shading("mode", "RENDERED")
oanim.wm.set_shading("solid_line_art", False)
oanim.wm.set_shading("gpu_geometry", False)
oanim.wm.set_shading("camera_quality", "FAST")
assert oanim.wm.shading() == {"layer_caching": False, "frame_cache": False, "mode": "RENDERED",
                              "random_wire_colors": False,
                              "solid_line_art": False, "gpu_geometry": False, "camera_quality": "FAST"}
for bad in (("zoom_preview", True), ("mode", "BOXES")):
    try:
        oanim.wm.set_shading(*bad)
        raise AssertionError("refused: %r (Zoom Preview is gone; the modes are Wireframe, Solid and Rendered)" % (bad,))
    except ValueError:
        pass
# Camera detail, the mode's name before: on is Rendered.
oanim.wm.set_shading("camera_detail", False)
assert oanim.wm.shading()["mode"] == "SOLID"
oanim.wm.set_shading("camera_detail", True)
assert oanim.wm.shading()["mode"] == "RENDERED"
# The flip, and back; Z is the pie of all three.
assert oanim.ops.view.shading_toggle() == {'FINISHED'}
assert oanim.wm.shading()["mode"] == "SOLID"
assert oanim.ops.view.shading_toggle() == {'FINISHED'}
assert oanim.wm.shading()["mode"] == "RENDERED"
assert ("Viewport", "view.shading_pie", "Z") in oanim.keymap.items(), "Z in the viewport opens the pie"

folder = tempfile.mkdtemp(prefix="oanim_test_")
path = os.path.join(folder, "shading.oanim")
assert oanim.ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
oanim.wm.set_shading("layer_caching", True)
oanim.wm.set_shading("frame_cache", True)
oanim.wm.set_shading("gpu_geometry", True)
oanim.wm.set_shading("mode", "SOLID")
oanim.wm.set_shading("solid_line_art", True)
oanim.wm.set_shading("camera_quality", "HIGH")
assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
assert oanim.wm.shading() == {"layer_caching": False, "frame_cache": False, "mode": "RENDERED",
                              "random_wire_colors": False,
                              "solid_line_art": False, "gpu_geometry": False, "camera_quality": "FAST"}, \
    "Classic, no Frame Cache, Rendered at Fast and Solid not clipping, kept by the file"


def opened_with(change):
    """The file saved above, its viewport_shading changed by `change`, opened."""
    old = os.path.join(folder, "old.oanim")
    with zipfile.ZipFile(path) as src, zipfile.ZipFile(old, "w", zipfile.ZIP_DEFLATED) as dst:
        for item in src.infolist():
            data = src.read(item.filename)
            if item.filename.endswith(".json") and b"viewport_shading" in data:
                saved = json.loads(data)
                change(saved["document"]["viewport_shading"])
                data = json.dumps(saved).encode()
            dst.writestr(item, data)
    assert oanim.ops.wm.open_mainfile(filepath=old, confirmed="1") == {'FINISHED'}
    return oanim.wm.shading()


# A file saved while Classic was the default says "gpu_geometry": false, not a renderer: it opens in GPU Geometry. One
# from before Detail has "zoom_preview" instead: it opens in Solid (Dynamic, as it was).
def before_detail(shading):
    shading.pop("renderer")
    shading["gpu_geometry"] = False
    shading.pop("mode")
    shading.pop("solid_line_art")
    shading["zoom_preview"] = True
    shading.pop("camera_quality")


sh = opened_with(before_detail)
assert sh["gpu_geometry"], "an older file opens in GPU Geometry"
assert sh["mode"] == "SOLID", "an older file, Zoom Preview and all, opens in Solid"
assert sh["solid_line_art"], "and clips Line Art lines in Solid"
assert sh["camera_quality"] == "DEFAULT", "an older file shows Rendered at Default quality"


# One from before Solid and Rendered, with Detail: Camera opens as Rendered, Dynamic as Solid.
def detail(value):
    def change(shading):
        shading.pop("mode")
        shading.pop("solid_line_art")
        shading["detail"] = value
    return change


assert opened_with(detail("CAMERA"))["mode"] == "RENDERED", "Camera detail opens as Rendered"
assert opened_with(detail("DYNAMIC"))["mode"] == "SOLID", "Dynamic detail opens as Solid"
print("viewport shading ok")
