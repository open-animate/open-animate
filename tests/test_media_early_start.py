"""Media clips can start before frame 1, even before frame 0: a media layer has no setup pose to wait for. The part
before the scene's start is the clip's hidden lead-in, never played or rendered; a clip covering frame 0 shows there
(one starting later leaves frame 0 showing what frame 1 does, as before); its sound starts partway through; the start
is saved as it is.

Run with:  OpenAnimate --background --python tests/test_media_early_start.py
"""

import os
import tempfile

import oanim

HERE = os.path.dirname(os.path.abspath(__file__))
MEDIA = os.path.join(HERE, "data", "media")
VIDEO = os.path.join(MEDIA, "counting.mp4")  # 2 s
STILL = os.path.join(MEDIA, "still.png")
TONE = os.path.join(MEDIA, "tone_then_silence.wav")  # 0.5 s of 1 kHz at half volume, then 0.5 s of silence

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
doc.fps = 24.0


def near(a, b, tol):
    return abs(a - b) <= tol


def clip(layer):
    (c,) = layer.media_clips
    return c


# --- Added before frame 1, and set there: kept ---------------------------------------------------------------------------
assert ops.media.add(filepath=VIDEO, frame_start="-5") == {'FINISHED'}
video = layers.active
assert clip(video)["start"] == -5, clip(video)
cid = clip(video)["id"]
assert ops.media.clip_set(clip=str(cid), start="-10") == {'FINISHED'}
assert clip(video)["start"] == -10 and clip(video)["length"] == 48, clip(video)

# Real time: frame f shows (f - start) / 24 s.
assert near(video.media_shown(1)[1], 11 / 24.0, 1e-6), video.media_shown(1)
assert near(video.media_shown(0)[1], 10 / 24.0, 1e-6), ("a clip covering frame 0 shows there", video.media_shown(0))
assert video.media_shown(38) is None, "it ends where its length says (frames -10 to 37)"

# --- Dragged in the timeline: moves and trims go past frame 1 ------------------------------------------------------------
assert ops.media.clip_drag(clip=str(cid), kind="MOVE", start="-20") == {'FINISHED'}
assert clip(video)["start"] == -20, clip(video)
# A trim can't go before the file's start (its In is 0): held at the clip's start.
assert ops.media.clip_drag(clip=str(cid), kind="TRIM_START", start="-30") in ({'FINISHED'}, {'CANCELLED'})
assert clip(video)["start"] == -20 and clip(video)["in_point"] == 0.0, clip(video)
assert ops.media.clip_drag(clip=str(cid), kind="TRIM_START", start="-14") == {'FINISHED'}
assert clip(video)["start"] == -14 and near(clip(video)["in_point"], 6 / 24.0, 1e-6), clip(video)
# ...then back to before it again, as far as the file goes.
assert ops.media.clip_drag(clip=str(cid), kind="TRIM_START", start="-40") == {'FINISHED'}
assert clip(video)["start"] == -20 and near(clip(video)["in_point"], 0.0, 1e-6), clip(video)

# A still has no file start: its trim goes anywhere.
assert ops.media.add(filepath=STILL) == {'FINISHED'}
still = layers.active
sid = clip(still)["id"]
assert ops.media.clip_drag(clip=str(sid), kind="TRIM_START", start="-8") == {'FINISHED'}
assert clip(still)["start"] == -8, clip(still)
assert still.media_shown(0) is not None and still.media_shown(-3) is not None

# A start past what anyone needs is held (and never wraps round).
assert ops.media.clip_set(clip=str(sid), start=str(-2**31)) == {'FINISHED'}
assert clip(still)["start"] >= -1000000 and clip(still)["start"] < 0, clip(still)
assert ops.media.clip_set(clip=str(sid), start="-8") == {'FINISHED'}

# --- A clip starting later: frame 0 shows what frame 1 does, as before ---------------------------------------------------
assert ops.media.add(filepath=VIDEO, frame_start="4") == {'FINISHED'}
late = layers.active
assert late.media_shown(0) is None and late.media_shown(4)[1] == 0.0
assert ops.media.clip_set(clip=str(clip(late)["id"]), start="1") == {'FINISHED'}
assert late.media_shown(0)[1] == 0.0, "the setup frame shows what frame 1 does"
for l in (video, late):
    l.media_muted = True

# --- Sound: starts partway through -------------------------------------------------------------------------------------
assert ops.media.add(filepath=TONE, frame_start="-12") == {'FINISHED'}
tone = layers.active
assert clip(tone)["start"] == -12


def peak(seconds, frames=480):
    return max(abs(x) for x in oanim.media.mix(seconds, frames))


# Frame 1 is half a second (and a frame) into the file: the silent half.
assert peak(1 / 24.0 + 0.1) < 0.01, peak(1 / 24.0 + 0.1)
assert ops.media.clip_set(clip=str(clip(tone)["id"]), start="-6") == {'FINISHED'}
# Now frame 1 is a quarter second (and a frame) in: still the tone.
assert near(peak(1 / 24.0 + 0.05), 0.5, 0.05), peak(1 / 24.0 + 0.05)

# --- Saved and opened again: the starts as they were ------------------------------------------------------------------
path = os.path.join(tempfile.mkdtemp(prefix="oanim_early_"), "early.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path) == {'FINISHED'}
starts = {l.name: clip(l)["start"] for l in layers.all() if l.type == "MEDIA"}
assert sorted(starts.values()) == [-20, -8, -6, 1], starts

print("media early start: ok")
