"""Thin lines' weight: the old Keep Thin Lines Visible setting is gone, a file that saved it opens, and Python has no such
switch. (A line thinner than a pixel is drawn by the Traced engine's stamps under a pixel, make_stamp in
src/gpu/raster_traced.cc, checked in its own tests.)

Run with:  OpenAnimate --background --python tests/test_thin_line_weight.py
"""
import oanim

wm = oanim.wm

# The old Keep Thin Lines Visible setting is gone: a file that saved it opens, and Python has no such switch.
assert "thin_lines_visible" not in wm.shading()
try:
    wm.set_shading("thin_lines_visible", True)
    raise AssertionError("no Keep Thin Lines Visible")
except ValueError:
    pass
print("thin line weight ok")
