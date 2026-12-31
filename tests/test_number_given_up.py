"""Numbers in Properties that an operator sets as they are let go of (in a window, a private copy): dragged between two keys and
given up with Esc or a right click, nothing is keyed and nothing is there to undo; let go of, one step and one key. A Joint
Patch's Length and Side, a sub shape's Smoothing, a mask's Reach and Grow, a Boolean modifier's Smoothing, a point's weight
and a raster layer's Resolution. Side typed near the middle is what was typed: only a drag holds there.
Run with:  OpenAnimate --background --python tests/test_number_given_up.py
"""

import _oanim


SCENE = """ops.wm.read_homefile(confirmed='1')
doc.auto_key = True
A = L.active
A.name = 'A'
A.add_curve([(-1, -.3), (.2, -.3), (.2, .3), (-1, .3)], closed=True, fill=True)
A.add_curve([(-.7, -.6), (-.2, -.6), (-.2, .1), (-.7, .1)], closed=True, fill=True)
ops.mesh.shape_parent_set(shape=str(A.shape_ids[1]), parent=str(A.shape_ids[0]))
ops.layer.new()
B = L.active
B.name = 'B'
B.add_curve([(-.2, -.3), (1, -.3), (1, .3), (-.2, .3)], closed=True, fill=True)
ops.layer.new()
C = L.active
C.name = 'C'
C.add_curve([(-1.5, .7), (-.9, .7), (-.9, 1.2), (-1.5, 1.2)], closed=True, fill=True)
ops.object.modifier_add(type='BOOLEAN', targets='B')
ops.mask.joint_add(layers='%d|%d' % (A.id, B.id), crease='ALWAYS')
patch = str(oanim.data.joint_patches[0]['id'])
ops.mask.add(layer=str(C.id), sources=str(A.id), mode='ADD', end_lines='1')
ops.mask.set(layer=str(C.id), index='0', ends='BRUSH')
ops.mask.set(layer=str(C.id), index='0', step='0', grow='1.2345678')
ops.layer.new_bone()
L.active.name = 'R'
ops.armature.bone_add(name='arm', head_x='-.3', head_y='0', tail_x='.5', tail_y='.1')
ops.layer.new()
W = L.active
W.name = 'W'
W.add_curve([(0, 0), (.3, .2), (.6, 0)])
if W.parent is None:
    ops.layer.move_to_group(group=str(L['R'].id))
L.active = L['W']
ops.mesh.select_all()
L['R'].select_bone('arm')
ops.weight.automatic()
ops.weight.point_set(layer=str(L['W'].id), point='1', bone=str(L['R'].bones[0]['id']),
                     weight='.41666667')
ops.layer.new_raster()
L.active.name = 'P'
ops.raster.resolution_set(layer=str(L.active.id), percent='77.6')


def key(layer, path, change, low, high):
    doc.frame_current = 0
    L.active = layer
    change(str(low))
    ops.anim.keyframe_toggle(layer=str(layer.id), paths=path)
    doc.frame_current = 24
    change(str(high))


A, C = L['A'], L['C']
key(A, 'joint_patches[%s].length' % patch, lambda v: ops.mask.joint_set(patch=patch, length=v), .22, .8)
key(A, 'joint_patches[%s].side' % patch, lambda v: ops.mask.joint_set(patch=patch, side=v), .3, .7)
key(A, 'shapes[1].smoothing', lambda v: ops.mesh.shape_smoothing_set(shape=str(A.shape_ids[1]), value=v), .1, .35)
key(C, 'masks[0].reach', lambda v: ops.mask.set(layer=str(C.id), index='0', reach=v), .3, .7)
key(C, 'modifiers[0].targets[0].smoothing',
    lambda v: ops.object.modifier_boolean_set(index='0', target='B', smoothing=v), .1, .35)
doc.frame_current = 0
ops.mesh.select_none()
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
    work = tempfile.mkdtemp(prefix="oanim_number_given_up_")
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

        def scrolled():
            for _ in range(10):
                go("wm.mouse_simulate(1512, 560, wheel=-3)", .05)

        # --- A drawing with a sub shape and a Joint Patch, a masked one with a Boolean modifier, a weighted line and a raster
        # layer. Those that can be keyed are, on 0 and 24, so on frame 7 each is a number that six digits don't say.
        saved = os.path.join(work, "numbers.oanim")
        go(SCENE + "ops.wm.save_as_mainfile(filepath=%r)" % saved, 0.8)
        patch = "joint_patches[%d]." % get("oanim.data.joint_patches[0]['id']")

        # Its name, the layer, the tab, the points picked, the clicks and scrolls to its row, the field, its keys, its value.
        PATCH = "oanim.data.joint_patches[0][%r]"
        ROWS = (
            ("Length", "A", "MASKING", [], (), (1512, 567), patch + "length", PATCH % "length"),
            ("Side", "A", "MASKING", [], (), (1512, 591), patch + "side", PATCH % "side"),
            ("Smoothing", "A", "SHAPE", range(8), (), (1512, 559), "shapes[1].smoothing",
             "L['A'].shape_style(1)['smoothing']"),
            ("Reach", "C", "MASKING", [], ((1400, 466),), (1512, 537), "masks[0].reach", "L['C'].masks[0]['reach']"),
            ("Grow", "C", "MASKING", [], ((1400, 466), None), (1512, 640), "", "L['C'].masks[0]['steps'][0]['grow']"),
            ("Boolean Smoothing", "C", "MODIFIERS", [], (), (1512, 625), "modifiers[0].targets[0].smoothing",
             "L['C'].modifiers[0]['target_settings'][0]['smoothing']"),
            ("Point Weight", "W", "POINTS", [1], (None, (1392, 654), None), (1512, 641), "", "L['W'].weights[1]"),
            ("Resolution", "P", "LAYER", [], (None, (1391, 596), None), (1488, 535), "", "L['P'].raster_info"),
        )

        def shown(row, frame=7):
            _, layer, tab, points, ways, *_ = row
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nops.wm.tool_select()\nL.active = L[%r]\n"
               "for l in L.all(): l.selected = l.name == %r\ndoc.frame_current = %d\nops.mesh.select_none()\n"
               "if %r: L.active.select_points(%r)\nwm.properties_tab(%r)"
               % (saved, layer, layer, frame, list(points), list(points), tab), 0.4)
            for way in ways:
                click(*way) if way else scrolled()
                time.sleep(0.15)

        def state(row):
            _, layer, *_, path, value = row
            return (get("[k['frame'] for k in L[%r].keyframes(%r)]" % (layer, path)) if path else None, get(value), steps())

        wrong = []
        for row in ROWS:
            name, a = row[0], row[5]
            for end in ("Escape", "right", "let go"):
                shown(row)
                keys, was, at_first = state(row)
                mouse(*a)
                mouse(*a)
                mouse(*a, ", 0, True")
                for by in (6, 12, 20):
                    mouse(a[0] + by, a[1], ", None, True")
                held = get(row[7])
                # (A raster layer is made finer only as its number is let go of.)
                assert held != was or name == "Resolution", ("the drag changes it", name, held)
                if end == "Escape":
                    key("Escape")
                elif end == "right":
                    mouse(a[0] + 20, a[1], ", 1, True")
                    mouse(a[0] + 20, a[1], ", 1, False")
                mouse(a[0] + 20, a[1], ", 0, False")
                time.sleep(0.2)
                now = state(row)
                want = (keys, was, at_first) if end != "let go" else ([0, 7, 24] if row[6] else None, now[1], at_first + 1)
                if now != want or (end == "let go" and now[1] == was):
                    wrong.append((name, end, (keys, was, at_first), now))
        # --- Dragged there and back, and let go of: nothing either
        for row in ROWS[2:6]:
            shown(row)
            was, (x, y) = state(row), row[5]
            mouse(x, y)
            mouse(x, y, ", 0, True")
            for by in (6, 20, 6):
                mouse(x + by, y, ", None, True")
            mouse(x + 6, y, ", 0, False")
            time.sleep(0.2)
            if state(row) != was:
                wrong.append((row[0], "there and back", was, state(row)))
        # --- Side near the middle: typed as it is, dragged held at .5, and given up where it was
        row = ROWS[1]
        for text in (".49", ".51", ".515", ".53"):
            shown(row)
            click(*row[5])
            key("A", ctrl=True)
            key("F13")  # (Ctrl let go of.)
            go("wm.text_simulate(%r)" % text, 0.12)
            key("Return")
            if abs(get(row[7]) - float(text)) > 1e-6:
                wrong.append(("Side typed", text, get(row[7])))
        go("ops.mask.joint_set(patch=str(oanim.data.joint_patches[0]['id']), side='.49')", 0.2)
        was, seen = state(row), set()
        mouse(*row[5])
        mouse(*row[5], ", 0, True")
        for by in (6, 7, 8, 9, 10, 11, 12):
            mouse(row[5][0] + by, row[5][1], ", None, True")
            seen.add(round(get(row[7]), 3))
        key("Escape")
        mouse(row[5][0] + 12, row[5][1], ", 0, False")
        time.sleep(0.2)
        if .5 not in seen or seen & {.495, .505, .51, .515} or state(row) != was:
            wrong.append(("Side dragged", seen, was, state(row)))
        assert not wrong, "\n".join(map(str, wrong))
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("numbers given up: no GL, skipped")
else:
    in_a_window()
print("numbers given up: ok")
