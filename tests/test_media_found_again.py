"""Media that comes back: Locate finds the files of the folders that moved with the one picked, and never gives a clip another clip's
picture for having the same name; a file put back is read; a looping clip cut while its file is missing goes round as before once it
is found; packed media shows where the temp folder's first place can't be written."""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
HERE = os.path.dirname(os.path.abspath(__file__))
folder = tempfile.mkdtemp(prefix="oanim_media_again_")


def png(path, rgb):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress((b"\0" + bytes(rgb) * 8) * 8)) + chunk(b"IEND", b""))


def opened(path):
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}


def project(name, files):
    """A project with a Media layer for each name and file, saved."""
    ops.wm.read_homefile(confirmed="1")
    for layer, path in files.items():
        ops.layer.select_none()
        assert ops.media.add(filepath=path) == {'FINISHED'}
        layers.active.name = layer
    at = os.path.join(folder, name)
    assert ops.wm.save_as_mainfile(filepath=at) == {'FINISHED'}
    return at


def places():
    return {l.name: (os.path.relpath(l.media_clips[0]["filepath"], folder).replace("\\", "/"), l.media_clips[0]["missing"])
            for l in layers.all() if l.type == "MEDIA"}


# Two folders with a picture of one name each, moved together: each finds its own.
old = os.path.join(folder, "old")
png(old + "/run/0001.png", (255, 0, 0))
png(old + "/walk/0001.png", (0, 0, 255))
png(old + "/walk/deep/0001.png", (0, 255, 0))
at = project("moved.oanim", {"run": old + "/run/0001.png", "walk": old + "/walk/0001.png", "deep": old + "/walk/deep/0001.png"})
os.rename(old, folder + "/new")
opened(at)
assert oanim.media.missing_count() == 3
layers.active = layers["run"]
assert ops.media.locate(filepath=folder + "/new/run/0001.png") == {'FINISHED'}
assert places() == {"run": ("new/run/0001.png", False), "walk": ("new/walk/0001.png", False),
                    "deep": ("new/walk/deep/0001.png", False)}, places()

# Only the one folder there: the other clip stays missing rather than show the first one's picture.
opened(at)
os.rename(folder + "/new/walk", folder + "/away")
layers.active = layers["run"]
assert ops.media.locate(filepath=folder + "/new/run/0001.png") == {'FINISHED'}
assert places()["run"] == ("new/run/0001.png", False) and places()["walk"][1] and places()["deep"][1], places()

# Files of names of their own gathered in one folder are still found with the first.
png(folder + "/a/one.png", (1, 2, 3))
png(folder + "/b/two.png", (4, 5, 6))
at = project("gathered.oanim", {"one": folder + "/a/one.png", "two": folder + "/b/two.png"})
os.makedirs(folder + "/all")
os.rename(folder + "/a/one.png", folder + "/all/one.png")
os.rename(folder + "/b/two.png", folder + "/all/two.png")
opened(at)
layers.active = layers["one"]
assert ops.media.locate(filepath=folder + "/all/one.png") == {'FINISHED'}
assert places() == {"one": ("all/one.png", False), "two": ("all/two.png", False)}, places()

# Nor a picture of its name that another clip shows already, beside the file found; and of two missing ones of that name, the
# one that lay beside it before finds it, whichever comes first.
for gone in (("walk",), ("run", "walk")):
    old = os.path.join(folder, "mix%d" % len(gone))
    png(old + "/run/0001.png", (255, 0, 0))
    png(old + "/walk/0001.png", (0, 0, 255))
    png(old + "/run/title.png", (0, 255, 0))
    at = project("mix%d.oanim" % len(gone), {"walk": old + "/walk/0001.png", "run": old + "/run/0001.png",
                                             "title": old + "/run/title.png"})
    os.rename(old + "/walk", old + "/away")
    if len(gone) == 1:
        os.rename(old + "/run/title.png", old + "/run/renamed.png")
        now = "run"
    else:
        os.rename(old + "/run", old + "/other")
        os.rename(old + "/other/title.png", old + "/other/renamed.png")
        now = "other"
    opened(at)
    assert oanim.media.missing_count() == len(gone) + 1
    layers.active = layers["title"]
    assert ops.media.locate(filepath=old + "/%s/renamed.png" % now) == {'FINISHED'}
    got = places()
    assert got["walk"][1] and not got["run"][1] and got["run"][0].endswith("/%s/0001.png" % now), (gone, got)

# A video away while its project is opened, then put back: it plays.
video = os.path.join(folder, "clip.mp4")
shutil.copy(os.path.join(HERE, "data", "media", "counting.mp4"), video)
FRAMES = (1, 30, 60, 70, 90, 110, 140)


