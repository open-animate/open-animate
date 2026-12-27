"""The splash screen (wm/splash.*): what it lists, and that Open Animate started without a file or a script starts on
a new General document with the splash over it, not on the file open when it last quit. The start needs a window
(where there is GL): this starts a private copy of the same build with no arguments, its preferences turning remote
control on, and asks it over remote control. In the background, the rows.

Run with:  OpenAnimate --background --python tests/test_splash.py
"""

import os

import _oanim

ICONS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scripts", "icons")

recent = [(r"C:\Animation\walk %d.oanim" if os.name == "nt" else "/media/Animation/walk %d.oanim") % i for i in range(7)]
items = _oanim.splash_items(recent)

# Start: New File, Open... and Recover Last Session, run by their operators, with the keymap's shortcuts.
start = items["start"]
assert [r["label"] for r in start] == ["New File", "Open...", "Recover Last Session"], start
assert [r["op"] for r in start] == ["wm.read_homefile", "wm.open_mainfile", "wm.recover_last_session"], start
assert start[0]["shortcut"] == "Ctrl N" and start[1]["shortcut"] == "Ctrl O", start
assert start[0]["enabled"] and start[1]["enabled"], start

# Recent Files: the newest five by name, each opening its file, then More... for the rest.
rec = items["recent"]
assert [r["label"] for r in rec] == ["walk %d.oanim" % i for i in range(5)] + ["More..."], rec
assert all(r["file"] == recent[i] and r["op"] == "wm.open_mainfile" and r["icon"] == "file_oanim"
           for i, r in enumerate(rec[:5])), rec
assert rec[5]["file"] == "" and rec[5]["op"] == "", rec
few = _oanim.splash_items(recent[:2])["recent"]
assert [r["label"] for r in few] == ["walk 0.oanim", "walk 1.oanim", "More..."], few
assert _oanim.splash_items([])["recent"] == []

# Along the bottom: two web pages, and Report a Bug's window.
bottom = items["bottom"]
assert [r["label"] for r in bottom] == ["What's New", "Support Open Animate", "Report a Bug"], bottom
assert all(r["url"].startswith("https://") and r["op"] == "" for r in bottom[:2]), bottom
assert bottom[2]["op"] == "wm.report_bug" and bottom[2]["url"] == "" and bottom[2]["icon"] == "bug", bottom[2]

# Every icon it draws is there.
for row in start + rec + bottom:
    assert os.path.exists(os.path.join(ICONS, row["icon"] + ".svg")), row["icon"]

# A background run shows no splash.
assert _oanim.splash_is_open() is False
# Help > Splash Screen asks for it.
assert __import__("oanim").ops.wm.splash() == {'FINISHED'}
assert _oanim.splash_is_open() is True


