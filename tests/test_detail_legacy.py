"""Detail levels (multires shapes) are gone: a file saved with detail points opens with them as ordinary points,
the drawing shown as it was. The fixture is a made-up cartoon face: a nose, a face and a neck, each with
level 1 detail points, one of them never keyed. The outlines it is held to were captured from the last build that had
detail levels.

Run with:  OpenAnimate --background --python tests/test_detail_legacy.py
"""

import json
import math
import pathlib
import tempfile
import zipfile

import oanim

HERE = pathlib.Path(__file__).parent / "data" / "detail_legacy"
FIXTURE = HERE / "detail_legacy.oanim"
OLD = json.loads((HERE / "outlines_old_build.json").read_text())

# Points each layer had at level 0, and its detail points.
LAYERS = {"Nose": (6, 1), "Face": (8, 2), "Neck": (4, 2)}
KEYED = (0, 24)  # every curve here has keys on these frames: exact there
FRAMES = sorted({int(k.split("|")[0]) for k in OLD})


def farthest(old, new):
    """How far the old outline's samples are from the new one's."""
    return max(min(math.hypot(p[0] - q[0], p[1] - q[1]) for q in new) for p in old)


def check(label):
    doc = oanim.data.document
    by_name = {l.name: l for l in oanim.data.layers.all() if l.name in LAYERS}
    assert set(by_name) == set(LAYERS), by_name
    for name, (base, detail) in LAYERS.items():
        assert by_name[name].point_count == base + detail, (label, name, by_name[name].point_count)
    for frame in FRAMES:
        doc.frame_current = frame
        for key, old in OLD.items():
            f, lid, name, shape = key.split("|")
            if int(f) != frame:
                continue
            new, _ = by_name[name].evaluated_outline(int(shape), 8)
            assert len(new) == len(old), (label, key, len(new), len(old))
            d = farthest(old, new)
            # Between keys a detail point rode on its parents; now it moves on its own: a hair off at most.
            limit = 1e-4 if frame in KEYED else 3e-3
            assert d < limit, (label, key, d)


assert oanim.ops.wm.open_mainfile(filepath=str(FIXTURE)) == {'FINISHED'}
check("opened")

# Saved again, nothing of detail levels is left in the file, and it opens the same.
path = pathlib.Path(tempfile.mkdtemp(prefix="oanim_detail_legacy_")) / "flat.oanim"
assert oanim.ops.wm.save_as_mainfile(filepath=str(path)) == {'FINISHED'}
text = zipfile.ZipFile(path).read("document.json").decode()
assert '"detail"' not in text and '"detail_level"' not in text
assert oanim.ops.wm.open_mainfile(filepath=str(path)) == {'FINISHED'}
check("saved and opened")

print("detail legacy OK")
