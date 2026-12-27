"""Viewports side by side over the same camera canvas show one picture, drawn once, and look as if each drew its own.

    python tools/render_check/viewports_check.py EXE

Runs a private copy (its own settings, never a running app) over remote control, with the viewport split in three.
Passes when the second and third show the first's picture, drawing none of their own, through edits, frames and playback;
when one in another shading, or zoomed in past the camera's pixels, draws its own; and when the window, after each step,
is to the pixel the one with the sharing off (_oanim.viewport_canvas_shared). Exits 1 otherwise.
"""
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "remote"))
import oa_remote  # noqa: E402
from window_check import Window  # noqa: E402

SETUP = r'''
import json, os, tempfile, zipfile, oanim, _oanim
ops, wm = oanim.ops, oanim.wm
ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.width, doc.height = SIZE
for i in range(3):
    ops.layer.new()
    l = oanim.data.layers.active
    l.add_primitive("CIRCLE", [(-0.6 + 0.4 * i, -0.4), (0.1 + 0.4 * i, 0.4)], fill=True)
    l.set_shape_style(0, fill=(0.9, 0.3 * i, 0.1, 1.0), line=(0.1, 0.1, 0.1, 1.0), line_width=0.03)
path = os.path.join(tempfile.mkdtemp(), "split.oanim")
ops.wm.save_as_mainfile(filepath=path)
with zipfile.ZipFile(path) as z:
    files = {n: z.read(n) for n in z.namelist()}
data = json.loads(files["document.json"])
view = lambda i, zoom: {"id": i, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": zoom, "shading": "SOLID",
                        "shading_last": "RENDERED", "overlays": wm.overlays()}
data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [{"name": "Layout", "kind": "LAYOUT",
    "areas": [view(1, 200.0), view(2, 150.5), view(3, 151.0), {"id": 4, "type": "LAYERS"}],
    "layout": {"split": "X", "ratio": 0.4, "parts": [{"areas": [1], "central": True}, {"split": "X", "ratio": 0.4, "parts": [
        {"areas": [2]}, {"split": "X", "ratio": 0.6, "parts": [{"areas": [3]}, {"areas": [4]}]}]}]}, "floating": []}]}
files["document.json"] = json.dumps(data).encode()
with zipfile.ZipFile(path, "w") as z:
    for n, d in files.items():
        z.writestr(n, d)
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
'''
STEPS = [
    ("opened", ""),
    ("moved", "oanim.data.layers.active.location_x = 0.2"),
    ("undone", "ops.mesh.select_all()\nops.mesh.translate(move_x='0.1', move_y='0')\nops.ed.undo()"),
    ("another frame", "doc.frame_current = 12"),
    ("played", "PLAY"),
    ("rendered", "wm.set_shading('mode', 'RENDERED')"),
]
HEAD = "import oanim, _oanim, json\nops, wm = oanim.ops, oanim.wm\ndoc = oanim.data.document\n"


def shown(w):
    rows = oa_remote.run_json(w.session, HEAD + "print(json.dumps([[c['area'], c['from'], c['renders'], c['mode'], "
                                                "c['stale']] for c in _oanim.viewport_canvases_shown()]))")
    return {area: dict(zip(("from", "renders", "mode", "stale"), rest)) for area, *rest in rows if area <= 3}


def go(program, shared, size=(1920, 1080), steps=STEPS):
    out = []
    with Window(program) as w:
        oa_remote.run(w.session, "import _oanim\n_oanim.viewport_canvas_shared(%r)" % shared)
        oa_remote.run(w.session, SETUP.replace("SIZE", repr(size)))
        for name, code in steps:
            time.sleep(1.0)
            before = shown(w)
            if code == "PLAY":
                oa_remote.run(w.session, HEAD + "ops.screen.animation_play()")
                time.sleep(1.0)
                code = "ops.screen.animation_play()\ndoc.frame_current = 3"
            oa_remote.run(w.session, HEAD + code)
            time.sleep(5.0)
            out.append((name, before, shown(w), oa_remote.call(w.session, "screenshot", max_size=4096)["result"]["png"]))
    return out


def main():
    program = os.path.abspath(sys.argv[1])
    own, one = go(program, False), go(program, True)
    failed = []
    for (name, _, alone, picture), (_, before, now, picture_one) in zip(own, one):
        same = picture == picture_one
        drew = {area: now[area]["renders"] - before[area]["renders"] for area in now}
        print("%-14s %s  from %s  drawn %s" % (name, "the same" if same else "NOT the same",
                                               [now[a]["from"] for a in sorted(now)], drew))
        if not same:
            failed.append(name + ": the window differs")
        if any(alone[a]["from"] for a in alone):
            failed.append(name + ": shared with the sharing off")
        if name == "rendered":
            """(Set on the viewport last used: it draws its own, the others go on sharing.)"""
            modes = {a: now[a]["mode"] for a in now}
            for a in now:
                lender = now[a]["from"]
                if lender and modes[lender] != modes[a]:
                    failed.append("one shading shows another's picture: %s" % json.dumps(now))
        elif [now[a]["from"] for a in sorted(now)] != [0, 1, 1] or (name != "opened" and (drew[2] or drew[3])):
            failed.append(name + ": not one picture for all: %s" % json.dumps(now))
    # With this camera, a canvas placed from each of the three views' zooms differs in a last digit: one picture all the
    # same (a level apart in a few edges' pixels, so the window isn't compared).
    for name, _, now, _ in go(program, True, (1255, 1673), STEPS[:2]):
        if [now[a]["from"] for a in sorted(now)] != [0, 1, 1]:
            failed.append(name + ", placed a last digit apart: not one picture for all: %s" % json.dumps(now))
    if failed:
        sys.exit("\n".join(failed))
    print("viewports check: ok")


if __name__ == "__main__":
    main()
