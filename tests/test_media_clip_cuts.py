"""Media clips cut, unpacked and played at another frame rate show what they did.

Run with:  OpenAnimate --background --python tests/test_media_clip_cuts.py
"""
import os
import shutil
import struct
import tempfile
import zipfile
import zlib

import oanim

doc, L, ops = oanim.data.document, oanim.data.layers, oanim.ops
OK, NO = {"FINISHED"}, {"CANCELLED"}

MEDIA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media")
VIDEO = os.path.join(MEDIA, "counting.mp4")  # 2 s
DIR = tempfile.mkdtemp()


def png(path, color):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress((b"\0" + bytes(color) * 8) * 8)) + chunk(b"IEND", b""))


def fresh(path, **clip):
    ops.wm.read_homefile(confirmed="1")
    doc.fps = 24.0
    assert ops.media.add(filepath=path) == OK
    if clip:
        assert ops.media.clip_set(**clip) == OK
    return L.active


def shown(layer, frames):
    return [layer.media_shown(f)[1] for f in frames]


def close(a, b, by=2e-3):
    return len(a) == len(b) and all(abs(x - y) <= by for x, y in zip(a, b))


# --- A looping clip cut anywhere plays on as it did
for cut in (31, 49, 61, 130):
    layer = fresh(VIDEO, end="LOOP", length="144")
    was = shown(layer, range(1, 145))
    assert ops.media.clip_split(frame=str(cut)) == OK
    assert close(shown(layer, range(1, 145)), was), cut
    # And again in what is left, saved and opened, and another clip laid over it.
    assert ops.media.clip_split(frame="140") == OK
    path = os.path.join(DIR, "loop.oanim")
    ops.wm.save_copy(filepath=path)
    assert ops.wm.open_mainfile(filepath=path) == OK
    layer = next(l for l in L.all() if l.type == "MEDIA")
    assert close(shown(layer, range(1, 145)), was), ("reopened", cut)
    L.active = layer
    assert ops.media.clip_add(filepath=os.path.join(MEDIA, "tone_then_silence.wav"), frame="70") == OK
    over = layer.media_clips
    after = next(c for c in over if c["start"] > 70)["start"]
    assert close(shown(layer, range(after, 145)), was[after - 1:]), ("overwritten", cut, after)
layer = fresh(VIDEO, end="LOOP", length="144")
was = shown(layer, range(1, 145))
assert ops.media.clip_drag(kind="TRIM_START", start="70") == OK
assert close(shown(layer, range(70, 145)), was[69:]), "its start cut off"
# An In set by hand is where it loops from again.
assert ops.media.clip_set(in_point="1.0", start="1", length="60") == OK
assert close(shown(layer, (1, 24, 25, 49)), [1.0, 1.0 + 23 / 24, 1.0, 1.0]), shown(layer, (1, 24, 25, 49))

# --- A numbered sequence shows an image a frame at any frame rate
folder = os.path.join(DIR, "seq")
for i in range(1, 11):
    png(os.path.join(folder, f"a_{i:04d}.png"), (i * 20, 0, 0))
layer = fresh(os.path.join(folder, "a_0001.png"))
assert ops.media.clip_drag(kind="TRIM_START", start="5") == OK
was = shown(layer, range(5, 11))
for fps in (12.0, 48.0, 23.976, 24.0):
    doc.fps = fps
    assert shown(layer, range(5, 11)) == was, (fps, was, shown(layer, range(5, 11)))

# --- Two packed files of one name are unpacked as two
for name, color in (("A", (255, 0, 0)), ("B", (0, 0, 255))):
    png(os.path.join(DIR, name, "pic.png"), color)
layer = fresh(os.path.join(DIR, "A", "pic.png"))
assert ops.media.clip_add(filepath=os.path.join(DIR, "B", "pic.png"), frame="20") == OK
assert ops.media.pack() == OK
home = os.path.join(DIR, "project")
png(os.path.join(home, "media", "pic.png"), (0, 255, 0))  # a file of the person's own, there before
path = os.path.join(home, "scene.oanim")
assert ops.wm.save_mainfile(filepath=path) == OK
shutil.rmtree(os.path.join(DIR, "A"))
shutil.rmtree(os.path.join(DIR, "B"))
assert ops.wm.open_mainfile(filepath=path) == OK
layer = next(l for l in L.all() if l.type == "MEDIA")
L.active = layer
assert ops.media.unpack() == OK
files = [c["filepath"] for c in layer.media_clips]
colors = [oanim.media.pixel(f, 0, 3, 3)[2][:3] for f in files]
assert colors == [(255, 0, 0), (0, 0, 255)], (colors, files)
assert oanim.media.pixel(os.path.join(home, "media", "pic.png"), 0, 3, 3)[2][:3] == (0, 255, 0), "the file there is kept"

