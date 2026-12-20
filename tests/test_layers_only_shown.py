"""The Layers editor's Only Shown Switch Layers: a switch's layers are listed only when it shows them on this frame, or
they are picked (active or selected) or hold a picked layer; the switch's row counts the others; a switch put in Show
All Its Layers lists them all. Off, every layer is listed. The setting and those switches are saved with the view.

Run with:  OpenAnimate --background --python tests/test_layers_only_shown.py
"""

import _oanim
import oanim

doc = oanim.data.document
layers = oanim.data.layers
doc.frame_current = 0
doc.auto_key = True


def rows(**kw):
    return _oanim.layers_editor_rows(**kw)


def hidden(sw, **kw):
    return _oanim.layers_editor_rows(hidden=sw.id, **kw)


def pick(layer):
    for l in layers.all():
        l.selected = False
    layers.active = layer


for name in ("O", "A", "E"):
    oanim.ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve([(-0.5, -0.5), (0.5, -0.5), (0.5, 0.5)], closed=True, fill=True)
    l.selected = True
assert oanim.ops.layer.wrap_in_switch() == {'FINISHED'}
sw = layers.active
sw.name = "Mouth"
sw.expanded = True
assert oanim.ops.layer.switch_set(layer=sw.name, child="O") == {'FINISHED'}
oanim.ops.layer.new()
body = layers.active
body.name = "Body"
pick(body)
doc.frame_current = 0

# --- Off: every layer listed; on: only the one the switch shows ----------------------------------------------------------
everything = rows()
assert {"Mouth", "O", "A", "E", "Body"} <= set(everything), everything
on = rows(only_shown=True)
assert [n for n in on if n in ("O", "A", "E")] == ["O"], on
assert "Mouth" in on and "Body" in on
assert sorted(hidden(sw, only_shown=True)) == ["A", "E"], hidden(sw, only_shown=True)
assert hidden(sw) == [], "off, nothing is counted"

# --- It follows the frame: A shown from frame 10 -----------------------------------------------------------------------
doc.frame_current = 10
assert oanim.ops.layer.switch_set(layer=sw.name, child="A") == {'FINISHED'}
pick(body)
doc.frame_current = 10
assert [n for n in rows(only_shown=True) if n in ("O", "A", "E")] == ["A"], rows(only_shown=True)
doc.frame_current = 0
assert [n for n in rows(only_shown=True) if n in ("O", "A", "E")] == ["O"]

# --- Picked layers stay listed: the active one, and a selected one -------------------------------------------------------
e = next(c for c in sw.children if c.name == "E")
pick(e)
doc.frame_current = 0
listed = [n for n in rows(only_shown=True) if n in ("O", "A", "E")]
assert "E" in listed and "O" in listed and "A" not in listed, listed
pick(body)
doc.frame_current = 0
assert "E" not in rows(only_shown=True), "no longer"
e.selected = True
doc.frame_current = 0
assert "E" in rows(only_shown=True), "selected"
e.selected = False

# --- Show All Its Layers: that switch lists them all -------------------------------------------------------------------
pick(body)
doc.frame_current = 0
assert {"O", "A", "E"} <= set(rows(only_shown=True, all=[sw.id]))
assert hidden(sw, only_shown=True, all=[sw.id]) == []

# --- A group in a switch holding the active layer stays listed, open ---------------------------------------------------
a = next(c for c in sw.children if c.name == "A")
pick(a)
assert oanim.ops.layer.group() == {'FINISHED'}
grp = layers.active
grp.name = "A Group"
grp.expanded = True
inner = grp.children[0]
pick(inner)
doc.frame_current = 0
listed = rows(only_shown=True)
assert "A Group" in listed and inner.name in listed, listed
pick(body)
doc.frame_current = 0
listed = rows(only_shown=True)
assert "A Group" not in listed and inner.name not in listed, ("a hidden group hides what is inside", listed)
