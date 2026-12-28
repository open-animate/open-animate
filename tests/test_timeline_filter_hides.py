"""What the timeline's filters hide stays out of every row, so a click on a row's key and Delete never takes a key that doesn't
show: a layer's folding rows show and act on only the keys of the rows inside them that are listed, and the Drawing row (Key
Whole Drawing's) is hidden with the points."""
import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm


def scene(whole):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    doc.frame_current = 0
    layer = layers.active
    layer.name = "Ball"
    layer.add_curve([(0, 0), (1, 0), (1, 1)], closed=True, fill=True)
    layer.key_whole_drawing = whole
    doc.frame_current = 10
    layer.location_x = .5
    doc.frame_current = 25
    layer.opacity = .3
    layer.set_point(0, (.2, .2))
    layer.selected = True
    doc.frame_current = 0
    doc.timeline_only_selected = True
    return layer


def rows():
    return [(r["name"], r["frames"]) for r in wm.timeline_row_details(True)]


def opacity(layer):
    return [k["frame"] for k in layer.keyframes("opacity")]


for whole in (False, True):
    # Everything listed: the folding row has the opacity's key and the points'.
    layer = scene(whole)
    assert 25 in dict(rows())["Ball"] or 25 in dict(rows())["Layer"], rows()
    # Transform only: no row shows frame 25.
    assert ops.anim.timeline_filter(kinds="TRANSFORM") == {"FINISHED"}
    listed = rows()
    assert any(10 in frames for _, frames in listed), listed
    assert not any(25 in frames for _, frames in listed), (whole, listed)
    assert "Drawing" not in dict(listed), listed
    assert wm.timeline_hidden() >= 2, wm.timeline_hidden()
    # A click on the Layer row's key on 10 and Delete leaves the hidden ones.
    before = opacity(layer)
    assert 25 in before, before
    at = [name for name, _ in listed].index("Layer")
    assert wm.timeline_key_press(at, 10), listed
    assert ops.anim.keys_delete() == {"FINISHED"}
    assert opacity(layer) == before, (whole, opacity(layer), before)
    # Points only: the Drawing row (or the points' own) is there again, the opacity isn't.
    assert ops.anim.timeline_filter(kinds="POINTS") == {"FINISHED"}
    listed = rows()
    assert any(25 in frames for _, frames in listed), listed
    assert ("Drawing" in dict(listed)) == whole, listed
    assert "Opacity" not in dict(listed), listed
    # Cleared, all is back.
    assert ops.anim.timeline_filter(clear="1") == {"FINISHED"}
    assert 25 in dict(rows())["Layer"] and wm.timeline_hidden() == 0, rows()
    # Keys picked before a filter or a search hid them are let go of; those it shows stay picked.
    for hide in (dict(kinds="TRANSFORM"), dict(search="posi")):
        layer = scene(whole)
        assert ops.anim.timeline_filter(clear="1") == {"FINISHED"}
        assert ops.anim.keys_select(frame_start="-10", frame_end="1000") == {"FINISHED"}
        assert ops.anim.timeline_filter(**hide) == {"FINISHED"}
        before, moved = opacity(layer), [k["frame"] for k in layer.keyframes("position")]
        assert ops.anim.keys_offset(frames="3") == {"FINISHED"}
        assert opacity(layer) == before, (whole, hide, opacity(layer), before)
        assert [k["frame"] for k in layer.keyframes("position")] != moved, (whole, hide)
    # A move undone or redone after that brings back the picks it was made with: those not listed are let go of again.
    for back in ("undone", "redone"):
        layer = scene(whole)
        assert ops.anim.timeline_filter(clear="1") == {"FINISHED"}
        assert ops.anim.keys_select_all() == {"FINISHED"}
        assert ops.anim.keys_offset(frames="3") == {"FINISHED"}
        assert back == "undone" or ops.ed.undo() == {"FINISHED"}
        assert ops.anim.timeline_filter(search="posi") == {"FINISHED"}
        assert (ops.ed.undo if back == "undone" else ops.ed.redo)() == {"FINISHED"}
        before, moved = opacity(layer), [k["frame"] for k in layer.keyframes("position")]
        assert ops.anim.keys_offset(frames="2") == {"FINISHED"}
        assert opacity(layer) == before, (back, whole, opacity(layer), before)
        assert [k["frame"] for k in layer.keyframes("position")] != moved, (back, whole)

print("Timeline filter hides tests passed")
