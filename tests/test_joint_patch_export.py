"""The lower of two layers joined by a Joint Patch has its line drawn again over the front one: in an SVG or a PDF only there
where another layer lies between the two, not across that one; and a see-through one only on the front one's fills, not
twice beside them.

Run with:  OpenAnimate --background --python tests/test_joint_patch_export.py
"""

import os
import re
import tempfile
import xml.etree.ElementTree as ET

import oanim

mask, layer = oanim.ops.mask, oanim.ops.layer
DONE = {'FINISHED'}


def box(name, corner, other, fill, line=(0.0, 0.0, 0.0, 1.0)):
    assert layer.new() == DONE
    l = oanim.data.layers.active
    l.name = name
    assert l.add_primitive("BOX", [corner, other], fill=True)
    l.set_shape_style(0, fill=fill, has_outline=True, line=line, line_width=0.05)


def lines(between=None, alpha=1.0, **options):
    """The lower one's line in the SVG each time it is drawn, whether under a mask; and the file."""
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    oanim.data.document.frame_current = 0
    box("lower", (-0.9, -0.15), (0.1, 0.15), (1.0, 0.8, 0.6, 1.0), (0.0, 0.0, 1.0, alpha))
    if between:
        box("between", *between, (0.0, 1.0, 0.0, 1.0))
    box("front", (-0.2, -0.15), (0.9, 0.15), (1.0, 0.8, 0.6, 1.0))
    assert mask.joint_add(layers="lower|front", length="0", crease="ALWAYS", **options) == DONE
    path = os.path.join(tempfile.mkdtemp(prefix="oanim_joint_export_"), "a.svg")
    assert oanim.ops.export.svg(filepath=path) == DONE
    text = open(path, encoding="utf-8").read()
    os.remove(path)
    os.rmdir(os.path.dirname(path))
    found = []

    def walk(node, masked):
        if node.tag.endswith("}defs") or node.tag.endswith("}mask"):
            return
        masked = masked or "mask" in node.attrib
        if re.search(r"#0000ff|#00f\b|rgb\(0, ?0, ?255\)", " ".join(node.attrib.values())):
            found.append(masked)
        for child in node:
            walk(child, masked)

    walk(ET.fromstring(text), False)
    return found, text


over_it = ((-0.5, -0.3), (-0.1, 0.3))
beside = ((-0.5, 0.5), (-0.1, 0.8))
assert lines()[0] == [False, False], "drawn again, as nothing is between"
assert lines(beside)[0] == [False, False], "nor there"
found, text = lines(over_it)
assert found == [False, True], ("drawn again within the front one", found)
assert lines(alpha=0.4)[0] == [False, True], "see-through: only on the front one's fills"
assert lines(over_it, alpha=0.4)[0] == [False, True]
print("joint patch export: ok")
