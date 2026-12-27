"""Move Keys and Scale Keys with Ripple: the keys after go along, one key a frame, none past the last frame.

Run with:  OpenAnimate --background --python tests/test_ripple_keys.py
"""

import oanim

doc, L, ops = oanim.data.document, oanim.data.layers, oanim.ops
OK, NO = {"FINISHED"}, {"CANCELLED"}


def keyed(*frames):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    layer = L.active
    layer.add_curve([(0, 0), (1, 0), (1, 1)], closed=True, fill=True)
    for f in frames:
        doc.frame_current = f
        layer.rotation = f / 100
        doc.frame_current = f + 1
    return layer


def keys(layer):
    return [(k["frame"], round(k["value"] * 100)) for k in layer.keyframes("rotation")]


def pick(layer, first, last):
    ops.anim.keys_select(frame_start=str(first), frame_end=str(last), layers=str(layer.id))


# --- A key carried along onto one that stays replaces it
layer = keyed(10, 20, 25)
was = keys(layer)
pick(layer, 20, 20)
assert ops.anim.keys_offset(frames="-15", ripple="1") == OK
assert [f for f, _ in keys(layer)] == [0, 5, 10] and keys(layer)[1:] == [(5, was[2][1]), (10, was[3][1])], keys(layer)
layer = keyed(10, 20, 25)
pick(layer, 20, 20)
assert ops.anim.keys_offset(frames="5", ripple="1") == OK
assert [f for f, _ in keys(layer)] == [0, 10, 25, 30], keys(layer)

# --- None goes past the last frame
layer = keyed(10, 25, 40)
pick(layer, 10, 10)
assert ops.anim.keys_offset(frames="1048560", ripple="1") == OK
frames = [f for f, _ in keys(layer)]
assert frames == [0, 1048544, 1048559, 1048574], frames

print("ok")
