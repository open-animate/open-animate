"""Keys pasted into a layer with one number of its Location 2-Way Linked: that number goes to the layer it is linked with, whose keys
the link plays, and it is said; the other number is the layer's own. Keys copied where the link gave the number bring only the other.
Linked in part or whole, the keys play there as they did, and one worth what shows already comes too.

Run with:  OpenAnimate --background --python tests/test_paste_keys_one_number_linked.py
"""
import json

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
FIN = {"FINISHED"}


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def near(value, wanted):
    return abs(value - wanted) < 1e-5


def named(name):
    return next(layer for layer in layers.all() if layer.name == name)


def only(name):
    for layer in layers.all():
        layer.selected = layer.name == name
    layers.active = named(name)


def copy_keys(name, *frames):
    only(name)
    assert ops.anim.keys_select(frame_start=str(frames[0]), frame_end=str(frames[-1])) == FIN
    assert ops.anim.keys_copy() == FIN


def scene(factor=1, part=0):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    layers.active.name = "Leader"
    for name in ("Follower", "Other"):
        ops.layer.new()
        layers.active.name = name
    for frame, x, y in ((5, .3, .1), (15, -.4, .6)):
        doc.frame_current = frame
        named("Other").location_x, named("Other").location_y = x, y
    doc.frame_current = 20
    named("Leader").location_x = named("Leader").location_y = .2
    look(0)
    target = dict(layer=str(named("Follower").id), path="position", component=str(part))
    source = {"name": "v", "layer": named("Leader").id, "path": "position", "component": part}
    assert ops.anim.driver_add(vars=json.dumps([source]), expression=f"v * {factor}", **target) == FIN
    assert ops.anim.driver_two_way(**target) == FIN
    look(0)


def at(name, frame):
    look(frame)
    return named(name).location_x, named(name).location_y


for auto in (True, False):
    for factor in (1, -2):
        for part in (0, 1):
            scene(factor, part)
            copy_keys("Other", 5, 15)
            doc.auto_key = auto
            only("Follower")
            doc.frame_current = 8
            assert ops.anim.keys_paste() == FIN
            said = wm.banner_report()[3]
            assert "Follower" in said and "Leader" in said and "2-Way Linked" in said, said
            for frame, shown in ((8, (.3, .1)), (18, (-.4, .6))):
                got, leads = at("Follower", frame), at("Leader", frame)
                assert near(got[0], shown[0]) and near(got[1], shown[1]), (auto, factor, part, frame, got)
                assert near(leads[part], shown[part] / factor), (leads, factor, part)
            # The leader's key after them is as it was.
            assert near(at("Leader", 20)[0], .2) and near(at("Leader", 20)[1], .2)
            assert ops.ed.undo() == FIN
            assert [k["frame"] for k in named("Leader").keyframes("position")] == [0, 20]

# --- The follower's own keys copied: their linked number is the leader's to say, so only the other is pasted -----------------------------
scene()
doc.frame_current = 4
named("Follower").location_y = .5
look(0)
doc.frame_current = 4
named("Leader").location_x = -.3
copy_keys("Follower", 4)
doc.frame_current = 12
was, told = at("Leader", 12), wm.banner_report()[0]
only("Follower")
assert ops.anim.keys_paste() == FIN
assert wm.banner_report()[0] == told and at("Leader", 12) == was
assert near(at("Follower", 12)[1], .5) and near(at("Follower", 12)[0], was[0])

# --- As they played: their interpolation comes along, and a key worth what shows meanwhile isn't left out ----------------------------------
NUMBERS = {"rotation": ["rotation"], "opacity": ["opacity"], "position": ["location_x", "location_y"], "scale": ["scale_x", "scale_y"]}
for path, parts in (("rotation", (0,)), ("opacity", (0,)), ("scale", (0, 1)), ("position", (0,)), ("position", (0, 1))):
    for interp in ("STEP", "BOUNCE"):
        for middle in (.6, 0):
            assert ops.wm.read_homefile(confirmed="1") == FIN
            doc.auto_key = True
            layers.active.name = "Leader"
            for name in ("Follower", "Other"):
                ops.layer.new()
                layers.active.name = name
            for frame, value in ((5, .3), (15, middle), (25, .2)):
                doc.frame_current = frame
                for i, number in enumerate(NUMBERS[path]):
                    setattr(named("Other"), number, value * (i + 1))
            for frame in (5, 15, 25):
                named("Other").keyframe_set(path, frame, interp=interp)
            look(0)
            for part in parts:
                target = dict(layer=str(named("Follower").id), path=path, component=str(part))
                source = {"name": "v", "layer": named("Leader").id, "path": path, "component": part}
                assert ops.anim.driver_add(vars=json.dumps([source]), expression="v", **target) == FIN
                assert ops.anim.driver_two_way(**target) == FIN
            look(0)
            copy_keys("Other", 5, 25)
            only("Follower")
            doc.frame_current = 5
            assert ops.anim.keys_paste() == FIN
            for frame in range(5, 28):
                look(frame)
                for number in NUMBERS[path]:
                    wanted, got = getattr(named("Other"), number), getattr(named("Follower"), number)
                    assert near(got, wanted), (path, parts, interp, middle, frame, number, got, wanted)
print("test_paste_keys_one_number_linked: ok")
