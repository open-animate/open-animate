"""A window left alone holds no more memory frame after frame (ui_boxes_begin in editors/editors.cc). The panel boxes
split what they draw into channels with an ImGui splitter, whose buffers go only with its ClearFreeMemory: reset by
writing over it, Properties lost two of them every frame, a gigabyte an hour at 60 frames a second.

Drawing the window needs one, and its GL, which a background run hasn't: this starts a private copy of the same build
(its own LOCALAPPDATA, on the left monitor, not taking the focus) and counts the blocks ImGui holds (_oanim.imgui_blocks)
over some hundred frames: with nothing open, with a line drawn and picked, and playing.

Run with:  OpenAnimate --background --python tests/test_idle_memory.py
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
import oa_remote

FRAMES = 120

work = tempfile.mkdtemp(prefix="oanim_idle_")
session = os.path.join(work, "private.json")
start = os.path.join(work, "start.py")
with open(start, "w") as f:
    f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
            "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n" % session)
env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
os.makedirs(env["LOCALAPPDATA"])
proc = subprocess.Popen([sys.executable, "--python", start], env=env, cwd=work, stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL)


def go(code):
    return oa_remote.run(session, "import oanim, _oanim, json\n" + code)


def blocks():
    return json.loads(go("print(json.dumps(_oanim.imgui_blocks()))"))


def after(frames):
    """The blocks held and the frame reached, once `frames` more are drawn."""
    want = blocks()[1] + frames
    end = time.time() + 150.0  # (A computer without a graphics card draws some two frames a second.)
    while True:
        held, frame = blocks()
        if frame >= want:
            return held, frame
        assert time.time() < end, ("the window draws", frame, want)
        time.sleep(0.05)


def holds_level(what):
    # (The first frames after a change make buffers that are then kept.)
    held, frame = after(FRAMES)
    then, later = after(FRAMES)
    assert held > 0, "ImGui's blocks are counted"
    assert then - held < (later - frame) // 10, (what, "blocks more", then - held, "over frames", later - frame)
    print("  %s: %+d blocks over %d frames" % (what, then - held, later - frame))


try:
    for _ in range(240):
        if os.path.exists(session) and os.path.getsize(session) > 0:
            break
        assert proc.poll() is None, "the private copy closed"
        time.sleep(0.25)
    time.sleep(0.5)
    oa_remote.move_to_left_monitor(json.load(open(session))["pid"])
    go("oanim.ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"))
    holds_level("nothing open")
    go("oanim.ops.layer.new()\n"
       "oanim.data.layers.active.add_curve([(-0.5, 0.0), (0.5, 0.2)], fill=False)\n"
       "oanim.ops.mesh.select_all()")
    holds_level("a line picked")
    go("oanim.ops.screen.animation_play()")
    holds_level("playing")
finally:
    proc.kill()
    proc.wait()
    shutil.rmtree(work, ignore_errors=True)
print("test_idle_memory: OK")
