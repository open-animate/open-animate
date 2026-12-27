"""A Traced line zoomed in on is stamped again in the screen's pixels, a picture tip's as a Round tip's
(traced_line_pixel): its picture read at the stamp's size on the screen, from the brush's pictures at their own size
(brush_tip_images' `full`, brush_images_full in src/assets/brushes.cc) where they were halved to load (once or twice, to
IMAGE_MAX_SIZE's worth, 1280 square) for the document's size. Shown larger pixel by pixel instead, a textured line was
squares of the document's pixels zoomed in. The pictures at their own size go up to IMAGE_FULL_SIZE's worth (2048
square), and are only the document's pictures again where none was made smaller.

(How the GPU reads them zoomed in, smoothly between texels, gpu::Draw::tip_smooth, is a GPU's: checked by drawing in a
private copy, not here. The paper's pixels zoomed in: tests/test_traced_paper_place.py.)

Run with:  OpenAnimate --background --python tests/test_tip_zoomed_in.py
"""

import pathlib
import struct
import tempfile
import zlib

import _oanim
import oanim


def write_png(path, width, height):
    """A grey PNG, a dark disc with specks on white."""
    rows = b""
    for y in range(height):
        row = bytearray()
        for x in range(width):
            dx, dy = (x + 0.5) / width * 2.0 - 1.0, (y + 0.5) / height * 2.0 - 1.0
            ink = dx * dx + dy * dy < 1.0 and (x * 7 + y * 13) % 5 != 0
            row.append(0 if ink else 255)
        rows += b"\0" + bytes(row)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


lib = pathlib.Path(tempfile.mkdtemp(prefix="oanim_tip_zoom_"))
write_png(lib / "Brush Shapes" / "Big.png", 600, 300)
write_png(lib / "Brush Shapes" / "Huge.png", 3000, 3000)
write_png(lib / "Brush Shapes" / "Small.png", 100, 120)
assert oanim.ops.preferences.asset_library_set(directory=str(lib)) == {"FINISHED"}

# At the document's size: as it is up to 1280 square's worth.
assert _oanim.brush_tip_sizes("Big", False) == [(600, 300)], _oanim.brush_tip_sizes("Big", False)
assert _oanim.brush_tip_sizes("Big", True) == [(600, 300)], _oanim.brush_tip_sizes("Big", True)
# At most 2048 square's worth, halved once to be.
assert _oanim.brush_tip_sizes("Huge", True) == [(1500, 1500)], _oanim.brush_tip_sizes("Huge", True)
# At the document's size halved, whole texels to one, as often as it takes: twice.
assert _oanim.brush_tip_sizes("Huge", False) == [(750, 750)], _oanim.brush_tip_sizes("Huge", False)
# One small enough already is the same either way.
assert _oanim.brush_tip_sizes("Small", False) == _oanim.brush_tip_sizes("Small", True) == [(100, 120)]

# Stamped again finer zoomed in, a picture tip as a Round tip; at the document's size, within a zoom step of it, or
# zoomed out, in the document's pixels.
doc_px = 2.0 / 1080
assert abs(_oanim.traced_line_pixel(doc_px, doc_px / 5.0) - doc_px / 5.0) < 1e-9
assert abs(_oanim.traced_line_pixel(doc_px, doc_px * 0.95) - doc_px) < 1e-9
assert abs(_oanim.traced_line_pixel(doc_px, doc_px * 2.0) - doc_px) < 1e-9
print("test_tip_zoomed_in: OK")
