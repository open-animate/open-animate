"""Several masking areas picked, and what is done to them (in a window, a private copy): Grow dragged and given up with Esc or a
right click leaves each its own; a mask turned into Clip to Layers shows no areas picked, so the keys over a row of its list
work on that row alone, and none of them puts a layer in it twice or a group.
Run with:  OpenAnimate --background --python tests/test_mask_rows_picked.py
"""

import _oanim


SCENE = """ops.wm.read_homefile(confirmed='1')
for i, name in enumerate(('A', 'B', 'E', 'C')):
    if i:
        ops.layer.new()
    L.active.name = name
    x = -1.5 + .7 * i
    L.active.add_curve([(x, -.3), (x + .6, -.3), (x + .6, .3), (x, .3)], closed=True, fill=True)
C = str(L['C'].id)
for i, name in enumerate(('A', 'B', 'E')):
    ops.mask.add(layer=C, sources=str(L[name].id), kind='SHAPE', **({'mode': 'ADD'} if i == 0 else {'card': '0', 'verb': 'ADD'}))
ops.mask.set(layer=C, index='0', step='0', grow='2')
ops.mask.set(layer=C, index='0', step='1', grow='5')
for l in L.all():
    l.selected = l.name == 'C'
L.active = L['C']
wm.properties_tab('MASKING')
"""


def in_a_window():
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_mask_rows_")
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

        def go(code, wait=0.06):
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
            time.sleep(0.1)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.15)

        def steps():
            return get("wm.undo_history()[1]")

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        saved = os.path.join(work, "rows.oanim")
        go(SCENE + "ops.wm.save_as_mainfile(filepath=%r)" % saved, 0.8)
        def rows():
            return get("_oanim.mask_area_rows()")

        def areas():
            return get("[(s['layers'], s['grow']) for s in L['C'].masks[0]['steps']]")

        def pick_two():
            """A and B picked in the list of the mask's areas, Grow in view under it."""
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nwm.properties_tab('MASKING')" % saved, 0.8)
            for _ in range(4):
                go("wm.mouse_simulate(1470, 640, wheel=3)", 0.05)
            click(1434, 555)
            for more in ("", ", 0, True", ", 0, False"):
                go("wm.mouse_simulate(1434, 534%s, ctrl=True)" % more, 0.05)
            key("F13")  # (Ctrl let go of.)
            assert len(rows()) == 2, ("two areas picked", rows())

        wrong = []
        # --- Grow dragged with areas grown by 2 and by 5 picked: given up, each keeps its own; let go of, one step for both
        for end in ("Escape", "right", "let go"):
            pick_two()
            for _ in range(4):
                go("wm.mouse_simulate(1470, 640, wheel=-3)", 0.05)
            was, at_first = areas(), steps()
            assert [grow for _, grow in was] == [2, 5, 0], was
            mouse(1512, 640)
            mouse(1512, 640)
            mouse(1512, 640, ", 0, True")
            for by in (6, 12, 20):
                mouse(1512 + by, 640, ", None, True")
            assert areas() != was, ("the drag grows them", end)
            if end == "Escape":
                key("Escape")
            elif end == "right":
                mouse(1532, 640, ", 1, True")
                mouse(1532, 640, ", 1, False")
            mouse(1532, 640, ", 0, False")
            time.sleep(0.2)
            now = areas()
            if end != "let go" and (now != was or steps() != at_first):
                wrong.append((end, was, now, steps() - at_first))
            elif end == "let go" and (now[0][1] != now[1][1] or now[0][1] == 2 or now[2] != was[2] or
                                      steps() != at_first + 1):
                wrong.append((end, was, now, steps() - at_first))
        # --- The mask made a Clip to Layers with the two still picked: a key over a row of its list is for that row
        for name, held, left in (("Delete", (), ["B", "E"]), ("G", ("ctrl",), ["A", "B", "E"]),
                                 ("D", ("shift",), ["A", "B", "E"])):
            pick_two()
            go("ops.mask.set(layer=str(L['C'].id), index='0', follow_order='1')", 0.4)
            assert get("L['C'].masks[0]['follow_order']"), "a clip now"
            mouse(1434, 534)
            mouse(1435, 534)
            key(name, **{k: True for k in held})
            time.sleep(0.2)
            got = sorted(n for s in get("[s['layers'] for s in L['C'].masks[0]['steps']]") for n in s)
            if got != left or get("len(L['C'].masks)") != 1:
                wrong.append((name, got))
        assert not wrong, "\n".join(map(str, wrong))
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("mask rows: no GL, skipped")
else:
    in_a_window()
print("mask rows: ok")
