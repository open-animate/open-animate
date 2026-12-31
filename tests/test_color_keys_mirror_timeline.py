"""Mirror X gives a shape's look to its other side when it is changed, not when a colour with keys shows another because the
timeline, the frame, or how far an action bone is turned changed: opening and closing an action, turning its bone,
renaming it and undoing leave the other side as it was, its fill and its line. A colour given goes over as before.

Run with:  OpenAnimate --background --python tests/test_color_keys_mirror_timeline.py
"""
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
RED, BLUE, GREEN = (1.0, 0.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0), (0.0, 1.0, 0.0, 1.0)


class TEST_OT_push(oanim.types.Operator):
    """Makes an undo step of what was done since the last."""
    idname = "test.push"
    label = "Push"

    def execute(self, context):
        return {'FINISHED'}


oanim.utils.register_class(TEST_OT_push)


def close(a, b, eps=1e-3):
    return len(a) == len(b) and all(abs(x - y) < eps for x, y in zip(a, b))


def look(name):
    style = layers[name].shape_style(0)
    return tuple(style["fill"]) + tuple(style["line"])


def push():
    assert ops.test.push() == DONE


def rig():
    """Ear_L and Ear_R, both red, in a bone layer whose bone `Nod` plays an action in which Ear_L alone turns blue."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    doc.auto_key = True
    ops.layer.new_bone()
    layers.active.name = "Rig"
    ops.armature.bone_add(name="Nod", head_x="0", head_y="0", tail_x="0", tail_y=".9", parent="")
    for name, x in (("Ear_L", -.8), ("Ear_R", .8)):
        ops.layer.new()
        layers.active.name = name
        w = .3 if x < 0 else -.3
        layers.active.add_curve([(x - w, -.3), (x + w, -.3), (x + w, .3), (x - w, .3)], closed=True, fill=True)
        layers.active.set_shape_style(0, fill=RED, line=RED, line_width=.05)
        if layers.active.parent is None:
            ops.layer.move_to_group(group=str(layers["Rig"].id))
    push()
    layers.active = layers["Rig"]
    layers["Rig"].select_bone("Nod")
    assert ops.anim.action_new(name="Nod", action_bone="1") == DONE
    doc.frame_current = 10
    layers["Rig"].bone_set("Nod", angle=1.0)
    for part in ("fill", "line"):
        layers["Ear_L"].set_shape_style(0, **{part: BLUE})
        layers["Ear_L"].keyframe_insert("shapes[0].%s_color" % part, frame=10)
    push()
    doc.frame_current = 0
    assert ops.anim.action_set(name="") == DONE
    doc.frame_current = 20
    layers["Rig"].bone_set("Nod", angle=1.0)
    push()
    doc.frame_current = 0
    layers.active = layers["Ear_L"]
    assert ops.layer.mirror_x_set(on="1") == DONE
    push()
    assert look("Ear_R") == RED + RED and look("Ear_L") == RED + RED


def still(what):
    push()
    here = doc.frame_current
    for f in (here, 0, 20):
        doc.frame_current = f
        push()
        assert close(look("Ear_R"), RED + RED), (what, f, look("Ear_R"))
    doc.frame_current = here


# --- The action opened and closed, on frames where it plays or not --------------------------------------------------
for opened in (0, 10, 20):
    for closed in (0, 10, 20):
        rig()
        doc.frame_current = opened
        assert ops.anim.action_set(name="Nod", layer=str(layers["Rig"].id)) == DONE
        push()
        doc.frame_current = closed
        assert ops.anim.action_set(name="") == DONE
        still(("opened on", opened, "closed on", closed))
        doc.frame_current = 20
        assert close(look("Ear_L"), BLUE + BLUE), look("Ear_L")

# (Opened and closed on the frame shown, that alone a step, with a line width of the right ear's own: what goes over takes
# the whole style along.)
def own_width():
    """The right ear's line narrower, given with Mirror X off."""
    active = layers.active
    layers.active = layers["Ear_R"]
    for on in ("0", "1"):
        assert ops.layer.mirror_x_set(on=on) == DONE
        push()
        if on == "0":
            layers["Ear_R"].set_shape_style(0, line_width=.02)
            push()
    layers.active = active
    assert abs(layers["Ear_L"].shape_style(0)["line_width"] - .05) < 1e-6


def width_kept(what):
    assert abs(layers["Ear_R"].shape_style(0)["line_width"] - .02) < 1e-6, (what, layers["Ear_R"].shape_style(0)["line_width"])


rig()
own_width()
for frame in (10, 10, 20, 20):
    doc.frame_current = frame
    push()
    assert ops.anim.action_set(name="Nod", layer=str(layers["Rig"].id)) == DONE
    push()
    assert close(look("Ear_L"), BLUE + BLUE) and close(look("Ear_R"), RED + RED), ("opened there", frame, look("Ear_R"))
    width_kept(("opened there", frame))
    assert ops.anim.action_set(name="") == DONE
    push()
    assert close(look("Ear_R"), RED + RED), ("closed there", frame, look("Ear_R"))
    width_kept(("closed there", frame))

# --- Its bone turned on the frame shown, the action renamed, and undone ---------------------------------------------
rig()
doc.frame_current = 20
push()
own_width()
layers.active = layers["Rig"]
layers["Rig"].select_bone("Nod")
for angle, what in ((28.6, "the bone turned"), (-28.6, "turned back")):
    assert ops.armature.rotate(angle=str(angle)) == DONE
    push()
    assert close(look("Ear_L"), BLUE + BLUE, .02) == (angle < 0), (what, look("Ear_L"))
    assert close(look("Ear_R"), RED + RED), (what, "there", look("Ear_R"))
    width_kept(what)
    still(what)
# (An action bone's action is named as the bone is.)
layers["Rig"].bone_set("Nod", name="Bow")
still("renamed")
width_kept("renamed")
assert close(look("Ear_L"), BLUE + BLUE), look("Ear_L")
layers["Ear_L"].opacity = .5
push()
for _ in range(3):
    ops.ed.undo()
    still("undone")

# --- A colour given on either still goes over -----------------------------------------------------------------------
rig()
layers["Ear_L"].set_shape_style(0, fill=GREEN)
push()
assert close(look("Ear_R"), GREEN + RED), look("Ear_R")
rig()
doc.frame_current = 20
push()
layers["Ear_L"].set_shape_style(0, line=GREEN)
push()
assert close(look("Ear_L"), BLUE + GREEN) and close(look("Ear_R")[4:], GREEN), (look("Ear_L"), look("Ear_R"))
assert close(look("Ear_R")[:4], RED), ("only what was given", look("Ear_R"))
rig()
doc.frame_current = 20
push()
layers["Ear_L"].set_shape_style(0, fill=GREEN)
push()
assert close(look("Ear_R"), GREEN + RED), ("nor the line, blue in the action", look("Ear_R"))
print("color keys mirrored, timelines: ok")
