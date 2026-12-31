"""A shape's colour, and a Joint Patch's Length, changed on a frame where an action bone plays an action into it: what was
given shows there again after another frame was looked at, whether it has keys on the timeline being edited or not yet, and
frame 0 stays as it was. What shows stops at 0 and 1; what the keys hold before the action's part does not, and no colour
or Length outside 0 to 1 is left in the setup.

Run with:  OpenAnimate --background --python tests/test_color_keys_under_action.py
"""
import json
import pathlib
import tempfile
import zipfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
FILL, LINE = "shapes[0].fill_color", "shapes[0].line_color"
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_color_under_action_"))


class TEST_OT_push(oanim.types.Operator):
    """Makes an undo step of what was done since the last."""
    idname = "test.push"
    label = "Push"

    def execute(self, context):
        return {'FINISHED'}


oanim.utils.register_class(TEST_OT_push)


def close(a, b, eps=1e-3):
    a, b = (a if isinstance(a, (tuple, list)) else (a,)), (b if isinstance(b, (tuple, list)) else (b,))
    return len(a) == len(b) and all(abs(x - y) < eps for x, y in zip(a, b))


def push():
    assert ops.test.push() == DONE


def go(f):
    doc.frame_current = f


def art():
    return layers["Art"]


def color(path=FILL):
    return tuple(art().shape_style(0)["fill" if path == FILL else "line"])


def give(value, path=FILL):
    art().set_shape_style(0, **{"fill" if path == FILL else "line": value})


def keys(path=FILL):
    return [k["frame"] for k in art().keyframes(path)]


def key(layer, path):
    if not layer.keyframes(path):
        assert ops.anim.keyframe_toggle(layer=str(layer.id), paths=path) == DONE
    push()


def turn(angle):
    layers["Rig"].bone_set("Low", angle=angle)
    push()


def rig(setup=(1.0, 0.0, 0.0, 1.0)):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key = True
    go(0)
    ops.layer.new_bone()
    layers.active.name = "Rig"
    ops.armature.bone_add(name="Low", head_x="0", head_y="0", tail_x="0", tail_y="-.9", parent="")
    ops.layer.new()
    layers.active.name = "Art"
    art().add_curve([(-.5, -.5), (.5, -.5), (.5, .5), (-.5, .5)], closed=True, fill=True)
    art().set_shape_style(0, fill=setup, line=setup, line_width=.02)
    if art().parent is None:
        ops.layer.move_to_group(group=str(layers["Rig"].id))
    push()


def action(set_there, path):
    """An action of the bone's, in which `path` is keyed on frame 10 where the bone is turned by 1."""
    layers.active = layers["Rig"]
    layers["Rig"].select_bone("Low")
    assert ops.anim.action_new(name="Low", action_bone="1") == DONE
    go(10)
    layers["Rig"].bone_set("Low", angle=1.0)
    push()
    set_there()
    push()
    key(art(), path)
    go(0)
    assert ops.anim.action_set(name="") == DONE
    push()


def saved():
    path = folder / "saved.oanim"
    assert ops.wm.save_copy(filepath=str(path)) == DONE
    return zipfile.ZipFile(path).read("document.json").decode()


def shape_saved():
    return [s for layer in walk(json.loads(saved())["document"]["layers"]) for s in layer.get("drawing", layer).get("shapes", [])][0]


def walk(items):
    for layer in items:
        yield layer
        yield from walk(layer.get("children", []))


PLAYED, GIVEN = (.3, .4, .2, 1.0), (.5, .5, .5, 1.0)

# --- With keys on the main timeline: the key takes more than 1 where the action takes some away -------------------
for path in (FILL, LINE):
    rig()
    go(30)
    key(art(), path)
    go(0)
    action(lambda: give(PLAYED, path), path)
    setup = color(path)
    go(20)
    turn(1.0)
    assert close(color(path), PLAYED), color(path)
    give(GIVEN, path)
    push()
    assert close(color(path), GIVEN), color(path)
    go(0)
    assert close(color(path), setup), (color(path), setup)
    go(20)
    assert close(color(path), GIVEN), (path, "came back", color(path), art().keyframes(path))
    assert keys(path) == [0, 20, 30], keys(path)
    # What is drawn from it too: a live copy, and a file exported.
    assert ops.export.svg(filepath=str(folder / "frame.svg")) == DONE
    drawn = (folder / "frame.svg").read_text(encoding="utf-8").lower()
    assert "#808080" in drawn or "#7f7f7f" in drawn, drawn[:600]
    layers.active = art()
    assert ops.layer.make_reference() == DONE
    copy = layers.active
    for f in (0, 20):
        go(f)
        assert close(tuple(copy.shape_style(0)["fill" if path == FILL else "line"]), color(path)), f

# --- What shows stops at 1; given less there, that is what comes back, and looking on changes no key --------------
rig(setup=(.2, .2, .2, 1.0))
go(30)
key(art(), FILL)
go(20)
give((.6, .2, .2, 1.0))
push()
go(0)
action(lambda: give((1.0, .2, .2, 1.0)), FILL)
go(20)
turn(1.0)
assert close(color(), (1.0, .2, .2, 1.0)), color()
before = art().keyframes(FILL)
for f in (0, 20, 10, 20):
    go(f)
    push()
