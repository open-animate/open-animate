"""Layer Symmetrize with Animation: Keep Partner's: a frame-by-frame partner shows the new drawings at its own timing.

Run with:  OpenAnimate --background --python tests/test_symmetrize_keep_partner_frames.py
"""
import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def box(x, y, s=.3):
    return [(x, y), (x + s, y), (x + s, y + s), (x, y + s)]


def shown(name):
    out = {}
    for f in (1, 4, 8, 12):
        doc.frame_current = f
        xs = [layers[name].to_document(p[:2])[0] for p in layers[name].points]
        out[f] = round(min(xs), 3) if xs else None
    return out


def symmetrize(animation):
    doc.frame_current = 0
    ops.layer.select_none()
    layers.active = layers["Ear_L"]
    assert ops.layer.symmetrize(animation=animation) == DONE


assert ops.wm.read_homefile(confirmed="1") == DONE
doc.auto_key, doc.frame_current = True, 1
assert ops.layer.new_fbf_vector() == DONE
layers.active.name = "Ear_L"
layers["Ear_L"].add_curve(box(.5, 0), closed=True, fill=True)
doc.frame_current = 8
layers.active = layers["Ear_L"]
assert ops.fbf.drawing_new(here="1") == DONE
layers["Ear_L"].add_curve(box(.9, 0), closed=True, fill=True)
symmetrize("MIRROR")
assert shown("Ear_R") == {1: -.8, 4: -.8, 8: -1.2, 12: -1.2}, shown("Ear_R")

# --- The partner's timing its own: the second drawing comes 4 frames sooner ---
doc.frame_current = 1
ops.layer.select_none()
layers.active = layers["Ear_R"]
assert ops.fbf.hold_set(length="3") == DONE
assert shown("Ear_R") == {1: -.8, 4: -1.2, 8: -1.2, 12: -1.2}, shown("Ear_R")
symmetrize("KEEP_PARTNER")
assert shown("Ear_R") == {1: -.8, 4: -1.2, 8: -1.2, 12: -1.2}, shown("Ear_R")
assert shown("Ear_L") == {1: .5, 4: .5, 8: .9, 12: .9}, shown("Ear_L")

# --- A partner that isn't frame by frame has no timing to keep: the drawings come with theirs ---
doc.frame_current = 0
layers.active = layers["Ear_R"]
ops.layer.select_none()
assert ops.layer.delete() == DONE
assert ops.layer.new() == DONE
layers.active.name = "Ear_R"
layers["Ear_R"].add_curve(box(-.8, 0), closed=True, fill=True)
symmetrize("KEEP_PARTNER")
assert shown("Ear_R") == {1: -.8, 4: -.8, 8: -1.2, 12: -1.2}, shown("Ear_R")

print("symmetrize keep partner frames: ok")
