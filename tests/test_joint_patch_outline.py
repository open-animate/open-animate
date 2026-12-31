"""Two patched pieces keep an outline all round: where one with no line of its own barely covers the other's line, as a round
end stretched a hair past the one it lies on, that line stays. It thins away the further it is covered, never all at once,
and is hidden as ever where the covering piece has a line there, or well inside it.

Run with:  OpenAnimate --background --python tests/test_joint_patch_outline.py
"""

import math

import oanim
from oanim import _oanim

DONE = {'FINISHED'}
R, WIDTH = 0.2, 0.04
# Places round the elbow (degrees) that both round ends reach, with the elbow bent this much.
PLACES, TURN = range(-60, 41, 10), 140.0


def limb(name, way):
    """A bar from the joint (the middle) to x = `way`, with a round end past the joint."""
    oanim.ops.layer.new()
    l = oanim.data.layers.active
    l.name = name
    ring = [(-way * R * math.cos(a), R * math.sin(a)) for a in (math.pi * k / 16 - math.pi / 2 for k in range(17))]
    l.add_curve(ring + [(way, R), (way, -R)], closed=True, fill=True)
    l.set_shape_style(0, fill=(1.0, 0.8, 0.6, 1.0), line=(0.0, 0.0, 0.0, 1.0), line_width=WIDTH)
    return l


def unline(l):
    """Hides the lines of its round end."""
    l.select_points(range(17))
    assert l.set_selected_edges_visible(False) == 16


def scene(unlined, front, turn=0.0):
    """`cover` comes from the left, its end stretched over `line`'s, which goes off to the right."""
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    oanim.data.document.frame_current = 0
    made = {}
    for name in (("line", "cover") if front == "cover" else ("cover", "line")):
        made[name] = limb(name, -1.0 if name == "cover" else 1.0)
    if unlined:
        unline(made["cover"])
    for l in oanim.data.layers.all():
        l.selected = l.name in ("line", "cover")
    assert oanim.ops.mask.joint_add(layers="line|cover", crease="WHEN_BENT", length="0.7") == DONE
    oanim.data.document.frame_current = 10
    made["line"].rotation = turn
    return made["line"], made["cover"]


def widths(l):
    """How much of its width `line`'s round end has at each place."""
    return [_oanim.layer_line_width(l.id, R * math.cos(math.radians(a)), R * math.sin(math.radians(a))) for a in PLACES]


for front in ("line", "cover"):
    line, cover = scene(True, front, TURN)
    # A hair past the line: whole.
    seen = []
    for k in range(0, 61):
        cover.scale_x = 1.0 + k * 0.01
        seen.append(widths(line))
        assert all(w >= 0.0 for w in seen[-1])
    print(front, [round(s[6], 2) for s in seen], [round(w, 2) for w in seen[5]])
    assert min(min(s) for s in seen[:8]) == 1.0, (front, "covered by less than half its width", seen[7])
    # Well past it: gone, thinning on the way, never all at once.
    assert max(seen[-1][3:9]) == 0.0, (front, seen[-1])
    for i in range(len(PLACES)):
        steps = [a[i] - b[i] for a, b in zip(seen, seen[1:])]
        assert max(steps) < 0.35 and min(steps) > -1e-3, (front, i, [s[i] for s in seen])

    # The covering piece lined there: its line is the outline, and the other's is hidden.
    line, cover = scene(False, front, TURN)
    cover.scale_x = 1.05
    assert max(widths(line)[3:9]) == 0.0, front

    # There too with no line on another edge of it.
    line, cover = scene(False, front, TURN)
    cover.select_points([17, 18])
    assert cover.set_selected_edges_visible(False) == 1
    cover.scale_x = 1.05
    assert max(widths(line)[3:9]) == 0.0, (front, "lined where it covers", widths(line))

    # Not where the line goes in under the other from the side: hidden from there, but for its crease.
    line, cover = scene(True, front, 0.0)
    assert _oanim.layer_line_width(line.id, -R, 0.0) == 0.0, front

print("joint patch outline: ok")
