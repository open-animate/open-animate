"""A brush's pictures asked for by several threads at once (assets/brushes.cc). They load the first time they are asked
for, and drawings are made side by side: a thread that came while another was still loading them once took the brush to
have none, and drew its line solid until something had it drawn again. Each thread waits for them now, a paper's too.

Run with:  OpenAnimate --background --python tests/test_brush_pictures_at_once.py
"""

import os
import shutil
import struct
import tempfile
import zlib

import _oanim
import oanim


def png(path, size, serial):
    """A square grey picture, an ink tip with a speckle of its own, big enough to take a while to read."""
    rows = b"".join(b"\0" + bytes((x * 7 + y * 13 + serial * 31) % 251 for x in range(size)) for y in range(size))

    def part(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 0, 0, 0, 0)) +
                part(b"IDAT", zlib.compress(rows, 1)) + part(b"IEND", b""))


work = tempfile.mkdtemp(prefix="oanim_at_once_")
try:
    tips, papers = os.path.join(work, "Brush Shapes"), os.path.join(work, "Grains")
    several = os.path.join(tips, "Several")
    os.makedirs(several)
    os.makedirs(papers)
    png(os.path.join(tips, "Single.png"), 500, 0)
    for i in range(3):
        png(os.path.join(several, "Several %d.png" % (i + 1)), 400, i)
    png(os.path.join(papers, "Rough.png"), 700, 5)
    assert oanim.ops.preferences.asset_library_set(directory=work) == {"FINISHED"}
    assert _oanim.brush_pictures_at_once("Not there") is None
    tip = next(n for n in _oanim.ipad_brush_shapes() if n.startswith("Single"))
    group = next(n for n in _oanim.ipad_brush_shapes() if n.startswith("Several"))
    for _ in range(5):
        assert _oanim.brush_pictures_at_once(tip) == [1] * 8
        many = _oanim.brush_pictures_at_once(group)
        assert len(set(many)) == 1 and many[0] == len(_oanim.brush_tip_sizes(group)), many
        for mode in (1, 2):
            assert _oanim.brush_pictures_at_once(tip, mode=mode) == [1] * 8, mode
        assert _oanim.brush_pictures_at_once("Rough", paper=True) == [1] * 8
finally:
    shutil.rmtree(work, ignore_errors=True)
print("brush_pictures_at_once: ok")