def start_in_a_window():
    """A private copy started with no file or script, its last session's file there to reopen and in its recent
    files. Returns what it shows at the start (splash open, the file open), after a click outside the splash, after
    a click on its first recent file, each as (splash open, the file open), and beside Preferences (see below)."""
    import json
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_splash_")
    data = os.path.join(work, "appdata", "OpenAnimate")
    os.makedirs(data)
    # What the app opened at every start before: the file open when it last quit, named in last_session.txt.
    last = os.path.join(work, "last.oanim")
    _oanim_ops = __import__("oanim").ops
    _oanim_ops.wm.save_copy(filepath=last)
    with open(os.path.join(data, "last_session.txt"), "w") as f:
        f.write(last)
    with open(os.path.join(data, "recent-files.txt"), "w") as f:
        f.write(os.path.abspath(last) + "\n")
    port = 20000 + os.getpid() % 20000
    with open(os.path.join(data, "preferences.json"), "w") as f:
        json.dump({"remote_control": True, "remote_port": port}, f)
    env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
    proc = subprocess.Popen([sys.executable], env=env, cwd=work, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        session = os.path.join(data, "remote", "%d.json" % proc.pid)
        for _ in range(120):
            assert proc.poll() is None, "the private copy closed"
            if os.path.exists(session) and os.path.getsize(session) > 0:
                break
            time.sleep(0.5)
        time.sleep(1.0)

        def state():
            """(splash drawn, the file open)."""
            return oa_remote.run_json(session, "import _oanim, json\n"
                                               "print(json.dumps([_oanim.splash_rect()[2] > 0, _oanim.file_state()[0]]))")

        # The asset library's prompt comes first: answered, the splash shows.
        oa_remote.run(session, "import oanim\noanim.ops.preferences.asset_library_set(directory=%r)"
                      % os.path.join(work, "library"))
        time.sleep(1.0)

        def click(fx, fy):
            """A left click at a place given in the splash's own measures (500 wide), from where it is drawn."""
            x, y, w, h = oa_remote.run_json(session, "import _oanim, json\nprint(json.dumps(_oanim.splash_rect()))")
            assert w > 0, "the splash is drawn"
            u = w / 500.0
            oa_remote.run(session, "import oanim\n"
                                   "oanim.wm.mouse_simulate(%r, %r, button=0, down=True)\n"
                                   "oanim.wm.mouse_simulate(%r, %r, button=0, down=False)"
                                   % (x + fx * u, y + fy * u, x + fx * u, y + fy * u))
            time.sleep(1.5)

        # Its picture is made at the screen's own pixels (two to a unit on a Retina screen), so none is blurred.
        scale = oa_remote.call(session, "screenshot", max_size=8000)["result"]["scale"]
        wide, art = oa_remote.run_json(session, "import _oanim, json\n"
                                                "print(json.dumps([_oanim.splash_rect()[2], _oanim.splash_art_pixels()]))")
        assert abs(art - wide * scale) <= 1, ("the splash's picture is the screen's pixels wide", art, wide, scale)

        at_start = state()
        # Left of it, over the viewport.
        click(-60, 100)
        after_outside = state()

        # Help > Splash Screen with Preferences open: a window beside it, blocking nothing; a click outside it (on
        # Preferences) leaves it; Preferences closed, it is a prompt again, which a click outside closes.
        def beside():
            return oa_remote.run_json(session, "import _oanim, json\n"
                                               "print(json.dumps([_oanim.splash_rect()[2] > 0, _oanim.splash_is_beside()]))")
        oa_remote.run(session, "import _oanim\n_oanim.preferences_window_open('themes')")
        time.sleep(0.5)
        oa_remote.run(session, "import oanim\noanim.ops.wm.splash()")
        time.sleep(1.0)
        beside_prefs = beside()
        click(500 + 40, 120)
        beside_after_click = beside()
        oa_remote.run(session, "import _oanim\n_oanim.preferences_window_close()")
        time.sleep(1.0)
        prompt_again = beside()
        click(-60, 100)
        prompt_after_click = beside()

        oa_remote.run(session, "import _oanim\n_oanim.splash_open()")
        time.sleep(1.0)
        # The first row of Recent Files.
        click(264 + 40, 250 + 40 + 10)
        after_recent = state()
        return at_start, after_outside, after_recent, (beside_prefs, beside_after_click, prompt_again,
                                                       prompt_after_click)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("splash: no GL, the start in a window skipped")
else:
    at_start, after_outside, after_recent, with_prefs = start_in_a_window()
    assert at_start[0] is True, "the splash shows at a start with no file"
    assert at_start[1] == "", ("a start with no file is a new document, not the last session's file", at_start)
    assert after_outside == [False, ""], ("a click outside closes the splash and does nothing else", after_outside)
    assert after_recent[0] is False and after_recent[1].lower().endswith("last.oanim"), \
        ("a recent file picked opens it and closes the splash", after_recent)
    assert with_prefs[0] == [True, True], ("Help > Splash Screen beside Preferences: a window beside it", with_prefs)
    assert with_prefs[1] == [True, True], ("a click outside it, on Preferences, leaves it open", with_prefs)
    assert with_prefs[2] == [True, False], ("Preferences closed, it is a prompt again", with_prefs)
    assert with_prefs[3] == [False, False], ("and a click outside closes it again", with_prefs)
print("splash: ok")
