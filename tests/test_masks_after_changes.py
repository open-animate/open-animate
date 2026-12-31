"""What a mask or a place in the draw order names, changed afterwards: a layer a group is clipped to moved into that group (the
app once closed as it drew it), an Alpha Mask's only masking layer deleted (the layer shows whole, and a click finds it), Join
Lines on a layer clipped to the other (the clip stays), a layer placed behind one that is hidden (a PDF has it where a render
has it), and a drawing in a see-through group moved while the group's strokes mask another layer (nothing left where it was).

The pixel checks need GL: background runs only say they were skipped there. Run it in a window (a private copy):
    OpenAnimate --python tests/test_masks_after_changes.py
"""

import contextlib
import pathlib
import re
import tempfile
import zlib

import oanim
from oanim import _oanim

ops, layers = oanim.ops, oanim.data.layers
FIN = {'FINISHED'}
W, H, ZOOM = 300, 240, 40.0
RED, GREEN, BLUE = (1.0, 0.0, 0.0, 1.0), (0.0, 1.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0)


def find(name):
    return next(l for l in layers.all() if l.name == name)


def new():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    layers.active.name = "base"
    layers.active.visible = False


def square(name, lo, hi, color, line=None):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(lo, lo), (hi, hi)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=line is not None, **({"line_width": line} if line else {}))


def pick(name):
    for l in layers.all():
        l.select = False
    layers.active = find(name)


@contextlib.contextmanager
def held_memory():
    """What goes wrong here went on without end: it fails at 3 GB more, not with the computer's memory full."""
    try:
        import resource
        size = int(pathlib.Path("/proc/self/statm").read_text().split()[0]) * resource.getpagesize()
    except (ImportError, OSError):
        yield
        return
    was = resource.getrlimit(resource.RLIMIT_AS)
    resource.setrlimit(resource.RLIMIT_AS, (size + 3 * 2 ** 30, was[1]))
    try:
        yield
    finally:
        resource.setrlimit(resource.RLIMIT_AS, was)


def drawn_steps():
    names = {l.id: l.name for l in layers.all()}
    return [(names[layer], [[names[i] for i in p[1]] for p in pieces]) for layer, pieces in _oanim.draw_order_steps()]


GL = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is not None


def kept(renderer, **how):
    return _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, renderer=renderer, **how)[0]


def fresh():
    return _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)[0]


def same(a, b):
    return all(abs(x - y) <= 3 for x, y in zip(a, b))


# --- A group clipped to two layers, one of them then moved into it: laid on the other only, never on what is in it -----------
new()
square("far", -2.0, -0.5, BLUE)
square("near", -1.0, 1.0, GREEN)
square("pat", -1.5, 1.5, RED)
pick("pat")
assert ops.layer.group() == FIN
layers.active.name = "G"
assert ops.mask.clip_to_layers(layer="G", sources="far|near") == FIN
assert ("pat", [["near"]]) in drawn_steps(), drawn_steps()
pick("near")
with held_memory():
    assert ops.layer.move_to_group(group=str(find("G").id)) == FIN
    steps = drawn_steps()
assert ("pat", [["far"]]) in steps, steps
assert not any("near" in on for _, pieces in steps for on in pieces), steps
if GL:
    assert kept(901, touch=True)

# --- An Alpha Mask whose masking layer is deleted masks nothing: the layer is there to click, and is redrawn where it goes ----
renderer = 910
for settings in ({}, {"shape": "FILLS_ONLY"}, {"grow": "-4"}, {"filled": "1"}):
    new()
    square("src", -1.0, 1.0, GREEN)
    square("top", -1.8, 1.8, RED)
    assert ops.mask.add(layer="top", sources="src", kind="ALPHA", mode="ADD", **settings) == FIN
    pick("src")
    assert ops.layer.delete() == FIN
    assert [l.name for l in oanim.layers_at((1.5, 0.01))] == ["top"], ("a click finds it", settings)
    if GL:
        renderer += 1
        kept(renderer, touch=True)
        find("top").location_x += 0.8
        assert same(kept(renderer, touch=True), fresh()), ("redrawn where it goes", settings)
