"""A cancelled G, R, S or drag shows the document as it was.

Each takes a copy of the document at its start and puts it back on Esc or a right click (document_restore). Moved
in whole, the copy brought back its layers' old revisions while the newest revision given stayed where the drag left
it, so the viewport, which draws again when that moves on, kept showing the moved points until something else
changed (overlays off and on). Now the layers changed meanwhile get new revisions; the others keep theirs, so what is
kept of them is used again. The modals themselves need a window (a private copy: G, move, Esc, and the viewport is
the picture before G again).

Run with:  OpenAnimate --background --python tests/test_cancel_redraws.py
"""

import oanim
from oanim import _oanim

ops = oanim.ops
layers = oanim.data.layers

ops.layer.new()
still = layers.active
still.add_curve([(1.0, 0.0), (1.4, 0.0), (1.4, 0.4)], closed=True, fill=True)
ops.layer.new()
moved = layers.active
moved.add_curve([(-0.5, -0.5), (0.5, -0.5), (0.5, 0.5), (-0.5, 0.5)], closed=True, fill=True)

still_rev = _oanim.layer_revision(still.id)
_oanim.snapshot_take()
moved.set_point(0, (0.3, 0.2))
during_latest = _oanim.revision_latest()
during_rev = _oanim.layer_revision(moved.id)
assert during_rev != still_rev
_oanim.snapshot_restore()
assert tuple(moved.points[0][:2]) == (-0.5, -0.5), moved.points[0]
assert _oanim.revision_latest() > during_latest, "the view sees something changed and draws again"
assert _oanim.layer_revision(moved.id) not in (during_rev, still_rev), "the moved layer is drawn anew"
assert _oanim.layer_revision(still.id) == still_rev, "a layer nothing changed in keeps what is kept of it"

# A cancel with nothing changed (G then Esc without moving): nothing to draw again.
_oanim.snapshot_take()
latest = _oanim.revision_latest()
_oanim.snapshot_restore()
assert _oanim.revision_latest() == latest

# A layer made meanwhile (Shift D, then Esc) goes, and the tree is drawn anew.
_oanim.snapshot_take()
ops.layer.new()
made = layers.active.id
latest = _oanim.revision_latest()
_oanim.snapshot_restore()
assert all(l.id != made for l in layers.all())
assert _oanim.revision_latest() > latest

print("cancel redraws: ok")
