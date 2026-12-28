"""Lines moved or pasted into a layer of another Scale stay as wide as they looked: their width, and what else of their brush is a length
of its own (its size, tapers, fade), goes by the two layers' scales, which is said. A material's width stays, which is
said too; so do the numbers between layers of one scale, and pasted with Keep Look off.

The pictures need GL: background runs only check the numbers. Run it in a window too:
    OpenAnimate --python tests/test_line_widths_between_scales.py
"""
import json

import oanim
from oanim import _oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
FIN = {"FINISHED"}
W, H, PIXEL = 480, 270, 1 / 90
BRUSH = {"stabilizeWindow": 0, "taperKind": 1, "taperStartLength": .5, "taperEndLength": .25, "taperOn": True, "taperStartOn": True,
         "taperEndOn": True, "fadeOn": True, "fadeLength": 2.0, "dynamics": json.dumps({"size": {"taper": {"min": 0, "max": 1}}})}
LENGTHS = ("drawSize", "taperStartLength", "taperEndLength", "fadeLength")


def named(name):
    return next(layer for layer in layers.all() if layer.name == name)


def only(name):
    for layer in layers.all():
        layer.selected = False
    layers.active = named(name)


def scene(scale, material=""):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    layers.active.name = "From"
    ops.layer.new()
    layers.active.name = "Into"
    into = named("Into")
    into.scale_x, into.scale_y, into.rotation, into.location_x = scale[0], scale[1], 30, .2
    only("From")
    assert ops.draw.preset_load(name="Ink") == FIN
    wm.set_draw(line_width=.2, line_color=(0, 0, 0, 1))
    for key, value in BRUSH.items():
        assert ops.brush.setting_set(setting=key, value=str(value), target="TOOL") == FIN, key
    rows = ";".join(f"{-1 + x / 20!r},{.3 * (x / 40) ** 2!r},1.0,{.01 * x!r}" for x in range(41))
    assert ops.draw.stroke(samples=rows, pixel=PIXEL) == FIN
    ops.mesh.select_all()
    if material:
        assert ops.material.new(name=material) == FIN
        assert named("From").shape_style(0)["material"] == material


def numbers(name):
    layer = named(name)
    brush = layer.shape_brush(0)
    assert brush["drawSize"] > 0
    return [layer.shape_style(0)["line_width"]] + [brush[key] for key in LENGTHS]


def picture():
    drawn = _oanim.render_kept(W, H, 1 / PIXEL, 0.0, 0.0, fresh=True, touch=True, final=True)
    return drawn and drawn[0]


def differs(a, b):
    return sum(abs(p - q) for p, q in zip(a[::4], b[::4])) / 255


def ink(a):
    return sum(255 - p for p in a[::4]) / 255


def went(how):
    if how == "move":
        assert ops.mesh.move_to_layer(target="Into") == FIN
        return
    assert ops.mesh.copy() == FIN
    named("From").visible = False
    only("Into")
    assert ops.mesh.paste(**({"keep_look": "0"} if how == "numbers" else {})) == FIN


for how in ("move", "paste"):
    for scale, by in (((2, 2), .5), ((.5, .5), 2), ((1, 1), 1), ((-2, 2), .5)):
        scene(scale)
        was, before = numbers("From"), picture()
        went(how)
        now, said, after = numbers("Into"), wm.banner_report()[3], picture()
        assert all(abs(b - a * by) < 1e-5 for a, b in zip(was, now)), (how, scale, was, now)
        assert (f"Line widths x{by:g}" in said) == (by != 1), said
        if before:
            assert ink(before) > 500 and differs(before, after) < .02 * ink(before), (how, scale, differs(before, after), ink(before))

# With its Outline off meanwhile, turned on again there it is as wide as it was; nothing is said of what doesn't show.
for how in ("move", "paste"):
    scene((2, 2))
    was = numbers("From")
    named("From").set_shape_style(0, has_outline=False, has_fill=True)
    went(how)
    assert "Line widths" not in wm.banner_report()[3], wm.banner_report()
    named("Into").set_shape_style(0, has_outline=True)
    assert all(abs(b - a * .5) < 1e-5 for a, b in zip(was, numbers("Into"))), (how, was, numbers("Into"))

scene((2, 2))
was = numbers("From")
went("numbers")
assert numbers("Into") == was and "Line widths" not in wm.banner_report()[3]

scene((2, 2), "Ink line")
was = numbers("From")
went("move")
assert numbers("Into") == was, (was, numbers("Into"))
assert 'the material "Ink line" keep its width' in wm.banner_report()[3], wm.banner_report()
print("test_line_widths_between_scales: ok" + ("" if picture() else " (no GL: numbers only)"))
