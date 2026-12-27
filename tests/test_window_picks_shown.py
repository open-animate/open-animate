"""What is picked in a window (a private copy) is what shows: the Knife and Select Linked go by a drawing where bones have
turned it, X in the timeline by what was picked last, and a new text stays empty while another is typed in.
Run: OpenAnimate --background --python tests/test_window_picks_shown.py
"""
import json
import math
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
    work = tempfile.mkdtemp(prefix="oanim_window_picks_shown_")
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

        view = {"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 150.0}

        # --- A bone has turned the drawing: the Knife and Select Linked (L) go by where it shows
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_bone(); R = L.active; R.name = 'Rig'\n"
           "ops.armature.bone_add(name='arm', head_x='0', head_y='-1', tail_x='1', tail_y='-1', parent='')\n"
           "ops.layer.new(); A = L.active; A.name = 'Two'; ops.layer.move_to_group(group=str(R.id))\n"
           "A.add_primitive('BOX', [(.2, -.5), (1, .5)], fill=True)\n"
           "A.add_primitive('BOX', [(-.9, -.3), (-.5, .1)], fill=True)\nops.layer.parent_bone_set(bone='arm')\n"
           "L.active = R; doc.frame_current = 8; R.bone_set('arm', angle=1.2); doc.frame_current = 0\n"
           "ops.armature.select_none(); L.active = A; ops.mesh.select_none()\nops.wm.tool_select()", 0.4)
        path = layout([view, {"id": 2, "type": "LAYERS"}, {"id": 3, "type": "TIMELINE"}],
                      {"split": "Y", "ratio": .6, "parts": [
                          {"split": "X", "ratio": .7, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]},
                          {"areas": [3]}]})
        shown = lambda: get("wm.points_shown(L['Two'])")
        on_screen = lambda x, y: (559 + 150 * x, 278 - 150 * y)
        for frame in (0, 8):
            for box in ((0, 1, 2, 3), (4, 5, 6, 7)):
                go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nL.active = L['Two']\ndoc.frame_current = %d\n"
                   "ops.wm.tool_select()\nops.mesh.select_none()" % (path, frame), 0.5)
                now = shown()
                mouse(*on_screen(sum(now[i][0] for i in box) / 4, sum(now[i][1] for i in box) / 4))
                mouse(*on_screen(sum(now[i][0] for i in box) / 4, sum(now[i][1] for i in box) / 4))
                key("L")
                picked = get("[i for i, p in enumerate(L['Two'].points) if p[2]]")
                assert picked == list(box), (frame, box, picked)
            go("doc.frame_current = %d\nops.mesh.select_none()\n%d and wm.set_edit_mode('EDIT_FRAME_0')"
               % (frame, frame), 0.4)
            now = shown()
            at = [now[0][k] + (now[3][k] - now[0][k]) * .3 for k in (0, 1)]
            key("K")
            assert get("wm.tool()") == "KNIFE", get("wm.tool()")
            click(*on_screen(*at))
            cut = shown()
            assert len(cut) == len(now) + 1 and math.dist(cut[-1][:2], at) < .02, (frame, at, len(now), cut)

        # --- X over the timeline deletes the keys picked, not a clip picked before on a layer out of sight or in it
        still = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media", "still.png")
        go("ops.wm.read_homefile(confirmed='1')\nA = L.active; A.name = 'One'\ndoc.auto_key = True\n"
           "A.add_primitive('BOX', [(-1, -.5), (.5, .5)], fill=True)\n"
           "for f, x in ((8, .3), (20, .6)): doc.frame_current = f; A.location_x = x\ndoc.frame_current = 0\n"
           "ops.media.add(filepath=%r); L.active.name = 'Clip'" % still, 0.4)
        pick = ("for l in L.all(): l.selected = l.name in %r\nL.active = L[%r]\n"
                "ops.media.clip_set(clip=str(L['Clip'].media_clips[0]['id']), select='1')")
        clips = lambda: get("len(L['Clip'].media_clips)")
        go(pick % (("Clip",), "Clip"), 0.2)
        go("for l in L.all(): l.selected = l.name == 'One'\nL.active = L['One']", 0.2)
        assert get("L['Clip'].media_clips[0]['selected']")
        assert not get("ops.media.clips_delete_selected.poll()"), "a clip out of sight"
        go(pick % (("One", "Clip"), "Clip"), 0.2)
        assert get("ops.media.clips_delete_selected.poll()")
        go("ops.anim.keys_select(layers=str(L['One'].id), frame_start='8')", 0.2)
        assert not get("ops.media.clips_delete_selected.poll()"), "a key picked after it"
        for picks in ("keys_select_all()", "keys_deselect_all()", "keys_select(frame_start='0', frame_end='0', extend='1')",
                      "keys_paste()"):
            go("ops.media.clip_set(clip=str(L['Clip'].media_clips[0]['id']), select='1'); "
               "ops.anim.keys_select(frame_start='0', frame_end='90', extend='1') if 'paste' in %r else None; "
               "ops.anim.keys_copy(); "
               "ops.media.clip_set(clip=str(L['Clip'].media_clips[0]['id']), select='1')" % picks)
            assert get("ops.media.clips_delete_selected.poll()"), picks
            assert get("ops.anim.%s == {'FINISHED'}" % picks), picks
            assert not get("ops.media.clips_delete_selected.poll()"), ("keys picked after it by", picks)
        go("ops.anim.keys_select(frame_start='0', frame_end='0')")
        go("wm.event_simulate('X', area='Timeline')", 0.2)
        assert clips() == 1, "the clip went"

        # --- New while a text is typed in: an empty one, and the typing stays where it was
        go("ops.wm.read_homefile(confirmed='1')", 0.3)
        path = layout([view, {"id": 2, "type": "LAYERS"}, {"id": 3, "type": "TEXT_EDITOR"}],
                      {"split": "X", "ratio": .4, "parts": [
                          {"split": "Y", "ratio": .6, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]},
                          {"areas": [3]}]})
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nops.text.new()" % path, 0.6)
        click(1000, 400)
        go("wm.text_simulate('first = 1')", 0.3)
        texts = lambda: get("[t.body for t in oanim.data.texts]")
        assert texts() == ["first = 1"], texts()
        go("ops.text.new()", 0.4)
        assert texts() == ["first = 1", ""], texts()
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window picks shown: no GL, skipped")
else:
    in_a_window()
print("window picks shown: ok")