assert art().keyframes(FILL) == before and close(color(), (1.0, .2, .2, 1.0)), (before, art().keyframes(FILL))
give((.7, .2, .2, 1.0))
push()
assert close(color(), (.7, .2, .2, 1.0)), color()
go(0)
go(20)
assert close(color(), (.7, .2, .2, 1.0)), ("less than what shows came back", color(), art().keyframes(FILL))

# (And with the bone turned after it was given, before anything took it in.)
go(30)
go(20)
give((.4, .2, .2, 1.0))
layers["Rig"].bone_set("Low", angle=1.0)
push()
go(0)
go(20)
assert close(color(), (.4, .2, .2, 1.0)), ("given, then the bone turned", color())

# (And given once the bone is turned to where what shows no longer stops at 1.)
rig(setup=(.2, .2, .2, 1.0))
go(30)
key(art(), FILL)
go(20)
give((.6, .2, .2, 1.0))
push()
go(0)
action(lambda: give((1.0, .2, .2, 1.0)), FILL)
go(20)
turn(1.0)
go(30)
go(20)
assert close(color(), (1.0, .2, .2, 1.0)), color()
turn(-.5)
assert .9 < color()[0] < .99, color()
give((.35, .2, .2, 1.0))
push()
assert close(color(), (.35, .2, .2, 1.0)), ("given after it stopped at 1", color())
go(0)
go(20)
assert close(color(), (.35, .2, .2, 1.0)), color()

# --- With no keys on the main timeline yet: keyed there, as an opacity is, and frame 0 stays ----------------------
for path in (FILL, LINE):
    for angle in (1.0, .5):
        rig()
        action(lambda: give(PLAYED, path), path)
        setup = color(path)
        go(20)
        turn(angle)
        give(GIVEN, path)
        push()
        go(0)
        assert close(color(path), setup), ("frame 0 changed", color(path), setup)
        go(20)
        assert close(color(path), GIVEN) and keys(path) == [0, 20], (color(path), art().keyframes(path))
# Where no action plays into it, a colour is still keyed by hand first.
go(0)
rig()
go(20)
give(GIVEN)
push()
assert keys() == [], keys()

# --- With Auto Keying off it goes into the setup: where it was put if a colour can do that, and never past one -----
rig()
action(lambda: give((.6, .2, .2, 1.0)), FILL)
go(20)
turn(.5)
doc.auto_key = False
shown = color()
wanted = (shown[0] - .1, shown[1] + .1, shown[2] + .1, 1.0)
give(wanted)
push()
went = color()
go(0)
setup = color()
assert all(0.0 <= v <= 1.0 for v in setup) and setup[0] < 1.0, setup
go(20)
assert close(color(), wanted, 5e-3), (color(), wanted, setup)
rig()
action(lambda: give(PLAYED), FILL)
go(20)
turn(1.0)
doc.auto_key = False
give(GIVEN)
push()
# (Saved before another frame is gone to, and after.)
for f in (20, 0):
    go(f)
    shape = shape_saved()
    parts = shape["style"]["fill"]
    assert all(0.0 <= v <= 1.0 for v in parts), (f, parts)
    assert f == 20 or all(0.0 <= v <= 1.0 for v in color()), color()
doc.auto_key = True

# --- A Joint Patch's Length the same ------------------------------------------------------------------------------
for auto in (True, False):
    rig()
    for name, y in (("top", .9), ("low", -.9)):
        ops.layer.new()
        layers.active.name = name
        layers.active.add_curve([(-.2, 0), (.2, 0), (.2, y), (-.2, y)], closed=True, fill=True)
        layers.active.set_shape_style(0, line=(0, 0, 0, 1), line_width=.03)
        if layers.active.parent is None:
            ops.layer.move_to_group(group=str(layers["Rig"].id))
    assert ops.mask.joint_add(layers="top|low", crease="ALWAYS", length="1", side="0.5") == DONE
    push()
    patch = lambda: oanim.data.joint_patches[0]
    number = str(patch()["id"])
    owner = next(l for l in layers.all() if l.name == patch()["layers"][0] or l.id == patch()["layers"][0])
    path = "joint_patches[%s].length" % number
    layers.active = layers["Rig"]
    layers["Rig"].select_bone("Low")
    assert ops.anim.action_new(name="Low", action_bone="1") == DONE
    go(10)
    layers["Rig"].bone_set("Low", angle=1.0)
    push()
    assert ops.anim.keyframe_toggle(layer=str(owner.id), paths=path) == DONE
    assert ops.mask.joint_set(patch=number, length=".3") == DONE
    go(0)
    assert ops.anim.action_set(name="") == DONE
    go(20)
    turn(1.0)
    assert close(patch()["length"], .3), patch()
    doc.auto_key = auto
    assert ops.mask.joint_set(patch=number, length=".8") == DONE
    push()
    go(0)
    assert 0.0 <= patch()["length"] <= 1.0, ("Length on frame 0", patch()["length"])
    go(20)
    if auto:
        assert close(patch()["length"], .8), ("Length came back", patch()["length"])
        go(0)
        assert close(patch()["length"], 1.0), patch()["length"]
    doc.auto_key = True
print("color keys under an action: ok")
