"""Names between a project and the system's files, in a private copy whose file window is a stand-in (Linux): Save, Export SVG and
Export PDF offer the document's name as a file can have it, and a picture whose file name isn't readable text is refused, since a
project couldn't be saved with it.
Run: OpenAnimate --background --python tests/test_window_file_names.py
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

import _oanim

HERE = os.path.dirname(os.path.abspath(__file__))


def in_a_window():
    sys.path.insert(0, os.path.join(HERE, "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_window_file_names_")
    session = os.path.join(work, "private.json")
    start = os.path.join(work, "start.py")
    with open(start, "w") as f:
        f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                % session)
    # The stand-in: writes what it is asked, and answers what `answer` holds, once.
    os.makedirs(os.path.join(work, "bin"))
    chooser = os.path.join(work, "bin", "zenity")
    with open(chooser, "w") as f:
        f.write("#!/bin/sh\ncd '%s'\necho \"$@\" >> calls\n[ \"$1\" = --version ] && echo 4.0.1 && exit 0\n"
                "[ -f answer ] && cat answer && rm answer && exit 0\nexit 1\n" % work)
    os.chmod(chooser, 0o755)
    env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
    env.update(PATH=os.path.join(work, "bin") + ":" + env.get("PATH", "/usr/bin:/bin"), SDL_FILE_DIALOG_DRIVER="zenity",
               DBUS_SESSION_BUS_ADDRESS="unix:path=" + os.path.join(work, "none"))
    os.makedirs(env["LOCALAPPDATA"])
    proc = subprocess.Popen([sys.executable, "--python", start], env=env, cwd=work, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        for _ in range(120):
            if os.path.exists(session) and os.path.getsize(session) > 0:
                break
            assert proc.poll() is None, "the private copy closed"
            time.sleep(0.5)
        time.sleep(0.5)

        def go(code, wait=0.1):
            out = oa_remote.run(session, "import json, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n"
                                         "doc, L = oanim.data.document, oanim.data.layers\n" + code)
            time.sleep(wait)
            return out.strip()

        def calls():
            path = os.path.join(work, "calls")
            return open(path, errors="replace").read().splitlines() if os.path.exists(path) else []

        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')", 0.4)

        for name, clean in (("Walk 1/2", "Walk 1_2"), ("Scene 3: why?", "Scene 3_ why_")):
            go("doc.name = %r" % name)
            for op, end in (("wm.save_mainfile", ".oanim"), ("export.svg", "_0000.svg"), ("export.pdf", "_0000.pdf")):
                before = len(calls())
                go("ops.%s()" % op)
                for _ in range(40):
                    asked = [c for c in calls()[before:] if "--filename" in c]
                    if asked:
                        break
                    time.sleep(0.2)
                assert asked and clean + end in asked[0], (name, op, asked)
                time.sleep(0.3)

        odd = os.path.join(work, "odd").encode()
        os.makedirs(odd)
        shutil.copy(os.path.join(HERE, "data", "media", "still.png").encode(), odd + b"/caf\xe9.png")
        path = os.path.join(work, "p.oanim")
        go("doc.name = 'P'\nops.wm.save_as_mainfile(filepath=%r)" % path, 0.4)
        layers = go("print(len(L.all()))")
        with open(os.path.join(work, "answer"), "wb") as f:
            f.write(odd + b"/caf\xe9.png\n")
        go("ops.media.add()", 0.2)
        for _ in range(40):
            if not os.path.exists(os.path.join(work, "answer")):
                break
            time.sleep(0.2)
        time.sleep(0.6)
        assert "rename it first" in go("print(wm.banner_report())"), go("print(wm.banner_report())")
        assert go("print(len(L.all()))") == layers
        assert go("print(ops.wm.save_mainfile())") == "{'FINISHED'}" and proc.poll() is None
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if not sys.platform.startswith("linux"):
    print("window file names: another system's file window, skipped")
elif _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window file names: no GL, skipped")
else:
    in_a_window()
print("window file names: ok")
