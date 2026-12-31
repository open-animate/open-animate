"""A workspace gets another name: screen.workspace_rename, and in a window its tab double-clicked (or Rename in its menu),
Enter or a click elsewhere keeping what was typed and Escape not. Its areas stay as they lie, and the name is saved.
And another place: screen.workspace_move, and in a window its tab dragged past the others.

Run with:  OpenAnimate --background --python tests/test_workspace_rename.py
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

import _oanim
import oanim

wm = oanim.wm
ops = oanim.ops
DONE, NOT = {'FINISHED'}, {'CANCELLED'}
folder = tempfile.mkdtemp(prefix="oanim_workspace_names_")
plain, mine = os.path.join(folder, "plain.oanim"), os.path.join(folder, "mine.oanim")


def names():
    return [w["name"] for w in wm.workspaces()["list"]]


# --- By operator -------------------------------------------------------------------------------------------------------
def by_operator():
    assert not ops.screen.workspace_rename.poll(), "no workspaces to name"
    assert ops.wm.save_as_mainfile(filepath=plain) == DONE
    with zipfile.ZipFile(plain) as z:
        data = json.loads(z.read("document.json"))
    areas = [{"id": 1, "type": "VIEWPORT"}]
    data["document"]["workspaces"] = {"active": 1, "list": [
        {"name": "Layout", "kind": "LAYOUT", "areas": areas},
        {"name": "Animation", "kind": "ANIMATION", "areas": [{"id": 2, "type": "VIEWPORT"}]},
        {"name": "Drawing.001", "kind": "LAYOUT", "areas": [{"id": 3, "type": "VIEWPORT"}]}]}
    with zipfile.ZipFile(mine, "w") as z:
        z.writestr("document.json", json.dumps(data))
    assert ops.wm.open_mainfile(filepath=mine, confirmed="1") == DONE and not oanim.data.is_dirty
    rename = ops.screen.workspace_rename
    steps = len(wm.undo_history()[0])
    assert rename(name="  Walk\ncycle ") == DONE and names() == ["Layout", "Walk cycle", "Drawing.001"], names()
    assert oanim.data.is_dirty and len(wm.undo_history()[0]) == steps, "an unsaved change, with nothing to undo"
    assert rename(index=0, name="Walk cycle") == DONE and names()[0] == "Walk cycle.001", "a name taken gets a number"
    assert rename(index=0, name="Drawing.001") == DONE and names()[0] == "Drawing.002", "one with a number, the next"
    for args in ({"name": "  "}, {}, {"name": "Walk cycle"}, {"index": 3, "name": "A"}, {"index": -1, "name": "A"},
                 {"index": "x", "name": "A"}):
        assert rename(**args) == NOT and names() == ["Drawing.002", "Walk cycle", "Drawing.001"], (args, names())
    # Moved: the one shown stays the one shown, wherever it or the others go.
    move = ops.screen.workspace_move
    assert ops.wm.save_mainfile() == DONE and not oanim.data.is_dirty and wm.workspaces()["active"] == 1
    assert move(index=2, to=0) == DONE and names() == ["Drawing.001", "Drawing.002", "Walk cycle"], names()
    assert wm.workspaces()["active"] == 2 and oanim.data.is_dirty and len(wm.undo_history()[0]) == steps
    assert move(index=0, to=1) == DONE and names() == ["Drawing.002", "Drawing.001", "Walk cycle"], names()
    assert wm.workspaces()["active"] == 2, "the two moved are both before it"
    assert move(to=0) == DONE and names() == ["Walk cycle", "Drawing.002", "Drawing.001"], "the one shown"
    assert wm.workspaces()["active"] == 0
    assert move(index=0, to=1) == DONE and wm.workspaces()["active"] == 1 and names()[1] == "Walk cycle"
    for args in ({}, {"to": 1}, {"index": 0, "to": 0}, {"index": 0, "to": 3}, {"index": 0, "to": -1}, {"index": 3, "to": 0},
                 {"index": 0, "to": "x"}):
        assert move(**args) == NOT and names() == ["Drawing.002", "Walk cycle", "Drawing.001"], (args, names())
    assert ops.wm.save_mainfile() == DONE and ops.wm.read_homefile(confirmed="1") == DONE
    assert ops.wm.open_mainfile(filepath=mine, confirmed="1") == DONE
    assert names() == ["Drawing.002", "Walk cycle", "Drawing.001"], names()
    assert [w["kind"] for w in wm.workspaces()["list"]] == ["LAYOUT", "ANIMATION", "LAYOUT"], "what it is for stays"
    ops.wm.read_homefile(confirmed="1")
    shutil.rmtree(folder, ignore_errors=True)


if not ops.screen.workspace_rename.poll():
    by_operator()  # (Run in a window, there are workspaces from the start: only the tabs are tried.)


# --- On its tab --------------------------------------------------------------------------------------------------------
def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_workspace_rename_")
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
            out = oa_remote.run(session, "import json, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expr):
            return json.loads(go("print(json.dumps(%s))" % expr, 0).splitlines()[-1])

        def listed():
            return [w["name"] for w in get("wm.workspaces()")["list"]]

        def typing():
            return get("_oanim.workspace_tabs()[1]")

        def shown():
            return get("wm.workspaces()['active']")

        def middle(i):
            x0, y0, x1, y1 = get("_oanim.workspace_tabs()[0][%d]" % i)
            return (x0 + x1) / 2, (y0 + y1) / 2

        def click(x, y, times=1, button=0):
            go("\n".join(["wm.mouse_simulate(%f, %f)" % (x, y)] +
                         ["wm.mouse_simulate(%f, %f, %d, %s)" % (x, y, button, down)
                          for _ in range(times) for down in (True, False)]), 0.5)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.3)

        def key(name):
            go("wm.key_press_simulate(%r)" % name, 0.3)

        def lie(i):
            """How a workspace's areas lie, sizes rounded."""
            return json.dumps(json.loads(json.dumps(get("wm.workspaces()")["list"][i]["layout"]),
                                         parse_float=lambda v: round(float(v), 2)))

        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 0.5)
        go("ops.wm.read_homefile(confirmed='1')", 0.8)
        assert listed() == ["Basic", "Animation", "Scripting"], ("the first workspaces", listed())
        assert not get("oanim.data.is_dirty")
        before = lie(0)

        # One click only goes there; a double-click on the one shown types a new name, all of the old one picked.
        click(*middle(0))
        assert typing() == -1 and shown() == 0
        click(*middle(0), times=2)
        assert typing() == 0, "double-clicked: its name is typed"
        type_in("Rough")
        assert listed()[0] == "Basic", "not until it is done"
        key("Return")
        assert typing() == -1 and listed() == ["Rough", "Animation", "Scripting"], listed()
        assert get("oanim.data.is_dirty") and lie(0) == before, ("the areas stay as they lie", before, lie(0))

        # Escape leaves the name; a click elsewhere keeps what was typed; nothing typed leaves the name.
        click(*middle(0), times=2)
        type_in("No")
        key("Escape")
        assert typing() == -1 and listed()[0] == "Rough", listed()
        click(*middle(0), times=2)
        type_in("Clean up")
        click(700, 400)
        assert typing() == -1 and listed()[0] == "Clean up", listed()
        click(*middle(0), times=2)
        key("Backspace")
        key("Return")
        assert typing() == -1 and listed()[0] == "Clean up", listed()

        # One not shown yet: gone to and typed at once, though its areas are only then laid out.
        click(*middle(2), times=2)
        assert shown() == 2 and typing() == 2, (shown(), typing())
        type_in("Clean up")
        key("Return")
        assert listed() == ["Clean up", "Animation", "Clean up.001"], listed()

        # Rename in the tab's menu: the first item, on a tab that isn't the one shown.
        click(*middle(1), button=1)
        x0, y0, x1, y1 = get("_oanim.menu_open()")
        click((x0 + x1) / 2, y0 + 39)
        assert typing() == 1 and shown() == 2, (typing(), shown())
        type_in("Lip sync")
        key("Return")
        assert listed() == ["Clean up", "Lip sync", "Clean up.001"], listed()

        # A script's; a copy of one renamed has its own areas; a file opened while a name is typed lets go of it.
        go("ops.screen.workspace_rename(index=2, name='Notes')", 0.4)
        assert listed()[2] == "Notes", listed()
        click(*middle(0))
        click(*middle(0), button=1)
        x0, y0, x1, y1 = get("_oanim.menu_open()")
        click((x0 + x1) / 2, y0 + 56)
        assert listed() == ["Clean up", "Clean up.001", "Lip sync", "Notes"] and shown() == 1, (listed(), shown())
        assert get("[len(w['areas']) for w in wm.workspaces()['list'][:2]]") == [5, 5] and \
            re.sub(r"\[\d+\]", "", lie(1)) == re.sub(r"\[\d+\]", "", lie(0)) and lie(1) != lie(0), (lie(0), lie(1))
        # The copy is a workspace of its own: the name typed on the one copied is typed on that alone.
        click(*middle(0), times=2)
        assert typing() == 0 and shown() == 0, (typing(), shown())
        key("Escape")
        click(*middle(1))
        assert typing() == -1 and shown() == 1, (typing(), shown())
        path = os.path.join(work, "names.oanim")
        go("ops.wm.save_as_mainfile(filepath=%r)" % path, 0.4)
        click(*middle(1), times=2)
        go("ops.wm.read_homefile(confirmed='1')", 0.8)
        assert typing() == -1 and listed() == ["Basic", "Animation", "Scripting"], (typing(), listed())
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.8)
        assert listed() == ["Clean up", "Clean up.001", "Lip sync", "Notes"], listed()
        assert not get("oanim.data.is_dirty"), "opened, nothing changed"

        # --- Dragged ---------------------------------------------------------------------------------------------------
        go("ops.wm.read_homefile(confirmed='1')", 0.8)
        go("ops.wm.tool_draw(mode='FREEHAND')", 0.3)
        lies = [lie(0)]
        assert not get("oanim.data.is_dirty")

        def order():
            """The tabs as they show, left to right."""
            tabs = get("_oanim.workspace_tabs()[0]")
            return [n for x, n in sorted(zip([t[0] for t in tabs], listed()))]

        def drag(i, to_x, end=True, steps=6):
            x, y = middle(i)
            go("wm.mouse_simulate(%f, %f)\nwm.mouse_simulate(%f, %f, 0, True)" % (x, y, x, y), 0.15)
            for k in range(1, steps + 1):
                go("wm.mouse_simulate(%f, %f)" % (x + (to_x - x) * k / steps, y), 0.06)
            time.sleep(0.2)
            if end:
                go("wm.mouse_simulate(%f, %f, 0, False)" % (to_x, y), 0.4)

        # The first past the second: it stays the one shown, with its areas and the tool in hand.
        drag(0, middle(1)[0] + 10)
        assert listed() == ["Animation", "Basic", "Scripting"] and order() == listed(), (listed(), order())
        assert shown() == 1 and get("wm.tool()") == "DRAW", (shown(), get("wm.tool()"))
        assert get("oanim.data.is_dirty") and lie(1) == lies[0], (lies, lie(1))
        # One not shown, to the far left in one go: moved, not gone to.
        drag(2, 5, steps=1)
        assert listed() == ["Scripting", "Animation", "Basic"] and shown() == 2, (listed(), shown())
        # Past the end: the last place, never beyond the + button.
        drag(0, 1200)
        assert listed() == ["Animation", "Basic", "Scripting"] and shown() == 1, (listed(), shown())
        # A little and back: as it was, and no click.
        go("ops.wm.save_as_mainfile(filepath=%r)" % path, 0.4)
        x, y = middle(2)
        drag(2, x - 12)
        assert listed() == ["Animation", "Basic", "Scripting"] and shown() == 1, (listed(), shown())
        assert not get("oanim.data.is_dirty"), "let go of in its own place"
        # The others make room as it goes; Escape puts it back, and letting go after that does nothing.
        drag(2, 5, end=False)
        assert order() == ["Scripting", "Animation", "Basic"] and listed() == ["Animation", "Basic", "Scripting"], order()
        key("Escape")
        assert order() == listed() == ["Animation", "Basic", "Scripting"], (order(), listed())
        go("wm.mouse_simulate(8, %f, 0, False)" % y, 0.4)
        assert listed() == ["Animation", "Basic", "Scripting"] and shown() == 1, (listed(), shown())
        assert not get("oanim.data.is_dirty")
        # Kept in the file; two moves in one script, one after the other; a tab moved is still clicked and typed.
        drag(2, 5)
        go("ops.wm.save_mainfile()", 0.3)
        go("ops.wm.read_homefile(confirmed='1')", 0.8)
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.8)
        assert listed() == ["Scripting", "Animation", "Basic"] and shown() == 2, (listed(), shown())
        go("ops.screen.workspace_move(to=0)\nops.screen.workspace_move(to=1)\n"
           "ops.screen.workspace_rename(name='Main')", 0.4)
        assert listed() == order() == ["Scripting", "Main", "Animation"] and shown() == 1, (listed(), shown())
        click(*middle(0), times=2)
        type_in("Code")
        key("Return")
        assert listed() == ["Code", "Main", "Animation"] and shown() == 0, (listed(), shown())
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("workspace rename: no GL, window part skipped")
else:
    in_a_window()
print("workspace rename: ok")
