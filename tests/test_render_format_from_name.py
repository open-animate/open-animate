"""Render Animation given a file and no format makes what the file's ending says, a video for .mp4 and pictures for .png; any
other name, or one of them with a format, as asked or as the document's Output settings have it.

Needs its window: background runs only read the settings. Run it in one (a private copy, over remote control):
    OpenAnimate --python tests/test_render_format_from_name.py
"""

import os
import tempfile

import oanim
from oanim import _oanim

ops, doc, wm = oanim.ops, oanim.data.document, oanim.wm


def files(folder):
    """A video being written is a file already."""
    return [f for f in os.listdir(folder) if os.path.isfile(os.path.join(folder, f))]


def started(name, document, **options):
    """What a render to `name` begins: "MP4" or "PNG" (it makes the folder of its pictures, and a video its file)."""
    with tempfile.TemporaryDirectory(prefix="oanim_render_format_") as folder:
        doc.render_format = document
        pictures = os.path.join(folder, "new")
        try:
            result = ops.render.render_animation(filepath=os.path.join(pictures, name), frame_start=1, frame_end=2, **options)
            if result == {"FINISHED"} and os.path.isdir(pictures) and not files(pictures):
                return "PNG"
            _oanim.render_animation_cancel()
            assert ops.render.render_animation(filepath=os.path.join(folder, name), frame_start=1, frame_end=2,
                                               **options) == {"FINISHED"}, wm.banner_report()
            assert files(folder), os.listdir(folder)
            return "MP4"
        finally:
            _oanim.render_animation_cancel()


if ops.render.render_animation.poll():
    ops.wm.read_homefile(confirmed="1")
    doc.width, doc.height = 160, 90
    for document in ("MP4", "PNG"):
        assert started("walk.png", document) == "PNG", document
        assert started("walk.PNG", document) == "PNG", document
        assert started("walk.mp4", document) == "MP4", document
        assert started("walk", document) == document
        assert started("walk.v2", document) == document
        assert started("walk.png", document, format="MP4") == "MP4", document
        assert started("walk.mp4", document, format="PNG") == "PNG", document
    print("render_format_from_name: ok")
else:
    print("render_format_from_name: needs a window, skipped")
