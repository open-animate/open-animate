"""A live copy's recolour is matched by the original's setup colour, which is its own colour without what an action bone adds
on the frame shown: a colour keyed in the action alone stays swapped as the action plays, and in the copy broken off there.

Run with:  OpenAnimate --background --python tests/test_copy_recolor_under_action.py
"""
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
RED, BLUE, GREEN, YELLOW = (1.0, 0.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0), (0.0, 1.0, 0.0, 1.0), (1.0, 1.0, 0.0, 1.0)


def close(a, b, eps=1e-3):
    return len(a) == len(b) and all(abs(x - y) < eps for x, y in zip(a, b))


for part, path in (("fill", "shapes[0].fill_color"), ("line", "shapes[0].line_color")):
    for main_keys in (False, True):
        assert ops.wm.read_homefile(confirmed="1") == DONE
        doc.frame_current = 0
        ops.layer.new_bone()
        layers.active.name = "Rig"
        ops.armature.bone_add(name="Nod", head_x="0", head_y="0", tail_x="0", tail_y=".9", parent="")
        ops.layer.new()
        art = layers.active
        art.name = "Art"
        art.add_curve([(-.5, -.5), (.5, -.5), (.5, .5), (-.5, .5)], closed=True, fill=True)
        art.set_shape_style(0, **{part: RED})
        if art.parent is None:
            ops.layer.move_to_group(group=str(layers["Rig"].id))
        ops.mesh.select_none()
        if main_keys:
            doc.frame_current = 30
            layers["Art"].set_shape_style(0, **{part: YELLOW})
            layers["Art"].keyframe_insert(path, frame=30)
            doc.frame_current = 0
        layers.active = layers["Rig"]
        layers["Rig"].select_bone("Nod")
        assert ops.anim.action_new(name="Nod", action_bone="1") == DONE
        doc.frame_current = 10
        layers["Rig"].bone_set("Nod", angle=1.0)
        layers["Art"].set_shape_style(0, **{part: BLUE})
        layers["Art"].keyframe_insert(path, frame=10)
        doc.frame_current = 0
        assert ops.anim.action_set(name="") == DONE
        doc.frame_current = 20
        layers["Rig"].bone_set("Nod", angle=1.0)
        doc.frame_current = 0
        layers.active = layers["Art"]
        original = layers.active.id
        assert ops.layer.make_reference() == DONE
        copy = layers.active.id
        swap = {"from": "1,0,0,1", "to": "0,1,0,1", "fill": str(int(part == "fill")),
                "line": str(int(part == "line"))}
        assert ops.layer.reference_swap_color(**swap) == DONE

        def shown(which):
            layer = next(l for l in layers.all() if l.id == which)
            colors = []
            for f in (0, 10, 20):
                doc.frame_current = f
                colors.append(tuple(layer.shape_style(0)[part]))
            return colors

        assert all(close(c, GREEN) for c in shown(copy)), (part, main_keys, shown(copy))
        assert main_keys or close(shown(original)[2], BLUE), shown(original)
        doc.frame_current = 20
        layers.active = next(l for l in layers.all() if l.id == copy)
        assert ops.layer.break_reference() == DONE
        assert all(close(c, GREEN) for c in shown(copy)), (part, main_keys, "broken off", shown(copy))
print("copy recoloured under an action: ok")
