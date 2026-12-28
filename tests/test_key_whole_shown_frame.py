"""Key Whole Drawing gives the other points a key wherever some points' keys are duplicated or moved: the frame shown, between
keys, is worked out again after, so it shows what it does when reached again, and so does the step's undo and redo.

Run with:  OpenAnimate --background --python tests/test_key_whole_shown_frame.py
"""
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
AT = 4


def shown():
    return [tuple(round(v, 6) for v in p[:2]) for p in layer.points]


def scene():
    """Three points keyed on 0, 12 and 20, each its own way, and only the first one's keys picked on 12."""
    global layer
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current = True, 0
    assert ops.layer.new() == DONE
    layer = layers.active
    layer.add_curve([(-.5, 0), (.5, 0), (0, .6)], closed=True, fill=True)
    assert layer.key_whole_drawing
    for f, by in ((12, (.2, .3, -.2)), (20, (.5, .4, -.6))):
        doc.frame_current = f
        for i, (x, y) in enumerate(((-.5, 0), (.5, 0), (0, .6))):
            layer.set_point(i, (x + by[i], y - by[i]))
        ops.mesh.select_none()
    doc.frame_current = AT
    layer.select_points([0])


for how in ("duplicate", "move"):
    scene()
    assert ops.anim.keys_select(frame_start="12", selected_only="1") == DONE
    was = shown()
    step = ops.anim.keys_duplicate if how == "duplicate" else ops.anim.keys_offset
    assert step(frames="3") == DONE
    after = shown()
    doc.frame_current = 0
    doc.frame_current = AT
    assert after == shown() != was, (how, was, after, shown())
    assert ops.ed.undo() == DONE and shown() == was, (how, was, shown())
    assert ops.ed.redo() == DONE and shown() == after, (how, after, shown())
print("key whole shown frame: ok")
