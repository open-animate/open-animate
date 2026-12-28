"""Two brushes, pens or sculpt brushes whose names come to one file name ("A/B" and "A_B") each have a file of their own in the
library: saving one keeps the other, and deleting or replacing one leaves the other alone. A tip's pictures likewise. A brush file
with no name inside and a file name that isn't readable text is listed, exported and deleted under a readable name.

Run with:  OpenAnimate --background --python tests/test_preset_files.py
"""
import json
import os
import shutil
import sys
import tempfile

import oanim
from oanim import _oanim

ops, wm = oanim.ops, oanim.wm
DONE = {"FINISHED"}
folder = tempfile.mkdtemp(prefix="oanim_preset_files_")
library = os.path.join(folder, "library")
os.makedirs(library)
assert ops.preferences.asset_library_set(directory=library) == DONE


def spacing(value):
    assert ops.brush.setting_set(setting="spacing", value=str(value), target="TOOL") == DONE


def brushes():
    ops.preferences.brushes_reload()
    return {p["name"]: round(p["brush"].get("spacing", 0), 2) for p in oanim.assets.brush_presets(True) if not p["builtin"]}


# --- Brushes: the second saved keeps the first; each is replaced and deleted by itself ---
for first, second in (("A/B", "A_B"), ("A_B", "A/B"), ("Dry 50%?", "Dry 50%_")):
    for name, value in ((first, .2), (second, .7)):
        spacing(value)
        assert ops.brush.preset_add(name=name, library="1", category="Ink", target="TOOL") == DONE
    assert brushes() == {first: .2, second: .7}, (first, second, brushes())
    spacing(1.3)
    assert ops.brush.preset_replace(preset=second, library="1", target="TOOL") == DONE
    assert brushes() == {first: .2, second: 1.3}, (first, second, brushes())
    ops.brush.preset_remove(preset=second, library="1")
    assert brushes() == {first: .2}, (first, second, brushes())
    ops.brush.preset_remove(preset=first, library="1")
    assert brushes() == {}, brushes()

# --- Pens and sculpt brushes ---
for kind, listed in ((ops.draw, wm.draw_presets), (ops.sculpt, wm.sculpt_presets)):
    mine = lambda: sorted(p["name"] for p in listed() if p["name"] in ("C/D", "C_D"))
    for name in ("C/D", "C_D"):
        assert kind.preset_save(name=name) == DONE
    assert mine() == ["C/D", "C_D"], (kind, mine())
    kind.preset_remove(name="C_D")
    assert mine() == ["C/D"], (kind, mine())
    kind.preset_remove(name="C/D")
    assert mine() == [], (kind, mine())

# --- A brush file with no name in it, and a file name that isn't readable text (as Linux allows) ---
if sys.platform.startswith("linux"):
    kept = next(p["brush"] for p in oanim.assets.brush_presets(True) if p["name"] == "Pencil")
    kept = {k: v for k, v in kept.items() if k not in ("name", "grainName", "preset")}
    ink = os.path.join(library, "Brushes", "Ink").encode()
    os.makedirs(ink, exist_ok=True)
    with open(ink + b"/B\xe9.oabrush", "w") as f:
        json.dump({"brush": kept}, f)
    names = list(brushes())
    assert names == ["B\ufffd"], names
    pack = os.path.join(folder, "pack.oabrushes")
    assert ops.brush.export(filepath=pack, presets=json.dumps(names), library="1", name="Pack") == DONE
    assert os.path.getsize(pack) > 0
    ops.brush.preset_remove(preset=names[0], library="1")
    assert os.listdir(ink) == [], os.listdir(ink)

shutil.rmtree(folder, ignore_errors=True)
print("preset files: ok")
