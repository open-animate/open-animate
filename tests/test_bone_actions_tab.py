"""Properties' Bone Actions tab, between Bone and Bone Constraints: the active bone's Actions, Fix Actions and (a 2 Axis
Controller's) Spots, out of the Bone tab. Its cards start open, and Affected By's fix rows go to it.

Run with:  OpenAnimate --background --python tests/test_bone_actions_tab.py
"""
import os

import _oanim
import oanim

wm, ops, doc = oanim.wm, oanim.ops, oanim.data.document
ops.wm.read_homefile(confirmed="1")

# --- A bone layer's, after Bone, in the bones' colour; no other layer's, and not while the tab is a drawing's
assert "Bone Actions" not in wm.properties_tabs(), wm.properties_tabs()
ops.layer.new_bone()
rig = oanim.data.layers.active
ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0")
tabs = wm.properties_tabs()
assert tabs[tabs.index("Bone"):] == ["Bone", "Bone Actions", "Bone Constraints"], tabs
colors = dict(_oanim.properties_tab_colors())
assert colors["Bone Actions"] == colors["Bone"] != colors["Layer"], colors
ops.layer.new()
assert "Bone Actions" not in wm.properties_tabs(), wm.properties_tabs()
assert os.path.exists(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scripts", "icons", "tab_bone_actions.svg"))

# --- By name from Python, a tab of its own
wm.properties_tab("BONE")
bone_tab = _oanim.properties_flash()[0]
wm.properties_tab("BONE_ACTIONS")
actions_tab = _oanim.properties_flash()[0]
wm.properties_tab("GRADIENT")
assert len({bone_tab, actions_tab, _oanim.properties_flash()[0]}) == 3, (bone_tab, actions_tab)

# --- Its cards: open, as they are all it has; the Armature tab's Actions stays folded
for title in ("Actions", "Fix Actions", "Spots"):
    assert wm.properties_panel_open("Bone Actions", title), title
    assert title not in wm.properties_panel_order("Bone"), title
assert not wm.properties_panel_open("Armature", "Actions")
assert wm.properties_panel_order("Bone Actions") == ["Actions", "Fix Actions", "Spots"]

# --- A fix's row in Affected By goes to it, an action bone's to the Bone tab
oanim.data.layers.active = rig
ops.armature.bone_add(name="hand", head_x="1", head_y="1", tail_x="2", tail_y="1")
rig.select_bone("arm")
assert ops.armature.bone_convert(type="CONTROLLER_2D") == {'FINISHED'}
rig.select_bone("arm")
assert ops.armature.controller_action_new(side="UP") == {'FINISHED'}
ops.anim.action_set(name="")
rig.select_bone("arm")
assert ops.armature.bone_fix_new() == {'FINISHED'}
doc.frame_current = 30
rig.bone_set("arm", knob=(20.0, 20.0))
rig.bone_set("hand", angle=1.0)
ops.anim.keyframe_insert()
ops.anim.action_set(name="")
doc.frame_current = 30
rig.bone_set("arm", knob=(20.0, 20.0))
ops.anim.keyframe_insert()
path = 'bones["hand"].angle'
rows = wm.field_affected_by(rig.id, path)
at = [i for i, row in enumerate(rows) if row["kind"] == "FIX"]
assert at, rows
wm.field_affected_go(rig.id, path, at[0])
assert _oanim.properties_flash()[0] == actions_tab, _oanim.properties_flash()

print("bone actions tab: ok")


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
    work = tempfile.mkdtemp(prefix="oanim_boneactions_")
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

        def go(code, wait=0.0):
            out = oa_remote.run(session, "import oanim, _oanim, json\nops, doc, layers = oanim.ops, "
                                         "oanim.data.document, oanim.data.layers\n" + code)
            time.sleep(wait)
            return out

        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 0.5)
        go("ops.layer.new_bone()\n"
           "ops.armature.bone_add(name='arm', head_x='3', head_y='3', tail_x='3.5', tail_y='3')\n"
           "layers.active.select_bone('arm')\n"
           "assert ops.armature.bone_convert(type='CONTROLLER_2D') == {'FINISHED'}\nlayers.active.select_bone('arm')\n"
           "assert ops.armature.bone_fix_new() == {'FINISHED'}\nops.anim.action_set(name='')\n"
           "layers.active.select_bone('arm')\n"
           # (Open there too, were it still in the Bone tab.)
           "oanim.wm.properties_panel_click('Bone', 'Fix Actions', True)")
        fix = json.loads(go("print(json.dumps(layers.active.bone_fixes[0]['name']))"))
        for tab, shown in (("BONE", False), ("CONSTRAINTS", False), ("BONE_ACTIONS", True)):
            go("oanim.wm.properties_tab(%r)" % tab, 0.6)
            names = [n[0] for n in json.loads(go("print(json.dumps(_oanim.properties_names_drawn()))"))]
            assert (fix in names) == shown, (tab, names)
        if os.environ.get("OANIM_KEEP_SHOT"):
            import base64
            for name, code in (("bone", "oanim.wm.properties_tab('BONE')"),
                               ("actions", "oanim.wm.properties_tab('BONE_ACTIONS')"),
                               ("none", "ops.armature.select_none()")):
                try:
                    go(code, 0.7)
                except Exception as e:
                    print(name, e)
                shot = oa_remote.call(session, "screenshot", max_size=8000)["result"]
                with open(os.path.join(os.environ["OANIM_KEEP_SHOT"], name + ".png"), "wb") as f:
                    f.write(base64.b64decode(shot["png"]))
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("bone actions tab: no GL, its window part skipped")
else:
    in_a_window()
    print("bone actions tab in a window: ok")
