"""An Alpha Mask that names a see-through group or switch, Masks While Hidden off: with a layer inside it hidden (or switched out), the ones
shown mask as much as they did, by the group's Opacity and that of the groups between, and under the masks those have; the hidden one
doesn't mask.

The pictures need GL: background runs only build the scene. Run it in a window too:
    OpenAnimate --python tests/test_alpha_mask_group_opacity.py
"""
import oanim
from oanim import _oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
W, H = 480, 270


def make(op, name, into=None):
    ops.layer.select_none()
    layers.active = layers["Back"]
    assert op() == DONE
    layers.active.name = name
    if into:
        put(name, into)
    return layers[name]


def put(name, into):
    if layers[name].parent is None or layers[name].parent.name != into:
        ops.layer.select_none()
        layers.active = layers[name]
        assert ops.layer.move_to_group(group=str(layers[into].id)) == DONE


def box(name, x, size, into=None, color=(1, 1, 1, 1)):
    layer = make(ops.layer.new, name, into)
    layer.add_curve([(x, -.4), (x + size, -.4), (x + size, .4), (x, .4)], closed=True, fill=True)
    layers[name].set_shape_style(0, fill=color, has_outline=False)


def pixel(rgba, x):
    """The colour at document (x, 0)."""
    at = (H // 2 * W + int(W / 2 + x * 90)) * 4
    return tuple(rgba[at:at + 3])


def picture(kind, between, hide):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    layers.active.name = "Back"
    make(ops.layer.new_switch if kind == "switch" else ops.layer.new_group, "G")
    inside = "G"
    if between:
        make(ops.layer.new_group, "Inner", "G")
        inside = "Inner"
        layers["Inner"].opacity = .5
    box("A", -.8, .7, inside)
    box("B", .2, .5, "G")
    if kind == "switch":
        assert ops.layer.switch_set(layer=str(layers["G"].id), child="Inner" if between else "A") == DONE
    elif hide:
        layers["B"].visible = False
    layers["G"].opacity = .4
    box("Paper", -1, 2, color=(0, 0, 1, 1))
    layers.active = layers["Paper"]
    assert ops.mask.add(sources=str(layers["G"].id), kind="ALPHA", mode="SUBTRACT") == DONE
    assert ops.mask.set(index="0", step="0", hidden_masks="0") == DONE
    layers["G"].render_visible = False
    drawn = _oanim.render_kept(W, H, 90.0, 0.0, 0.0, fresh=True, touch=True, final=True)
    return drawn and (pixel(drawn[0], -.45), pixel(drawn[0], .45), pixel(drawn[0], .05))


for between in (False, True):
    whole = picture("group", between, False)
    if whole is None:
        print("alpha mask group opacity: no GL, the pictures weren't checked")
        break
    over_a, over_b, plain = whole
    assert over_a != plain and over_b != plain and max(over_a) - min(over_a) > 20, whole
    for kind in ("group", "switch"):
        a, b, p = picture(kind, between, True)
        assert max(abs(x - y) for x, y in zip(a, over_a)) <= 1, (kind, between, a, over_a)
        assert b == p == plain, (kind, between, b, p)

# A group, or one inside it, kept inside masks of its own goes on masking under them with a layer in it hidden.
for between in (False, True):
    for hide in (False, True):
        assert ops.wm.read_homefile(confirmed="1") == DONE
        layers.active.name = "Back"
        make(ops.layer.new_group, "G")
        if between:
            make(ops.layer.new_group, "Inner", "G")
        inside = "Inner" if between else "G"
        box("A", -.8, .7, inside)
        box("B", .2, .5, "G")
        box("Hole", -.75, .2)
        layers.active = layers[inside]
        assert ops.mask.add(sources=str(layers["Hole"].id), kind="SHAPE", mode="SUBTRACT") == DONE
        layers["Hole"].visible = False
        layers["B"].visible = not hide
        box("Paper", -1, 2, color=(0, 0, 1, 1))
        layers.active = layers["Paper"]
        assert ops.mask.add(sources=str(layers["G"].id), kind="ALPHA", mode="ADD", hidden_masks="0") == DONE
        layers["G"].render_visible = False
        layers["G"].selectable = False
        # (A click goes by the same: the mask's hole, what is left of the group, and the layer hidden.)
        for x, seen in ((-.65, False), (-.2, True), (.45, not hide)):
            ops.layer.select_none()
            layers.active = layers["Back"]
            ops.layer.select_at(x=str(x), y="0")
            assert (layers.active.name == "Paper") == seen, (between, hide, x, layers.active.name)
        drawn = _oanim.render_kept(W, H, 90.0, 0.0, 0.0, fresh=True, touch=True, final=True)
        if drawn:
            blue = (0, 0, 255)
            got = [pixel(drawn[0], x) == blue for x in (-.65, -.2, .45)]
            assert got == [False, True, not hide], (between, hide, got)
print("alpha mask group opacity: ok")
