"""Preview Range: the stopwatch before Start and End. While on, playback, looping and the jumps to Start and End keep
to its own frames, leaving Start and End as they are; Ctrl Alt P sets it (frames given, or a drag in the timeline),
Alt P clears it; saved with the project and undone.

Run with:  OpenAnimate --background --python tests/test_preview_range.py
"""

import os
import shutil
import tempfile

import oanim

doc = oanim.data.document
ops = oanim.ops

# --- Off: Start to End plays ------------------------------------------------------------------------------------
doc.frame_start, doc.frame_end = 1, 100
assert not doc.use_preview_range
doc.frame_current = 100
assert oanim.wm.playback_next(1) == (1, False), "loops back to Start"
assert oanim.wm.playback_next(1, loop=False) == (100, True), "held at End"

# --- The stopwatch, first turned on, starts as Start to End --------------------------------------------------------
assert ops.anim.previewrange_toggle() == {"FINISHED"}
assert doc.use_preview_range and (doc.frame_preview_start, doc.frame_preview_end) == (1, 100)
assert ops.anim.previewrange_toggle(on=1) == {"CANCELLED"}, "already on: nothing to do"

# --- Set: playback, looping and the jumps keep to it; Start and End stay ----------------------------------------
assert ops.anim.previewrange_set(frame_start=40, frame_end=20) == {"FINISHED"}, "given either way round"
assert (doc.frame_preview_start, doc.frame_preview_end) == (20, 40)
assert (doc.frame_start, doc.frame_end) == (1, 100), "Start and End untouched"
assert ops.anim.previewrange_set(frame_start=20, frame_end=40) == {"CANCELLED"}, "set as it is: no step"
doc.frame_current = 40
assert oanim.wm.playback_next(1) == (20, False), "loops within the preview"
assert oanim.wm.playback_next(3) == (22, False)
at = doc.frame_current
doc.frame_current = 5
assert oanim.wm.playback_next(2) == (20, False), "from before it, played from its start"
assert oanim.wm.playback_next(2, loop=False) == (20, False), "and on, not stopped there"
doc.frame_current = 47
assert oanim.wm.playback_next(2, reverse=True) == (40, False), "backwards from past it, from its end"
doc.frame_current = at
doc.frame_current = 20
assert oanim.wm.playback_next(1, reverse=True) == (40, False), "backwards wraps to its end"
doc.frame_current = 39
assert oanim.wm.playback_next(5, loop=False) == (40, True), "held at its end"
doc.frame_current = 70
ops.screen.frame_jump_start()
assert doc.frame_current == 20, doc.frame_current
ops.screen.frame_jump_end()
assert doc.frame_current == 40, doc.frame_current

# --- Undo takes it back -----------------------------------------------------------------------------------------
assert ops.anim.previewrange_set(frame_start=5, frame_end=8) == {"FINISHED"}
ops.ed.undo()
assert doc.use_preview_range and (doc.frame_preview_start, doc.frame_preview_end) == (20, 40), "undone"

# --- Alt P clears it (its frames kept for turning it on again); Ctrl Alt P over the timeline asks for a drag ---------
assert oanim.wm.event_simulate("P", alt=True, area="Timeline")
assert not doc.use_preview_range and (doc.frame_preview_start, doc.frame_preview_end) == (20, 40)
doc.frame_current = 100
assert oanim.wm.playback_next(1) == (1, False), "Start to End again"
assert ops.anim.previewrange_clear.poll() is False, "nothing to clear"
assert ops.anim.previewrange_toggle() == {"FINISHED"}
assert (doc.frame_preview_start, doc.frame_preview_end) == (20, 40), "kept frames come back"
before = (doc.use_preview_range, doc.frame_preview_start, doc.frame_preview_end)
oanim.wm.event_simulate("P", ctrl=True, alt=True, area="Timeline")
assert (doc.use_preview_range, doc.frame_preview_start, doc.frame_preview_end) == before, "waits for the drag"

# --- Saved with the project ---------------------------------------------------------------------------------------
folder = tempfile.mkdtemp()
try:
    path = os.path.join(folder, "preview.oanim")
    ops.wm.save_as_mainfile(filepath=path)
    ops.wm.read_homefile(confirmed="1")
    assert not oanim.data.document.use_preview_range
    ops.wm.open_mainfile(filepath=path)
    doc = oanim.data.document
    assert doc.use_preview_range and (doc.frame_preview_start, doc.frame_preview_end) == (20, 40)
    assert (doc.frame_start, doc.frame_end) == (1, 100)
finally:
    shutil.rmtree(folder, ignore_errors=True)

print("Preview range tests passed")
