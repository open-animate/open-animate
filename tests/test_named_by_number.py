"""Things named by numbers: a panel says which one it means by its id, written "#12", which no name is taken for. Said as a
plain "12" it was looked up as a name first, so where one thing was named with another's number, the other was changed.

Run with:  OpenAnimate --background --python tests/test_named_by_number.py
"""

import oanim
import _oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {'FINISHED'}


def by(i):
    return next(l for l in layers.all() if l.id == i)


def box(x, y=0.0, s=1.0):
    return [(x, y), (x + s, y), (x + s, y + s), (x, y + s)]


def new():
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True


# A frame-by-frame layer's drawings, the first named with the third's number.
new()
ops.layer.select_none()
ops.layer.new_fbf_vector()
fbf = layers.active
fbf.add_curve(box(1), closed=True, fill=True)
for k, f in ((2, 5), (3, 9), (4, 13)):
    doc.frame_current = f
    assert ops.fbf.drawing_new(mode="BLANK") == DONE
    fbf.add_curve(box(k), closed=True, fill=True)
fid = str(fbf.id)


def shows():
    out = []
    for f in (1, 5, 9, 13):
        doc.frame_current = f
        points = by(int(fid)).shown()[0]
        out.append(round(points[0][0]) if points else None)
    return out


assert shows() == [1, 2, 3, 4], shows()
assert ops.fbf.drawing_rename(layer=fid, drawing="#1", name="3") == DONE
assert ops.fbf.drawing_delete(layer=fid, drawing="#3") == DONE
assert shows() == [1, 2, None, 4], ("the third drawing went, not the one named 3", shows())

# Materials, each named with the other's number.
new()
for n in ("2", "1"):
    ops.layer.select_none()
    ops.layer.new()
    l = layers.active
    l.add_curve(box(0), closed=True, fill=True)
    ops.mesh.select_all()
    l.set_active_shape(0)
    assert ops.material.new(name=n) == DONE
# (Numbered from 1 as they are made.)
assert ops.material.remove(material="#1") == DONE
assert [m["name"] for m in _oanim.materials()] == ["1"], ("the first material went", _oanim.materials())
assert ops.material.remove(material="1") == DONE, "a plain number is still a name first"
assert not _oanim.materials()

# A switch whose drawings are named by their place, which are others' ids.
new()
ops.layer.select_none()
ops.layer.new_switch()
sid = layers.active.id
for i in range(1, 5):
    layers.active = by(sid)
    ops.layer.new()
    child = layers.active
    if child.parent is None:
        ops.layer.move_to_group(group=str(sid))
        child = layers.active
    child.name = str(i)
    child.add_curve(box(i), closed=True, fill=True)
ids = {c.name: c.id for c in by(sid).children}
assert str(ids["1"]) in ids and ids["1"] != 1, ("one's id is another's name", ids)
for f, n in ((5, "1"), (10, "2"), (15, "3"), (20, "4")):
    doc.frame_current = f
    assert ops.layer.switch_set(layer=str(sid), child=n) == DONE


def picked():
    out = []
    for f in (5, 10, 15, 20):
        doc.frame_current = f
        out.append(by(sid).switch_active)
    return out


assert ops.layer.switch_replace_keys(layer=str(sid), child=f"#{ids['2']}", **{"from": f"#{ids['1']}"}) == DONE
assert picked() == ["2", "2", "3", "4"], ("the first's keys show the second", picked())
doc.frame_current = 20
assert ops.layer.switch_set(layer=str(sid), child=f"#{ids['1']}") == DONE
assert by(sid).switch_active == "1", by(sid).switch_active
# One called "#" and another's id: the panels name it by its own.
next(c for c in by(sid).children if c.name == "3").name = f"#{ids['4']}"
for name, frame in (("3", 15), ("4", 20)):
    text = _oanim.switch_child_text(sid, ids[name])
    assert text == ("4" if name == "4" else f"#{ids['3']}"), (name, text)

# Bones: hung from the one meant, in the bone group they are moved to.
new()
ops.layer.select_none()
ops.layer.new_bone()
rig = layers.active
rig.name = "Rig"


def bone(name, x, y):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(x), tail_y=str(y + .4),
                                 parent="") == DONE


bone("Root", 0, 0)
bone("Tail", 1, 0)
ops.layer.new_bone()
sub = layers.active
if sub.parent is None:
    ops.layer.move_to_group(group=str(rig.id))
    sub = layers.active
sub.name = "Sub"
for name, x in (("3", 0), ("2", .5), ("1", 1)):
    bone(name, x, 1)
assert [b["name"] for b in sub.bones] == ["3", "2", "1"]
layers.active = rig
ops.armature.select_none()
rig.select_bone("Tail")
# (Ids go up from 1 as they are made: the first made, "3", is number 1.)
assert ops.armature.move_to_group(target=str(sub.id), parent="#1") == DONE
tail = next(b for b in sub.bones if b["name"] == "Tail")
assert tail["parent"] == "3", ("hung from the bone meant", tail["parent"])

print("test_named_by_number: all passed")
