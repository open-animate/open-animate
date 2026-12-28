"""Layers' menus where a click picks (in a window, a private copy): a row right-clicked in the Draw Order View acts on what
is lit and named there, not on layers picked before; and a linked switch's Aliases field shows the names as they are now. The arrow keys
over the Asset Shelf go through its tiles and leave the playhead.

Run with:  OpenAnimate --background --python tests/test_window_layer_menus.py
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
    work = tempfile.mkdtemp(prefix="oanim_layer_menus_")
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

        def shown(path):
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.5)

        def menu():
            return get("_oanim.menu_open()")

        # --- A row of the Draw Order View: its menu for what is picked there
        go("ops.wm.read_homefile(confirmed='1')\nL.active.name = 'a'\n"
           "for n in 'bcd':\n  ops.layer.new()\n  L.active.name = n\n"
           "for l in L.all():\n  l.add_curve([(0, 0), (1, 0), (1, 1)], closed=True, fill=True)")
        halves = {"split": "X", "ratio": 0.5, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]}
        rows = layout([{"id": 1, "type": "LAYERS", "draw_order_view": True}, {"id": 2, "type": "ASSET_SHELF"}], halves)

        def row(name):
            return 300, 68 + 20.7 * "dcba".index(name)

        def picked():
            return get("[''.join(sorted(l.name for l in L.all() if l.selected or l == L.active)), L.active.name]")

        def pick(names):
            go("for l in L.all(): l.selected = l.name in %r\nL.active = [l for l in L.all() if l.name == %r][0]" % (names, names[-1]))

        def send_to_back(name):
            click(*row(name), 1)
            time.sleep(0.25)
            at = menu()
            assert at, "no menu"
            click(at[0] + 60, at[1] + 105)
            time.sleep(0.2)
            return "".join(get("_oanim.draw_order()"))

        for first in ("", "click"):
            shown(rows)
            pick("bd")
            if first:
                click(*row("c"))
                assert picked() == ["c", "c"], picked()
            got = send_to_back("c")
            assert got == "cabd" and picked() == ["c", "c"], (first, got, picked())
        # On one of those picked, all of them.
        shown(rows)
        pick("bd")
        got = send_to_back("b")
        assert got == "bdac" and picked()[0] == "bd", (got, picked())

        # --- A linked switch's Aliases: read again each time the field opens
        go("ops.wm.read_homefile(confirmed='1')\nL.active.name = 'a'\nops.layer.new()\nL.active.name = 'b'\n"
           "for l in L.all():\n  l.selected = True\nops.layer.wrap_in_switch()\nL.active.name = 'Mouth'\n"
           "ops.layer.duplicate()\nfor l in L.all(): l.selected = l.type == 'SWITCH'\nops.layer.switch_link()")
        shelf = layout([{"id": 1, "type": "LAYERS"}, {"id": 2, "type": "ASSET_SHELF"}], halves)
        shown(shelf)
        tile = get("[l.id for l in L.active.children][0]")
        assert get("L.active.type") == "SWITCH"

        def aliases():
            return get("[l.switch_aliases for l in L.all() if l.id == %d][0]" % tile)

        def field():
            """The field open, the pointer on it."""
            click(853, 125, 1)
            time.sleep(0.25)
            at = menu()
            for x, y in ((at[0] + 60, at[1] + 110), (at[0] + 60, at[1] + 166)):
                mouse(x, y)
                time.sleep(0.4)
            sub = menu()
            assert sub != at, "Linked Switch didn't open"
            for x, y in ((sub[0] + 20, sub[1] + 16), (sub[0] + 60, sub[1] + 16)):
                mouse(x, y)
                time.sleep(0.4)
            box = menu()
            assert box != sub, "Aliases didn't open"
            return box

        go("ops.layer.switch_aliases_set(layer='%d', aliases='O, Oh')" % tile)
        field()
        for _ in range(4):
            if menu():
                key("Escape")
        go("ops.layer.switch_aliases_set(layer='%d', aliases='Ah')" % tile)
        box = field()
        click(box[0] + 60, box[1] + 38)
        key("Return")
        time.sleep(0.2)
        assert aliases() == ["Ah"], aliases()

        # --- The arrows over the Asset Shelf go through its tiles, and Enter keys the frame shown
        go("ops.wm.read_homefile(confirmed='1')\nL.active.name = 'd0'\n"
           "for k in range(1, 6):\n  ops.layer.new()\n  L.active.name = 'd%d' % k\n"
           "for l in L.all():\n  l.selected = True\n  l.add_curve([(0, 0), (1, 0), (1, 1)], closed=True, fill=True)\n"
           "ops.layer.wrap_in_switch()\nL.active.name = 'S'\n"
           "for f, name in ((0, 'd0'), (10, 'd1'), (20, 'd2')):\n"
           "  doc.frame_current = f\n  ops.layer.switch_set(layer='S', child=name)\ndoc.frame_current = 14")
        shown(layout([{"id": 1, "type": "LAYERS"}, {"id": 2, "type": "ASSET_SHELF"}], halves))
        go("doc.frame_current = 14")
        for keys in (("Right", "Right"), ("Down",)):
            mouse(400, 400)
            mouse(853, 125)
            for k in keys:
                key(k)
                time.sleep(0.1)
            assert get("doc.frame_current") == 14, ("the playhead went along", keys, get("doc.frame_current"))
        assert get("L.active.switch_active") == "d1", get("L.active.switch_active")
        key("Return")
        time.sleep(0.2)
        assert get("doc.frame_current") == 14 and get("L.active.switch_active") != "d1", get("L.active.switch_active")
        mouse(400, 400)
        key("Right")
        time.sleep(0.1)
        assert get("doc.frame_current") == 15, "off the shelf they step the playhead"

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window layer menus: no GL, skipped")
else:
    in_a_window()
print("window layer menus: ok")
