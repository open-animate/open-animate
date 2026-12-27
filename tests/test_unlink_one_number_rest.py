"""Unlink of one number of a location: where the side read has no keys, the number stays where the link had it, also
once the side read rests elsewhere than as they were linked.

Run with:  OpenAnimate --background --python tests/test_unlink_one_number_rest.py
"""

import json

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


for rest_a, rest_b, factor in ((0.0, 0.0, 1), (0.1, 0.3, 1), (0.1, 0.3, 2), (0.1, 0.3, -1)):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    a = layers.active
    a.name = "Leader"
    a.location_x = rest_a
    ops.layer.new()
    b = layers.active
    b.name = "Follower"
    b.location_x = rest_b
    doc.frame_current = 20
    b.location_y = 1.0
    look(0)
    target = dict(layer=str(b.id), path="position", component="0")
    assert ops.anim.driver_add(vars=json.dumps([{"name": "v", "layer": a.id, "path": "position", "component": 0}]),
                               expression="v * %d" % factor, **target) == FIN
    assert ops.anim.driver_two_way(**target) == FIN
    look(0)
    a.location_x = rest_a + 0.5
    look(10)
    before = (b.location_x, b.location_y)
    assert abs(before[0] - (rest_b + 0.5 * factor)) < 1e-5, before
    assert ops.anim.driver_unlink(**target) == FIN
    for frame in (0, 10, 20):
        look(frame)
        assert abs(b.location_x - before[0]) < 1e-5, (rest_a, rest_b, factor, frame, b.location_x, before[0])
    look(10)
    assert abs(b.location_y - before[1]) < 1e-5
print("test_unlink_one_number_rest: OK")