# One hidden instead still hides it, as before; and with another masking layer left, that one alone masks.
new()
square("src", -1.0, 0.0, GREEN)
square("other", 0.2, 1.0, GREEN)
square("top", -1.8, 1.8, RED)
assert ops.mask.add(layer="top", sources="src", kind="ALPHA", mode="ADD") == FIN
assert ops.mask.add(layer="top", sources="other", card="0", verb="ADD") == FIN
pick("src")
assert ops.layer.delete() == FIN
assert "top" in [l.name for l in oanim.layers_at((0.5, 0.5))] and "top" not in [l.name for l in oanim.layers_at((-0.5, -0.5))]

# A clip whose only layer is deleted still hides what it clipped.
for kind in ("SHAPE", "ALPHA"):
    new()
    square("dress", -1.0, 1.0, GREEN)
    square("pattern", -1.8, 1.8, RED)
    assert ops.mask.clip_to_layers(layer="pattern", sources="dress", kind=kind) == FIN
    pick("dress")
    assert ops.layer.delete() == FIN
    assert oanim.layers_at((0.01, 0.01)) == [], ("a clip to nothing", kind)

# --- Join Lines leaves a clip to the other layer as it is, its own mask beside it ----------------------------------------------
new()
square("dress", -1.0, 1.0, GREEN, 0.2)
square("pattern", -2.0, 2.0, RED, 0.2)
assert ops.mask.clip_to_layers(layer="pattern", sources="dress") == FIN
clip = find("pattern").masks[0]
assert ops.mask.join_lines(layers="pattern|dress") == FIN
masks = find("pattern").masks
assert clip in masks and len(masks) == 2, masks
assert ops.mask.join_lines(layers="pattern|dress") in (FIN, {'CANCELLED'})
assert len(find("pattern").masks) == 2, "joined again: no third"

# --- Behind a hidden layer: in its own place, in a PDF (where the hidden one is written too, off) as in a render ---------------
new()
square("a", -1.5, 0.0, BLUE)
square("b", -1.0, 1.0, GREEN)
square("c", -0.5, 1.5, RED)
assert ops.layer.draw_order_set(layer="c", mode="BEHIND", target="a") == FIN


def colours():
    """The fills of the PDF's page, in the order they are painted."""
    with tempfile.TemporaryDirectory(prefix="oanim_masks_after_") as folder:
        path = pathlib.Path(folder) / "a.pdf"
        assert ops.export.pdf(filepath=str(path)) == FIN
        data = path.read_bytes()
    text = b"\n".join(zlib.decompress(m.group(1)) for m in re.finditer(rb">>\nstream\n(.*?)\nendstream", data, re.S))
    names = {(0.0, 0.0, 1.0): "a", (0.0, 1.0, 0.0): "b", (1.0, 0.0, 0.0): "c"}
    found = [tuple(float(v) for v in m.groups()) for m in re.finditer(rb"([\d.]+) ([\d.]+) ([\d.]+) rg\b", text)]
    return [names[c] for c in found if c in names]


assert colours() == ["c", "a", "b"], ("behind the one it names", colours())
find("a").visible = False
assert [n for n in colours() if n != "a"] == ["b", "c"] and "a" in colours(), ("that one hidden", colours())
find("a").visible = True
find("b").visible = False
assert [n for n in colours() if n != "b"] == ["c", "a"] and "b" in colours(), ("another hidden", colours())

# --- A drawing with no line in a see-through group whose strokes mask another layer, moved: gone from where it was --------------
if GL:
    for shape in ("STROKES_ONLY", "FILLS_ONLY"):
        new()
        square("in", -0.4, 0.4, GREEN)
        find("in").location_y = -1.0
        pick("in")
        assert ops.layer.group() == FIN
        layers.active.name = "G"
        find("G").opacity = 0.5
        square("top", 1.0, 1.8, RED)
        while find("top").parent:
            ops.layer.move_to_group(group="0")
        while layers.all()[0].name != "top":
            assert ops.layer.move_up() == FIN
        assert ops.mask.add(layer="top", sources="G", kind="ALPHA", mode="ADD", shape=shape) == FIN
        renderer += 1
        kept(renderer, touch=True)
        find("in").location_y += 1.2
        assert same(kept(renderer, touch=True), fresh()), ("nothing left where it was", shape)
    print("masks after changes: in a window")
else:
    print("masks after changes: no GL, pixels skipped")

print("masks after changes: ok")
