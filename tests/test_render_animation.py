"""Render Animation: the MP4 it writes (frames, rate, colours, sound, odd sizes), a half-made one thrown away with the
file that was there kept, the PNGs' names, and its settings saved with the document. The renders themselves need a
window: checked in a private copy.

Run with:  OpenAnimate --background --python tests/test_render_animation.py
"""

import os
import tempfile

import _oanim
import oanim

doc = oanim.data.document
folder = tempfile.mkdtemp(prefix="oanim_render_animation_")
MEDIA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media")

# Needs the window, and says so.
assert not oanim.ops.render.render_animation.poll()

# An MP4 read back: its size, rate and length, each frame in its colour.
colors = [[200, 40, 40], [40, 200, 40], [40, 40, 200], [235, 235, 235], [0, 0, 0], [255, 255, 255]] * 4
path = os.path.join(folder, "walk é.mp4")
assert _oanim.video_write(path, 320, 180, 24.0, colors, False, True) == ""
info = _oanim.media_probe(path, False)
assert (info["kind"], info["width"], info["height"], info["has_audio"]) == ("VIDEO", 320, 180, False), info
assert abs(info["fps"] - 24.0) < 0.01 and abs(info["duration"] - 1.0) < 0.05, info
for f in range(6):
    w, h, rgba, _ = _oanim.media_pixel(path, False, (f + 0.5) / 24.0, 160, 90)
    assert (w, h) == (320, 180)
    assert all(abs(a - b) <= 8 for a, b in zip(rgba, colors[f])), (f, rgba, colors[f])
assert os.listdir(folder) == ["walk é.mp4"], "no part file left"

# Half made: thrown away, and the file that was there is as it was.
kept = os.path.join(folder, "kept.mp4")
assert _oanim.video_write(kept, 320, 180, 24.0, colors[:2], False, True) == ""
before = open(kept, "rb").read()
assert _oanim.video_write(kept, 320, 180, 24.0, colors, False, False) == ""
assert open(kept, "rb").read() == before
assert sorted(os.listdir(folder)) == ["kept.mp4", "walk é.mp4"]

# One open elsewhere is refused before rendering (Linux replaces it, what has it open keeping the old one); let go of,
# it is replaced.
with open(kept, "rb"):
    assert os.name != "nt" or "open in another app" in _oanim.video_write(kept, 320, 180, 24.0, colors, False, True)
assert _oanim.video_write(kept, 320, 180, 24.0, colors, False, True) == ""
assert open(kept, "rb").read() != before

# An odd size goes up a pixel; 23.976 stays itself; too large a size says what to do.
odd = os.path.join(folder, "odd.mp4")
assert _oanim.video_write(odd, 321, 181, 23.976, colors, False, True) == ""
info = _oanim.media_probe(odd, False)
assert (info["width"], info["height"]) == (322, 182) and abs(info["fps"] - 23.976) < 0.002, info
assert "PNG sequence" in _oanim.video_write(os.path.join(folder, "big.mp4"), 8000, 4000, 24.0, colors[:1], False, True)

# The media layers' sound goes in, in time: half a second of tone, then silence.
doc.fps = 24.0
assert oanim.ops.media.add(filepath=os.path.join(MEDIA, "tone_then_silence.wav")) == {'FINISHED'}
_oanim.media_mix(0.0, 10)  # decoded
heard = os.path.join(folder, "heard.mp4")
assert _oanim.video_write(heard, 320, 180, 24.0, colors + colors, True, True) == ""
assert _oanim.media_probe(heard, False)["has_audio"]


def loud(seconds):
    samples = _oanim.media_mix(seconds, 1000)
    return max(abs(v) for v in samples)


at = [loud(s / 20.0) for s in range(24)]
oanim.ops.layer.delete()
assert oanim.ops.media.add(filepath=heard) == {'FINISHED'}
again = [loud(s / 20.0) for s in range(24)]
assert max(at) > 0.3, at
assert all(abs(a - b) < 0.12 for a, b in zip(at, again)) or sum(abs(a - b) > 0.12 for a, b in zip(at, again)) <= 2, (
    at, again)

# The PNGs' names: the document's in a folder, or a .png's own; nothing Windows refuses in one.
name = _oanim.render_animation_png_path
assert name("C:/out", "Walk", 7).replace("\\", "/") == "C:/out/Walk_0007.png"
assert name("C:/out/run.png", "Walk", 12345).replace("\\", "/") == "C:/out/run_12345.png"
assert name("C:/out", "a/b: c?", 0).replace("\\", "/") == "C:/out/a_b_ c__0000.png"

# Its settings are the document's, saved with it.
assert doc.render_format == "MP4" and doc.render_sound is True
doc.render_format = "PNG"
doc.render_sound = False
saved = os.path.join(folder, "settings.oanim")
assert oanim.ops.wm.save_as_mainfile(filepath=saved) == {'FINISHED'}
doc.render_format = "MP4"
doc.render_sound = True
assert oanim.ops.wm.open_mainfile(filepath=saved, confirmed="1") == {'FINISHED'}
assert (oanim.data.document.render_format, oanim.data.document.render_sound) == ("PNG", False)

# The window's question about frames already in the folder goes with its project: another one's Replace would write over them.
frames = os.path.join(folder, "frames")
os.makedirs(frames)
doc = oanim.data.document
doc.name, doc.render_format, doc.frame_start, doc.frame_end = "Old", "PNG", 1, 6
for f in range(1, 7):
    open(name(frames, "Old", f), "wb").close()
assert _oanim.render_animation_question(frames) == 6 and _oanim.render_animation_question() == 6
assert oanim.ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
assert _oanim.render_animation_question() == 0
print("render animation OK")
