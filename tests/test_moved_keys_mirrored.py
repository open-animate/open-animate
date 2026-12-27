"""Keyed shapes put into a layer mirrored, or sized one way more than the other, look on their keyed frames as they did:
their handles' keys (a turn and a length) turn over with the mirror and lean with the squash, and the paths their points
take bend the same way.

Run with:  OpenAnimate --background --python tests/test_moved_keys_mirrored.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
oanim._oanim.new_keys_corners_set(False)  # point keys with path handles, whose paths curve
FIN = {'FINISHED'}
FRAMES = (0, 5, 8, 12, 16)


def named(name):
    return next(l for l in layers.all() if l.name == name)


def look(name, shape, frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame
    layer = named(name)
    return [layer.to_document(p) for p in layer.evaluated_outline(shape, 24)[0]]


def off(was, now):
    assert len(was) == len(now), (len(was), len(now))
    return max(math.dist(p, q) for p, q in zip(was, now))


def new_file(turned, sizes):
    """A circle keyed turned on 8 and on 16 with a point's path bent, and an empty-looking layer to put it in."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    assert ops.layer.new() == FIN
    layers.active.name = "From"
    named("From").add_primitive("CIRCLE", [(-0.5, -0.5), (0.5, 0.5)], fill=True)
    for frame, angle in ((8, "70"), (16, "-100")):
        doc.frame_current = frame
        assert ops.mesh.select_all() == FIN
        assert ops.mesh.rotate(angle=angle) == FIN
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    layers.active.name = "To"
    to = named("To")
    to.add_primitive("BOX", [(-0.9, -0.3), (-0.6, 0.2)], fill=True)
    to.rotation = turned
    to.scale_x, to.scale_y = sizes
    assert ops.mesh.select_none() == FIN


# A mirror and an even size carry every frame exactly; a squash the keyed ones (between them handles turn evenly).
for turned, sizes, frames in ((0.0, (-1.0, 1.0), FRAMES), (0.4, (-1.5, 1.5), FRAMES), (0.8, (1.2, 1.2), FRAMES),
                              (0.0, (1.0, 0.6), (0, 8, 16)), (0.3, (-1.0, 0.5), (0, 8, 16))):
    for way in ("move", "paste"):
        for on in (0, 8):
            new_file(turned, sizes)
            layers.active = named("From")
            point = named("From").points[0]
            assert ops.anim.motion_path_handle(layer=str(named("From").id), point=str(named("From").point_ids[0]), frame="8", side="OUT",
                                               x=repr(point[0] + 0.3), y=repr(point[1] - 0.5)) == FIN
            was = {f: look("From", 0, f) for f in frames}
            doc.frame_current = on
            layers.active = named("From")
            assert ops.mesh.select_all() == FIN
            if way == "move":
                assert ops.mesh.move_to_layer(target="To") == FIN
            else:
                assert ops.mesh.copy() == FIN
                layers.active = named("To")
                assert ops.mesh.paste(keyframes="1", keep_look="1") == FIN
            for f in frames:
                far = off(was[f], look("To", 1, f))
                assert far < 2e-3, (way, "on", on, "turned", turned, "sizes", sizes, "frame", f, "off by", far)
print("ok")
