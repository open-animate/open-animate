"""Operator Search (F3): what it lists, in what order, and what it leaves out.

Run with:  OpenAnimate --background --python tests/test_operator_search.py
"""

import _oanim
import oanim


def rows(text="", area="Viewport"):
    return _oanim.operator_search_rows(text, area)


def ids(text="", area="Viewport"):
    return [r[0] for r in rows(text, area)]


oanim.ops.wm.read_homefile(confirmed=True)

# Everything it leaves out is an operator there is (a renamed one would come back unnoticed), and is left out.
known = {op["idname"] for op in _oanim.ops_list()}
left_out = _oanim.operator_search_left_out()
assert not set(left_out) - known, sorted(set(left_out) - known)
assert len(left_out) == len(set(left_out)), sorted(n for n in set(left_out) if left_out.count(n) > 1)

# Nothing typed: all that can run here, group by group.
everything = rows()
assert len(everything) > 80, len(everything)
assert [(r[1], r[2]) for r in everything] == sorted((r[1], r[2]) for r in everything)
assert all(_oanim.ops_poll(r[0]) for r in everything)
assert "wm.search_operator" not in ids(), "not itself"
assert "mesh.shape_op_set" not in ids(), "needs a shape and an operation given to it"

# A row: its group, its name and its key.
assert ("wm.save_mainfile", "Window", "Save", "Ctrl S") in everything
assert ("wm.tool_draw", "Tool", "Draw Tool") == rows("draw tool")[0][:3]

# Names starting with the text come first, then those holding it, whatever the case.
found = rows("SAVE")
assert found[0][0] == "wm.save_mainfile", found
assert [r[2].lower().startswith("save") for r in found] == sorted((r[2].lower().startswith("save") for r in found), reverse=True)
# Words in any order, each the start of a word; the group counts.
assert ids("layer new") and set(ids("layer new")) == set(ids("new layer")), (ids("layer new"), ids("new layer"))
assert "layer.new" in ids("lay ne")
assert "wm.save_mainfile" in ids("  save  "), "spaces round it don't matter"
assert ids("window sav"), "the group's name and the start of a word"
assert ids("zzzz") == []
# A word starting with the text comes before one only holding it: "Save Copy" before "Round Corners" for "co". (What can
# run differs from one computer to the next, so one of several texts must have all three.)
mixed = 0
for text in ("co", "la", "ra", "se", "st"):
    names = [r[2].lower() for r in rows(text) if text in r[2].lower()]  # (the others are in a group it names)
    ranks = [0 if n.startswith(text) else 1 if " " + text in n else 2 for n in names]
    assert ranks == sorted(ranks), (text, names)
    mixed += {0, 1, 2} <= set(ranks)
assert mixed > 0

# Even one first by the alphabet: "Automatic Weights" after "Weight..." for "w" and the like.
names = [r[2].lower() for r in rows("s")]
starts = [n.startswith("s") for n in names]
assert starts == sorted(starts, reverse=True) and names[starts.index(False)] < names[0], names

# Only what can run now: points picked on a vector layer bring the drawing's operators.
assert "mesh.subdivide" not in ids("subdivide")
oanim.ops.layer.new()
oanim.ops.mesh.primitive_circle_add()
oanim.ops.mesh.select_all()
assert "mesh.subdivide" in ids("subdivide")
assert [r for r in rows("delete points")] and len(ids("delete points")) == len(set(r[1:3] for r in rows("delete points"))), "no two alike"

# Those that start a drag need the mouse over their editor.
assert "transform.translate" in ids("move", "Viewport")
assert "transform.translate" not in ids("move", "Timeline")
assert "anim.keys_transform_move" not in ids("grab keys", "Viewport")
assert "view.tool_pie" not in ids("tools")
assert "anim.interpolation_menu" in ids("", "Timeline") and "anim.interpolation_menu" not in ids("", "Viewport")

# An operator of one's own is found, and goes when it is taken away.


class RoundUp(oanim.types.Operator):
    idname = "studio.round_up"
    label = "Round Up the Sheep"

    def execute(self, context):
        return {'FINISHED'}


oanim.utils.register_class(RoundUp)
assert rows("sheep") == [("studio.round_up", "Studio", "Round Up the Sheep", "")], rows("sheep")
oanim.utils.unregister_class(RoundUp)
assert rows("sheep") == []

# F3 opens it.
assert not _oanim.operator_search_is_open()
assert oanim.wm.event_simulate("F3", area="Viewport")
assert _oanim.operator_search_is_open()