# --- Locate on a packed clip shows the file picked
for name, color in (("D", (255, 0, 0)), ("E", (0, 0, 255))):
    png(os.path.join(DIR, name, name + ".png"), color)
layer = fresh(os.path.join(DIR, "D", "D.png"))
assert ops.media.pack() == OK
assert ops.media.locate(filepath=os.path.join(DIR, "E", "E.png")) == OK
assert not layer.media_clips[0]["packed"], "from its file now"

# --- Locate finds a renamed file for every clip of it: both halves of one cut in two, and a copy's
os.makedirs(os.path.join(DIR, "F"))
was, now = os.path.join(DIR, "F", "was.mp4"), os.path.join(DIR, "F", "now.mp4")
shutil.copy(os.path.join(MEDIA, "counting.mp4"), was)
layer = fresh(was)
assert ops.media.clip_split(frame="12") == OK
assert ops.layer.duplicate() == OK
png(os.path.join(DIR, "F", "other.png"), (1, 2, 3))
assert ops.media.clip_add(filepath=os.path.join(DIR, "F", "other.png"), frame="200") == OK
path = os.path.join(DIR, "located.oanim")
ops.wm.save_as_mainfile(filepath=path)
os.rename(was, now)
os.remove(os.path.join(DIR, "F", "other.png"))
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == OK
L.active = next(l for l in L.all() if l.type == "MEDIA")
assert ops.media.locate(filepath=now) == OK
clips = [(os.path.basename(c["filepath"]), c["missing"]) for l in L.all() if l.type == "MEDIA" for c in l.media_clips]
assert sorted(clips) == [("now.mp4", False)] * 4 + [("other.png", True)], clips

# --- A packed file is written under its own name alone, whatever folders a project says
png(os.path.join(DIR, "C", "odd.png"), (9, 9, 9))
layer = fresh(os.path.join(DIR, "C", "odd.png"))
assert ops.media.pack() == OK
good, bad = os.path.join(DIR, "good.oanim"), os.path.join(DIR, "bad.oanim")
ops.wm.save_copy(filepath=good)
out = os.path.join(tempfile.gettempdir(), "OpenAnimate", "packed")
with zipfile.ZipFile(good) as a:
    entry = next(n for n in a.namelist() if n.startswith("media/"))
    _, own, _ = entry.split("/", 2)
    # Another content id, so it isn't the one already held.
    fake = "ab" * (len(own) // 2)
    with zipfile.ZipFile(bad, "w") as b:
        for n in a.namelist():
            data = a.read(n)
            if n == entry:
                n = f"media/{fake}/../../escaped_{os.getpid()}.png"
            elif n == "document.json":
                data = data.replace(own.encode(), fake.encode()).replace(b"odd.png", b"gone.png")
            b.writestr(n, data)
assert ops.wm.open_mainfile(filepath=bad) == OK
layer = next(l for l in L.all() if l.type == "MEDIA")
L.active = layer
assert ops.media.reload() == OK
escaped = os.path.join(tempfile.gettempdir(), "OpenAnimate", f"escaped_{os.getpid()}.png")
wrote = os.path.exists(escaped)
if wrote:
    os.remove(escaped)
assert not wrote, "written outside its own folder"
assert os.path.exists(os.path.join(out, fake, f"escaped_{os.getpid()}.png")), "and still shown"
shutil.rmtree(os.path.join(out, fake))

# A looping sound cut in two goes round as it did, from where it began, not from the cut.
from oanim import _oanim

assert ops.wm.read_homefile(confirmed="1") == OK
oanim.data.document.fps = 24.0
tone = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media", "tone_then_silence.wav")
assert ops.media.add(filepath=tone, frame_start="0") == OK
clip = str(oanim.data.layers.active.media_clips[0]["id"])
assert ops.media.clip_set(clip=clip, end="LOOP") == OK and ops.media.clip_set(clip=clip, length="150") == OK
loudness = lambda: [round(max(abs(x) for x in _oanim.media_mix(f / 24.0, 1000)), 2) for f in range(0, 150, 6)]
was = loudness()
assert max(was) > 0.3 and min(was) < 0.1, was
assert ops.media.clip_split(frame="36") == OK and len(oanim.data.layers.active.media_clips) == 2
assert loudness() == was, (was, loudness())
shutil.rmtree(DIR, ignore_errors=True)

print("ok")
