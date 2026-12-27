"""A project's folder moved, its media with it: opened there, the media are found beside the file. Quit with nothing changed,
the last session recovered finds them too: its copy of the file, kept elsewhere, says where they are now, not where they
were and how far from the file. And a file another window saved over since it was opened: the last session recovered is
the one quit here, not the other window's.

Quitting and recovering need the app's own window and settings: this starts private copies of the same build (their own
LOCALAPPDATA, on the left monitor, not taking the focus) one after the other, driven over remote control.

Run with:  OpenAnimate --background --python tests/test_recover_moved_media.py
"""

import _oanim


def in_a_window():
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    here = os.path.dirname(os.path.abspath(__file__))
    sys.path.insert(0, os.path.join(here, "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_recover_moved_")
    env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
    env["XDG_DATA_HOME"] = env["LOCALAPPDATA"]
    os.makedirs(env["LOCALAPPDATA"])
    running = []

    def started():
        """A copy of the app: what runs code in it, and its process."""
        session = os.path.join(work, "private%d.json" % len(running))
        start = os.path.join(work, "start.py")
        with open(start, "w") as f:
            f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                    "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                    % session)
        proc = subprocess.Popen([sys.executable, "--python", start], env=env, cwd=work, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL)
        running.append(proc)
        for _ in range(120):
            if os.path.exists(session) and os.path.getsize(session) > 0:
                break
            assert proc.poll() is None, "the private copy closed"
            time.sleep(0.5)
        time.sleep(0.5)
        oa_remote.move_to_left_monitor(json.load(open(session))["pid"])

        def go(code):
            out = oa_remote.run(session, "import json, oanim\nops = oanim.ops\n" + code)
            time.sleep(0.3)
            return out.strip()

        return go, proc

    clips = ("print(json.dumps([(c['filepath'], c['missing']) for l in oanim.data.layers.all() if l.type == 'MEDIA'"
             " for c in l.media_clips]))")
    try:
        was, now = os.path.join(work, "was"), os.path.join(work, "now")
        os.makedirs(os.path.join(was, "media"))
        media = os.path.join(here, "data", "media")
        picture = sorted(n for n in os.listdir(media) if n.endswith(".png"))[0]
        shutil.copy(os.path.join(media, picture), os.path.join(was, "media", picture))
        go, proc = started()
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"))
        go("ops.wm.read_homefile(confirmed='1')\nops.media.add(filepath=%r)\nops.wm.save_as_mainfile(filepath=%r)\n"
           "ops.wm.read_homefile(confirmed='1')" % (os.path.join(was, "media", picture), os.path.join(was, "walk.oanim")))
        os.rename(was, now)
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % os.path.join(now, "walk.oanim"))
        found = json.loads(go(clips))
        assert len(found) == 1 and not found[0][1] and os.path.samefile(found[0][0], os.path.join(now, "media", picture)), found
        try:
            go("ops.wm.quit(confirmed='1')")
        except (ValueError, OSError):
            pass  # it can close the connection before its answer is out
        proc.wait(timeout=60)
        go, proc = started()
        go("ops.wm.recover_last_session(confirmed='1')")
        assert json.loads(go(clips)) == found, (json.loads(go(clips)), found)
        # Open here, saved over by another window since, quit with nothing changed.
        names = "print(json.dumps([l.name for l in oanim.data.layers.all()]))"
        shared, other = os.path.join(work, "shared.oanim"), os.path.join(work, "other.oanim")
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\noanim.data.layers.active.name = 'Theirs'\n"
           "ops.wm.save_as_mainfile(filepath=%r)\noanim.data.layers.active.name = 'Ours'\n"
           "ops.wm.save_as_mainfile(filepath=%r)" % (other, shared))
        ours = json.loads(go(names))
        assert "Ours" in ours, ours
        shutil.copy(other, shared)
        try:
            go("ops.wm.quit(confirmed='1')")
        except (ValueError, OSError):
            pass
        proc.wait(timeout=60)
        go, proc = started()
        go("ops.wm.recover_last_session(confirmed='1')")
        assert json.loads(go(names)) == ours, (json.loads(go(names)), ours)
        print("in a window", flush=True)
    finally:
        for proc in running:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("recover_moved_media: no GL, the private copies skipped")
else:
    in_a_window()
print("recover_moved_media: ok")
