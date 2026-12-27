"""Playing and rendering (in a window, a private copy): with Sync to Audio, going to another frame while it plays goes there
and plays on; Play Path Range loops where its range starts on frame 0; Render Animation's first picture leaves out an edit not
keyed, as its others do; and Recover Last Session opens the last session's work though a read-only project was quit from
before. In the background: a very long project name still has an autosave's name that fits.

Run with:  OpenAnimate --background --python tests/test_window_playing.py
"""

import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import time

import _oanim

# --- An autosave's name: 255 bytes at most, no letter cut in half
for name in ("walk", "\u8d70" * 80, "a" + "\u8d70" * 80, "ab" + "\u8d70" * 80, "x" * 250, "\u00e9" * 120, "\U0001F600" * 62):
    made = _oanim.autosave_name("/somewhere/" + name + ".oanim")
    assert made.endswith("_%d_autosave.oanim" % os.getpid()) and len(made.encode()) <= 240, (len(made.encode()), made)
    assert made[0] == name[0] and name.startswith(made[:made.index("_%d_autosave" % os.getpid())]), made
assert _oanim.autosave_name("").startswith("untitled_")

MEDIA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media")


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_playing_")
    running = []

    def start(first=False):
        """The app, with settings that stay from one start to the next."""
        session = os.path.join(work, "private.json")
        if os.path.exists(session):
            os.remove(session)
        script = os.path.join(work, "start.py")
        with open(script, "w") as f:
            f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                    "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                    % session)
        env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
        os.makedirs(env["LOCALAPPDATA"], exist_ok=True)
        proc = subprocess.Popen([sys.executable, "--python", script], env=env, cwd=work, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL)
        running.append(proc)
        for _ in range(120):
            if os.path.exists(session) and os.path.getsize(session) > 0:
                break
            assert proc.poll() is None, "the private copy closed"
            time.sleep(0.25)
        time.sleep(0.4)
        oa_remote.move_to_left_monitor(json.load(open(session))["pid"])

        def go(code, wait=0.1):
            out = oa_remote.run(session, "import json, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n"
                                         "doc, L = oanim.data.document, oanim.data.layers\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expr):
            return json.loads(go("print(json.dumps(%s))" % expr, 0).splitlines()[-1])

        def leave():
            try:
                go("ops.wm.quit(confirmed='1')")
            except (OSError, ValueError, AssertionError, RuntimeError):
                pass
            proc.wait(20)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        if first:
            go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 0.6)
        return go, get, leave

    try:
        go, get, leave = start(True)
        new = "ops.wm.read_homefile(confirmed='1')\n"

        def played(count, wait=0.1):
            out = []
            for _ in range(count):
                out.append(get("doc.frame_current"))
                time.sleep(wait)
            return out

        # --- Sync to Audio: another frame gone to while playing
        go(new + "ops.media.add(filepath=%r, frame_start='1')\ndoc.frame_end = 300\ndoc.sync_mode = 'AUDIO_SYNC'\n"
                 "doc.frame_current = 100\nops.screen.animation_play()" % os.path.join(MEDIA, "tone_then_silence.wav"), 0.5)
        at = get("doc.frame_current")
        assert at > 100, ("plays", at)
        go("doc.frame_current = 1", 0.05)
        back = played(5)
        assert 1 <= back[0] < 40 and back[-1] > back[0], back
        go("doc.frame_current = 200", 0.05)
        on = played(5)
        assert 200 <= on[0] < 240 and on[-1] > on[0], on
        go("ops.screen.animation_cancel()")

        # --- Play Path Range from frame 0
        go(new + "ops.layer.new()\nl = L.active\nl.add_curve([(0, 0), (.2, .3)])\ndoc.auto_key = True\ndoc.frame_end = 250\n"
                 "for f in (10, 20, 40):\n  doc.frame_current = f\n  l.location_x = f * .02\n"
                 "doc.frame_current = 5\ndoc.motion_paths = True\ndoc.path_all = False\ndoc.path_before = 1\ndoc.path_after = 1", 0.3)
        reach = get("list(wm.motion_path_range())")
        assert reach[0] == 0, reach
        go("ops.screen.animation_play_path_range()", 0.1)
        seen = played(12)
        go("ops.screen.animation_cancel()")
        assert max(seen) <= reach[1] and len(set(seen)) > 3, (reach, seen)

        # --- Render Animation from the frame shown, a move there not keyed
        go(new + "doc.width, doc.height = 160, 90\nops.layer.new()\nl = L.active\n"
                 "l.add_curve([(-.3, -.3), (.3, -.3), (.3, .3), (-.3, .3)], closed=True, fill=True)\ndoc.auto_key = True\n"
                 "for f, x in ((1, 0), (20, .5)):\n  doc.frame_current = f\n  l.location_x = x\n"
                 "doc.frame_current = 5\ndoc.auto_key = False\nl.location_x = -1", 0.3)
        pictures = {}
        for first in (5, 4):
            folder = os.path.join(work, "from%d" % first)
            go("ops.render.render_animation(filepath=%r, format='PNG', frame_start='%d', frame_end='5')" % (folder, first))
            for _ in range(100):
                if not get("wm.render_animation_status()")["running"]:
                    break
                time.sleep(0.05)
            last = sorted(os.listdir(folder))[-1]
            pictures[first] = open(os.path.join(folder, last), "rb").read()
        assert pictures[5] == pictures[4], "the first picture has the edit not keyed"
        assert get("L.active.location_x") == -1

        # --- A read-only project quit from, then other work: that is what Recover Last Session opens
        locked = os.path.join(work, "locked.oanim")
        go(new + "L.active.name = 'Locked'\nops.wm.save_as_mainfile(filepath=%r)\nops.wm.read_homefile(confirmed='1')" % locked, 0.2)
        os.chmod(locked, stat.S_IREAD)
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % locked, 0.2)
        leave()
        go, get, leave = start()
        go(new + "ops.layer.new()\nL.active.name = 'Later'", 0.2)
        leave()
        go, get, leave = start()
        go("ops.wm.recover_last_session(confirmed='1')", 0.3)
        assert "Later" in get("[l.name for l in L.all()]"), get("[l.name for l in L.all()]")
        assert not os.stat(locked).st_mode & stat.S_IWRITE, "the project itself stays read-only"

        print("in a window", flush=True)
    finally:
        for proc in running:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window playing: no GL, skipped")
else:
    in_a_window()
print("window playing: ok")
