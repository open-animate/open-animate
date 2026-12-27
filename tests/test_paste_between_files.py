"""Layers pasted into another file: an image sequence starts on the image it did, whatever the file's frame rate, and a paste
refused for an action's name leaves nothing behind.

Run with:  OpenAnimate --background --python tests/test_paste_between_files.py
"""

import os
import tempfile

import oanim
from oanim import _oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {"FINISHED"}, {"CANCELLED"}
DIR = tempfile.mkdtemp()
MEDIA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media")


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers


def images(layer):
    return [layer.media_shown(f) and round(layer.media_shown(f)[1], 3) for f in range(1, 7)]


# --- An image sequence cut to start on its second image -----------------------------------------------------------------------
other = os.path.join(DIR, "twelve.oanim")
fresh()
doc.fps = 12.0
assert ops.wm.save_copy(filepath=other) == FIN
fresh()
doc.fps = 24.0
assert ops.media.add(filepath=os.path.join(MEDIA, "seq_0001.png"), sequence="1", frame_start="1") == FIN
clip = str(layers.active.media_clips[0]["id"])
assert ops.media.clip_drag(clip=clip, kind="TRIM_START", start="2") == FIN
was = images(layers.active)
assert was[1] == 0.001, was
assert ops.layer.copy() == FIN
assert ops.layer.paste() == FIN and images(layers.active) == was
assert ops.wm.open_mainfile(filepath=other, confirmed="1") == FIN
assert ops.layer.paste() == FIN and images(layers.active) == was, images(layers.active)


# --- Refused: a bone layer with an action of the name one around it has --------------------------------------------------------
def rig(name):
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = name
    ops.armature.bone_add(name="B", head_x="0", head_y="0", tail_x="1", tail_y="0")
    layers.active = layers[name]
    ops.layer.new()
    layers.active.name = name + " art"
    if layers.active.parent is None:
        ops.layer.move_to_group(group=str(layers[name].id))
    layers[name + " art"].add_curve([(0, 0), (1, 0), (1, 1)], closed=True, fill=True)


def with_action(name):
    layers.active = layers[name]
    layers[name].select_bone("B")
    assert ops.anim.action_new(name="Act") == FIN and ops.anim.action_set(name="") == FIN


host = os.path.join(DIR, "host.oanim")
fresh()
rig("Host")
with_action("Host")
assert ops.wm.save_copy(filepath=host) == FIN
fresh()
rig("Guest")
layers.active = layers["Guest art"]
layers["Guest art"].set_active_shape(0)
ops.mesh.select_all()
assert ops.material.new(name="Skin") == FIN
layers.active = layers["Guest"]
layers["Guest"].select_bone("B")
assert ops.armature.move_to_collection(new="1", name="Face") == FIN
with_action("Guest")
ops.layer.select_none()
layers.active = layers["Guest"]
assert ops.layer.copy() == FIN
assert ops.wm.open_mainfile(filepath=host, confirmed="1") == FIN
layers.active = layers["Host art"]
has = lambda: ([m["name"] for m in oanim.data.materials], str(_oanim.document_collections()), wm.undo_history()[1],
               [l.name for l in layers.all()])
was = has()
assert ops.layer.paste() == NO and has() == was, (was, has())
# Beside it, it goes in with what it brings.
layers.active = layers["Host"]
assert ops.layer.paste() == FIN
assert [m["name"] for m in oanim.data.materials] == ["Skin"] and "Face" in str(_oanim.document_collections())

# --- A switch's key naming a child that is gone: missing still, not whichever layer has that number there ---------------------
def shows(switch):
    """The child shown on each of its keys' frames (told apart by a number where pasted beside another)."""
    out = []
    for frame in (0, 3, 12):
        doc.frame_current = frame
        out.append(switch.switch_active.split()[0])
    doc.frame_current = 0
    return out


def drawing(name):
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    layers.active.name = name
    layers[name].add_curve([(0, 0), (1, 0), (1, 1)], closed=True, fill=True)


def switch(name, children, gone):
    """A switch of drawings keyed to show each in turn (frames 0, 3, 12), then `gone` deleted."""
    for child in children:
        drawing(child)
    for l in layers.all():
        l.selected = l.name in children
    layers.active = layers[children[0]]
    assert ops.layer.group() == FIN
    layers.active.name = name
    assert ops.layer.convert_to_switch() == FIN
    for frame, child in zip((0, 3, 12), children):
        doc.frame_current = frame
        assert ops.layer.switch_set(layer=name, child=child) == FIN
    doc.frame_current = 0
    ops.layer.select_none()
    layers.active = layers[gone]
    assert ops.layer.delete() == FIN


# Copied from files where the child gone had every number a paste could give to one of those copied, and pasted twice.
for before in range(4):
    fresh()
    for i in range(before):
        drawing("Extra %d" % i)
    switch("Mouth", ("One", "Two", "Three"), "Three")
    was = shows(layers["Mouth"])
    assert was == ["One", "Two", "One"], was
    ops.layer.select_none()
    layers.active = layers["Mouth"]
    assert ops.layer.copy() == FIN
    fresh()
    for paste in range(2):
        ops.layer.select_none()
        assert ops.layer.paste() == FIN
        assert shows(layers.active) == was, (before, paste, shows(layers.active))
        for i in range(4):
            drawing("New %d %d" % (paste, i))
    # Nor does a layer made later, saved and opened, come to have it.
    path = os.path.join(DIR, "pasted.oanim")
    assert ops.wm.save_copy(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    assert shows(layers["Mouth"]) == was

print("paste between files: ok")