def shown():
    layer = next(l for l in layers.all() if l.type == "MEDIA")
    return [round(layer.media_shown(f)[1], 2) for f in FRAMES]


def loops():
    layers.active = next(l for l in layers.all() if l.type == "MEDIA")
    return layers.active


ops.wm.read_homefile(confirmed="1")
doc.fps = 24.0
assert ops.media.add(filepath=video) == {'FINISHED'}
loops()
ops.media.clip_set(end="LOOP", length="150")
assert ops.wm.save_as_mainfile(filepath=folder + "/loop.oanim") == {'FINISHED'}
was = shown()
assert len(set(was)) > 4, was
with zipfile.ZipFile(folder + "/loop.oanim") as z:
    parts = {n: z.read(n) for n in z.namelist()}
parts["document.json"] = parts["document.json"].replace(b"clip.mp4", b"back.mp4")
with zipfile.ZipFile(folder + "/loop.oanim", "w") as z:
    for n, data in parts.items():
        z.writestr(n, data)
opened(folder + "/loop.oanim")
assert oanim.media.missing_count() == 1 and set(shown()) == {0.0}, shown()
shutil.copy(video, folder + "/back.mp4")
opened(folder + "/loop.oanim")
assert oanim.media.missing_count() == 0 and shown() == was, ("put back, not read", shown(), was)

# Cut while missing, then found: it goes round from where it did.
parts["document.json"] = parts["document.json"].replace(b"back.mp4", b"gone.mp4")
with zipfile.ZipFile(folder + "/loop.oanim", "w") as z:
    for n, data in parts.items():
        z.writestr(n, data)
opened(folder + "/loop.oanim")
loops()
assert ops.media.clip_split(frame="41") == {'FINISHED'}
assert ops.media.locate(filepath=video) == {'FINISHED'}
assert shown() == was, ("cut while missing", shown(), was)

# Played frame by frame at another rate than the scene's too: the part after the cut goes on where it was cut.
for fps in (24.0, 12.0):
    ops.wm.read_homefile(confirmed="1")
    doc.fps = fps
    assert ops.media.add(filepath=video) == {'FINISHED'}
    loops()
    assert ops.media.clip_set(timing="FRAME_BY_FRAME", length="150") == {'FINISHED'}
    was = shown()
    assert ops.wm.save_as_mainfile(filepath=folder + "/stepped.oanim") == {'FINISHED'}
    with zipfile.ZipFile(folder + "/stepped.oanim") as z:
        parts = {n: z.read(n) for n in z.namelist()}
    parts["document.json"] = parts["document.json"].replace(b"clip.mp4", b"gone.mp4")
    with zipfile.ZipFile(folder + "/stepped.oanim", "w") as z:
        for n, data in parts.items():
            z.writestr(n, data)
    opened(folder + "/stepped.oanim")
    loops()
    # (Saved again while missing, it is still known.)
    assert ops.wm.save_as_mainfile(filepath=folder + "/stepped.oanim") == {'FINISHED'}
    opened(folder + "/stepped.oanim")
    loops()
    assert ops.media.clip_split(frame="41") == {'FINISHED'}
    assert ops.media.locate(filepath=video) == {'FINISHED'}
    assert shown() == was, ("cut while missing, frame by frame", fps, shown(), was)

# Packed media where the temp folder's own place belongs to someone else (a file stands in its way here).
CHILD = """
import oanim, sys
assert oanim.ops.wm.open_mainfile(filepath=%r, confirmed="1") == {'FINISHED'}
oanim.data.document.frame_current = 1
next(l for l in oanim.data.layers.all() if l.type == 'MEDIA').media_guide = False
assert oanim.ops.export.svg(filepath=%r) == {'FINISHED'}
"""
at = project("packed.oanim", {"two": folder + "/all/two.png"})
layers.active = layers["two"]
assert ops.media.pack() == {'FINISHED'}
assert ops.wm.save_mainfile(filepath=at) == {'FINISHED'}
temp = os.path.join(folder, "temp")
os.makedirs(temp)
with open(os.path.join(temp, "OpenAnimate"), "w") as f:
    f.write("in the way")
script = os.path.join(folder, "child.py")
with open(script, "w") as f:
    f.write(CHILD % (at, folder + "/packed.svg"))
env = dict(os.environ, TMPDIR=temp, TEMP=temp, TMP=temp)
done = subprocess.run([sys.executable, "--background", "--python", script],
                      env=env, capture_output=True, text=True)
assert done.returncode == 0, done.stdout + done.stderr
with open(folder + "/packed.svg", encoding="utf-8") as f:
    assert "<image" in f.read(), ("no picture", done.stdout)

shutil.rmtree(folder, ignore_errors=True)
print("Media found again: ok")
