"""A value or a name typed in Properties, no Enter, then something else clicked (in a window, a private copy): it goes to what
it was typed for, not to the layer or shape the click picks, and is never lost; a click in the field itself goes on typing.

Run with:  OpenAnimate --background --python tests/test_window_typed_then_clicked.py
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
    work = tempfile.mkdtemp(prefix="oanim_put_back_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.03)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.08)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.12)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.12)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        def bones():
            return get("[{k: v for k, v in b.items() if not k.startswith('select')} for b in L.active.bones]")

        def unsaved():
            return get("list(_oanim.file_state())")[1]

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

        def layout(areas, parts):
            """The file open now, opened again with its window laid out so."""
            path = os.path.join(work, "laid.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                files = {n: z.read(n) for n in z.namelist()}
            data = json.loads(files["document.json"])
            data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
                {"name": "Layout", "kind": "LAYOUT", "areas": areas, "layout": parts, "floating": []}]}
            files["document.json"] = json.dumps(data).encode()
            with zipfile.ZipFile(path, "w") as z:
                for name, text in files.items():
                    z.writestr(name, text)
            return path

        def drag_held(a, by, steps_=5):
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in range(1, steps_ + 1):
                mouse(a[0] + by[0] * t / steps_, a[1] + by[1] * t / steps_, ", None, True")
            return a[0] + by[0], a[1] + by[1]

        def let_go(at, how=""):
            if how == "Escape":
                key("Escape")
            elif how == "right":
                mouse(*at, ", 1, True")
                mouse(*at, ", 1, False")
            mouse(*at, ", 0, False")
            time.sleep(0.2)

        path = layout([{"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 200.0}, {"id": 2, "type": "TIMELINE"},
                       {"id": 3, "type": "LAYERS"}, {"id": 4, "type": "PROPERTIES"}],
                      {"split": "X", "ratio": .7, "parts": [
                          {"split": "Y", "ratio": .7, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]},
                          {"split": "Y", "ratio": .25, "parts": [{"areas": [3]}, {"areas": [4]}]}]})

        def scene(tab, bone=False):
            """Two layers with a box each, "Two" the active one, or two boxes on one; or a bone layer over one."""
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nX = L.active; X.name = 'One'\n"
               "X.add_primitive('BOX', [(-1, -.5), (-.2, .5)], fill=True)" % path)
            if bone:
                go("ops.layer.new_bone(); ops.armature.bone_add(head_x='0', head_y='0', tail_x='1', tail_y='0')")
            else:
                go("ops.layer.new(); Y = L.active; Y.name = 'Two'\n"
                   "Y.add_primitive('BOX', [(.2, -.5), (1, .5)], fill=True)\nfor l in L.all(): l.selected = l.name == 'Two'\n"
                   "ops.mesh.select_all()")
            go("ops.wm.tool_select(); wm.properties_tab(%r)" % tab, 0.4)

        def typed(at, text, twice=True):
            for _ in range(1 + twice):
                click(*at)
                time.sleep(0.1)
            key("A", ctrl=True)
            key("F13")  # (Ctrl is let go of with the next key.)
            type_in(text)

        layers = lambda: get("{l.name: [round(l.opacity, 3), round(l.shape_style(0)['line_width'] * 540, 1)] for l in L.all() "
                             "if l.type == 'VECTOR'}")
        OTHER, RULER = (1370, 113), (700, 668)

        # --- A layer's Opacity and Name, and a shape's Line Width, then the other layer's row clicked
        for tab, at, which, text in (("LAYER", (1450, 520), 0, ".4"), ("SHAPE", (1460, 572), 1, "33")):
            scene(tab)
            was, n = layers(), steps()
            typed(at, text)
            click(*OTHER)
            time.sleep(0.2)
            now = layers()
            assert now["One"] == was["One"] and now["Two"][which] == float(text), (tab, was, now)
            assert get("L.active.name") == "One" and len(steps()) > len(n), (get("L.active.name"), steps())
        scene("LAYER")
        typed((1450, 344), "Hat", False)
        click(*OTHER)
        assert get("[l.name for l in L.all()]") == ["Hat", "One"], get("[l.name for l in L.all()]")

        # --- A click in the field itself goes on typing there
        scene("LAYER")
        typed((1450, 520), ".4")
        click(1540, 520)
        type_in("2")
        assert layers()["Two"][0] == 1.0, layers()
        key("Return")
        assert layers()["Two"][0] == .42, layers()

        # --- A number typed, then dragged, and the drag given up with a right click over another field: it is as it was typed
        for end in ("right", "Escape", ""):
            scene("LAYER")
            typed((1450, 520), ".4")
            key("Return")
            n = steps()
            drag((1450, 520), (30, -176), end)
            now = layers()["Two"][0]
            assert (now == .4 and steps() == n) if end else now != .4, (end, now, steps())

        # --- A bone's Length, then another layer's row or the timeline's ruler clicked: it isn't lost
        for elsewhere in (OTHER, RULER):
            scene("BONE", True)
            typed((1460, 423), "2")
            click(*elsewhere)
            time.sleep(0.2)
            long = get("[b['length'] for l in L.all() if l.type == 'BONE' for b in l.bones]")
            assert abs(long[0] - 2) < 1e-4, (elsewhere, long)
        assert get("doc.frame_current") != 0, "it wasn't the ruler"
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window typed then clicked: no GL, skipped")
else:
    in_a_window()
print("window typed then clicked: ok")
