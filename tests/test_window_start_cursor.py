"""In a private copy: the timeline's Start pushed past the End and let go of with Esc, or dragged back, leaves the End where it was
and adds no undo step for nothing. The Cursor tool places the 2D cursor whatever layer is active.
Run: OpenAnimate --background --python tests/test_window_start_cursor.py
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

import _oanim

def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_window_start_cursor_")
    session = os.path.join(work, "private.json")
    start = os.path.join(work, "start.py")
    with open(start, "w") as f:
        f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                % session)
    env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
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
        oa_remote.move_to_left_monitor(json.load(open(session))["pid"])

        def go(code, wait=0.1):
            out = oa_remote.run(session, "import json, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n"
                                         "doc, L = oanim.data.document, oanim.data.layers\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expr):
            return json.loads(go("print(json.dumps(%s))" % expr, 0).splitlines()[-1])

        def mouse(x, y, more=""):
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.06)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.15)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.25)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.25)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        def drag(a, by, end):
            """Dragged from `a`, and let go of, or first put back with Esc or a right click."""
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in (.3, .6, 1):
                mouse(a[0] + by[0] * t, a[1] + by[1] * t, ", None, True")
            b = (a[0] + by[0], a[1] + by[1])
            if end == "Escape":
                key("Escape")
            elif end == "right":
                mouse(*b, ", 1, True")
                mouse(*b, ", 1, False")
            mouse(*b, ", 0, False")
            time.sleep(0.2)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def saved():
            path = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                return json.loads(z.read("document.json"))

        # --- The timeline's Start dragged past the End
        for preview in (False, True):
            go("ops.wm.read_homefile(confirmed='1')\ndoc.frame_end = 50" + ("\nops.anim.previewrange_set(frame_start='4', frame_end='50')" if preview else ""), 0.6)
            span = lambda: [saved()["document"][k] for k in (("frame_preview_start", "frame_preview_end") if preview else
                                                             ("frame_start", "frame_end"))]
            was, before = span(), len(steps())
            for end in (("right",) if preview else ("Escape",)):
                drag((984, 694), (500, 0), end)
                assert span() == was and len(steps()) == before, (preview, end, was, span(), steps())
            # Past it and part of the way back: the End as it was; let go of past it, the End goes along.
            mouse(984, 694)
            mouse(984, 694, ", 0, True")
            far = []
            for x in (990, 1040, 1200, 1400, 1200, 1040, 1004):
                mouse(x, 694, ", None, True")
                far.append(get("doc.frame_preview_end" if preview else "doc.frame_end"))
            mouse(1004, 694, ", 0, False")
            time.sleep(0.2)
            start, last = span()
            assert max(far) > 100 and was[0] < start < was[1] and last == was[1], (preview, was, far, start, last)

        # --- The Cursor tool with a layer that has no points to edit
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_raster(); L.active.name = 'Paint'\nops.layer.new_group(); "
           "L.active.name = 'Group'\nops.layer.new_bone(); L.active.name = 'Rig'\nops.layer.new(); L.active.name = 'Shut'\n"
           "L.active.add_curve([(0, 0), (.3, 0)])\nL.active.locked = True", 0.6)
        for name in ("Paint", "Group", "Rig", "Shut"):
            # (Each kind of layer has a tool of its own, taken up a frame after it is made active.)
            go("L.active = next(l for l in L.all() if l.name == %r)" % name, 0.3)
            go("ops.wm.tool_cursor()", 0.3)
            seen = []
            for x in (400, 900):
                click(x, 450)
                seen.append(get("list(wm.cursor())"))
            assert seen[1][0] - seen[0][0] > 1.0 and abs(seen[1][1] - seen[0][1]) < 1e-3, (name, seen)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window start and cursor: no GL, skipped")
else:
    in_a_window()
print("window start and cursor: ok")
