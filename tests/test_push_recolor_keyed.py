"""Push to Original of a recolour, or of a colour of its own, onto a colour the original has keys for: the copy shows its
colour on every frame, so the original takes that and its keys for it go, as with the keys of any channel pushed, and the
status says so. The copy looks the same after as before on every frame, and other colours keep their keys.

Run with:  OpenAnimate --background --python tests/test_push_recolor_keyed.py
"""
import oanim
from oanim import _oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
RED, BLUE, GREEN = (1.0, 0.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0), (0.0, 1.0, 0.0, 1.0)
PATH = {"fill": "shapes[0].fill_color", "line": "shapes[0].line_color"}


def close(a, b, eps=1e-3):
    return len(a) == len(b) and all(abs(x - y) < eps for x, y in zip(a, b))


def by(which):
    return next(l for l in layers.all() if l.id == which)


def shown(which):
    looks = []
    for f in (0, 5, 10):
        doc.frame_current = f
        style = by(which).shape_style(0)
        looks.append((tuple(style["fill"]), tuple(style["line"])))
    return looks


def same(a, b):
    return all(close(x, y) for p, q in zip(a, b) for x, y in zip(p, q))


for part, other in (("fill", "line"), ("line", "fill")):
    for how, kinds in (("swap", ("ALL", "STYLES", "SWAPS", "SWAP")), ("own", ("ALL", "STYLES", "LOOKS", "LOOK"))):
        for kind in kinds:
            for at in (0, 5, 10):
                assert ops.wm.read_homefile(confirmed="1") == DONE
                doc.frame_current = 0
                art = layers.active
                art.name = "Art"
                art.add_curve([(-.5, -.5), (.5, -.5), (.5, .5), (-.5, .5)], closed=True, fill=True)
                art.set_shape_style(0, fill=RED, line=RED)
                doc.frame_current = 10
                for name, path in PATH.items():
                    art.set_shape_style(0, **{name: BLUE})
                    art.keyframe_insert(path, frame=10)
                doc.frame_current = 0
                original = art.id
                layers.active = art
                assert ops.layer.make_reference() == DONE
                copy = layers.active.id
                if how == "swap":
                    assert ops.layer.reference_swap_color(**{"from": "1,0,0,1", "to": "0,1,0,1",
                                                              "fill": str(int(part == "fill")),
                                                              "line": str(int(part == "line"))}) == DONE
                else:
                    by(copy).set_shape_style(0, **{part: GREEN})
                    ops.mesh.select_none()
                before = shown(copy)
                case = (part, how, kind, at)
                assert all(close(b[part == "line"], GREEN) for b in before), (case, before)
                doc.frame_current = at
                layers.active = by(copy)
                which = {"SWAP": "0", "LOOK": str(_oanim.layer_shape_ids(original)[0])}
                args = {"kind": kind, **({"id": which[kind]} if kind in which else {})}
                assert ops.layer.reference_apply(**args) == DONE, case
                assert same(shown(copy), before), (case, "the copy", before, shown(copy))
                assert same(shown(original), before), (case, "the original", before, shown(original))
                assert by(original).keyframes(PATH[part]) == [], case
                assert [k["frame"] for k in by(original).keyframes(PATH[other])] == [0, 10], case
                overrides = by(copy).reference_overrides()
                assert not overrides["looks"] and not overrides["swaps"], (case, overrides)
print("recolours pushed onto keyed colours: ok")
