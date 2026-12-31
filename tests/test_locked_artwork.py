"""A locked layer keeps its artwork whatever would change it from elsewhere: shapes pasted or moved into it, a live copy's
changes pushed to it, a gradient's stops and a text's letters. Each says that it is locked, and makes no undo step.

Run with:  OpenAnimate --background --python tests/test_locked_artwork.py
"""

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE, STOPPED = {'FINISHED'}, {'CANCELLED'}


def refused(name, run, look, first=lambda: None):
    """`run` changes `name` when it isn't locked, and nothing when it is."""
    for locked in (True, False):
        layers[name].locked = locked
        first()
        was, steps = look(), len(wm.undo_history()[0])
        done = run()
        if locked:
            said = wm.banner_report()[3]
            assert done == STOPPED and look() == was, (name, done, was, look())
            assert '"%s" is locked' % name in said, said
            assert len(wm.undo_history()[0]) == steps, "no undo step"
        else:
            assert done == DONE and look() != was, (name, done, was)


def square(name, x):
    ops.layer.new()
    layer = layers.active
    layer.name = name
    layer.add_curve([(x, 0), (x + .5, 0), (x + .5, .5), (x, .5)], closed=True, fill=True)
    return layer


def picked(name):
    ops.layer.select_none()
    layers.active = layers[name]
    ops.mesh.select_all()


doc.frame_current = 0
square("Art", 0)
square("Other", 1)

# --- Shapes: pasted, and moved in from another drawing ------------------------------------------------------------------------
picked("Other")
assert ops.mesh.copy() == DONE


def active(name):
    ops.layer.select_none()
    layers.active = layers[name]


refused("Art", ops.mesh.paste, lambda: layers["Art"].shape_count, lambda: active("Art"))
refused("Art", lambda: ops.mesh.move_to_layer(target="Art"),
        lambda: (layers["Art"].shape_count, layers["Other"].shape_count), lambda: picked("Other"))

# --- A live copy's changes pushed to it -----------------------------------------------------------------------------------------
layers.active = layers["Art"]
assert ops.layer.make_reference() == DONE
layers.active.name = "Copy"
assert ops.layer.reference_set(edit_points="1") == DONE
layers["Copy"].set_point(0, (-.4, -.3))
doc.frame_current = 1
doc.frame_current = 0
refused("Art", lambda: ops.layer.reference_apply(kind="ALL"), lambda: [tuple(p[:2]) for p in layers["Art"].shown()[0]],
        lambda: active("Copy"))

# --- A gradient's stops, though one can still be picked, and a text ---------------------------------------------------------------
ops.layer.select_none()
assert ops.layer.new_gradient() == DONE
layers.active.name = "Sky"


def stops():
    return repr(layers["Sky"].gradient["stops"])


assert ops.gradient.stop_add() == DONE
for run in (ops.gradient.stop_add, lambda: ops.gradient.stop_set(stop="0", color="#ff8000"), ops.gradient.stops_reverse,
            lambda: ops.gradient.span_set(span="0", midpoint="0.3"), lambda: ops.gradient.stop_move(stop="0", to="1"),
            ops.gradient.stop_remove):
    refused("Sky", run, stops)
layers["Sky"].locked = True
assert ops.gradient.pick(stop="1") == DONE
ops.layer.select_none()
assert ops.layer.new_text(text="Hi") == DONE
layers.active.name = "Words"
refused("Words", lambda: ops.text.style_set(bold="TOGGLE"), lambda: repr(layers["Words"].text_runs))
refused("Words", ops.text.convert_to_vectors, lambda: layers["Words"].type)

print("locked artwork: ok")
