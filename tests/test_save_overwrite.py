"""Saving over a file asks first (wm/file_dialog.cc): Windows' Save dialog asks only about the name as typed, so a
name typed without .oanim ("walk") wrote over walk.oanim unasked once the extension went on. Every save dialog's answer
now gets its extension there, and a file of that name waits on the app's Replace prompt; Cancel writes nothing.

Run with:  OpenAnimate --background --python tests/test_save_overwrite.py
"""

import os
import shutil
import sys
import tempfile

import _oanim
import oanim

ops = oanim.ops
folder = tempfile.mkdtemp()
try:
    walk = os.path.join(folder, "walk.oanim")

    # --- What a typed name writes to -------------------------------------------------------------------------------
    assert _oanim.file_save_target(os.path.join(folder, "walk"), "oanim", "sky") == (walk, False), "nothing there yet"
    assert _oanim.file_save_target(walk, "oanim", "sky") == (walk, False), "typed whole: Windows asked already"
    old = os.path.join(folder, "old.sky")
    assert _oanim.file_save_target(old, "oanim", "sky") == (old, False), ".sky is kept as typed"
    assert _oanim.file_save_target(os.path.join(folder, "a.txt"), "oanim", "")[0] == os.path.join(folder, "a.txt.oanim")
    png = os.path.join(folder, "shot.PNG")
    assert _oanim.file_save_target(png, "png", "") == (png, False), "any case of the extension is it"

    # --- A new name saves at once ----------------------------------------------------------------------------------
    ops.wm.read_homefile(confirmed="1")
    assert ops.layer.new_raster() == {"FINISHED"}
    _oanim.save_dialog_answer(os.path.join(folder, "walk"))
    assert _oanim.file_overwrite_pending() == ""
    assert os.path.exists(walk)
    with open(walk, "rb") as f:
        first = f.read()

    # --- The same name typed again, without .oanim: held on the prompt ---------------------------------------------
    assert ops.layer.new_raster() == {"FINISHED"}
    _oanim.save_dialog_answer(os.path.join(folder, "walk"))
    assert _oanim.file_overwrite_pending() == walk, _oanim.file_overwrite_pending()
    with open(walk, "rb") as f:
        assert f.read() == first, "nothing written while it asks"

    # Cancel: nothing written.
    _oanim.file_overwrite_answer(False)
    assert _oanim.file_overwrite_pending() == ""
    with open(walk, "rb") as f:
        assert f.read() == first, "Cancel leaves the file as it was"

    # Replace: written.
    _oanim.save_dialog_answer(os.path.join(folder, "walk"))
    assert _oanim.file_overwrite_pending() == walk
    _oanim.file_overwrite_answer(True)
    assert _oanim.file_overwrite_pending() == ""
    with open(walk, "rb") as f:
        assert f.read() != first, "Replace writes over it"
    assert ops.wm.open_mainfile(filepath=walk, confirmed="1") == {"FINISHED"}
    assert len([l for l in oanim.data.layers.all() if l.type == "RASTER"]) == 2

    # --- Where a save starts on a Mac, given a name with no folder: never the working folder, which is the disk's own top
    # folder for an app opened from the Finder, where nothing can be saved --------------------------------------------
    start = _oanim.file_dialog_start
    other = os.path.join(folder, "renders")
    os.makedirs(other)
    beside = os.path.join(folder, "walk.mp4")
    assert os.path.normpath(start("walk.mp4", walk, "")) == beside, "beside the document"
    assert os.path.normpath(start("walk.mp4", walk, other)) == os.path.join(other, "walk.mp4"), "where one was saved last"
    assert os.path.normpath(start("walk.mp4", walk, os.path.join(folder, "gone"))) == beside, "that folder gone"
    assert start(beside, "", other) == beside, "a name with a folder keeps it"
    whole = start("", walk, "")
    assert os.path.normpath(whole) == folder and whole[-1] in "/\\", ("no name: the folder alone", whole)
    if sys.platform == "darwin":
        new = start("Untitled.oanim", "", "")
        assert os.path.isabs(new) and os.path.dirname(new) != "/" and os.path.isdir(os.path.dirname(new)), new
finally:
    shutil.rmtree(folder, ignore_errors=True)

print("test_save_overwrite: OK")
