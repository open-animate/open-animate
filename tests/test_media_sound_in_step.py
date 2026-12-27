"""A video's sound plays with its picture: one whose sound starts later than its picture is silent until then, and one on
Loop goes round with its picture, however long its sound is.

Run with:  OpenAnimate --background --python tests/test_media_sound_in_step.py
"""

import os

import oanim
from oanim import _oanim

MEDIA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media")
LATE = os.path.join(MEDIA, "late_sound.mp4")  # 2 s at 24 fps, white from 1 s to 1.1 s and a beep then; its sound 0.5 to 1.6 s
COUNTING = os.path.join(MEDIA, "counting.mp4")  # its sound from the start
TONE = os.path.join(MEDIA, "tone_then_silence.wav")  # sound alone, from the start

RATE = 48000
doc = oanim.data.document
ops = oanim.ops


def beeps(seconds):
    """When each beep starts, as the document plays."""
    sound = _oanim.media_mix(0.0, int(RATE * seconds))
    per_second = len(sound) / seconds
    starts, last = [], -1.0
    for i, v in enumerate(sound):
        if abs(v) > 0.05:
            t = i / per_second
            if t - last > 0.05:
                starts.append(t)
            last = t
    return starts


def add(path):
    ops.wm.read_homefile(confirmed="1")
    doc.fps, doc.frame_current = 24, 0
    assert ops.media.add(filepath=path, frame_start="0") == {"FINISHED"}
    return oanim.data.layers.active


# --- A sound that starts later than its picture ---------------------------------------------------------------------
layer = add(LATE)
(beep,) = beeps(2.0)
flash = next(f / 24.0 for f in range(48) if _oanim.media_pixel(LATE, False, (f + 0.5) / 24.0, 32, 24)[2][0] > 128)
assert abs(flash - 1.0) < 1e-6 and abs(beep - flash) < 0.03, (flash, beep)

# --- Those that start with the file aren't held back ----------------------------------------------------------------
for path in (COUNTING, TONE):
    add(path)
    first = beeps(0.4)[0]
    assert first < 0.03, (path, first)

# --- On Loop, a beep with every flash, the sound ending before the picture -------------------------------------------
for fps, timing, every in ((24, "REAL_TIME", 2.0), (12, "FRAME_BY_FRAME", 4.0)):
    layer = add(LATE)
    doc.fps = fps
    clip = str(layer.media_clips[0]["id"])
    assert ops.media.clip_set(clip=clip, end="LOOP", timing=timing) == {"FINISHED"}
    ops.media.clip_set(clip=clip, length=str(int(fps * every * 4)))
    heard = beeps(every * 4)
    flashes = [every * (n + 0.5) for n in range(4)]
    assert len(heard) == 4 and all(abs(a - b) < 0.05 for a, b in zip(heard, flashes)), (timing, heard, flashes)

print("test_media_sound_in_step: ok")
