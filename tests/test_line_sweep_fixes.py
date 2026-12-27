"""What the vector lines sweep of 2026-12-15 found, each section its own scene, built exactly from a saved file's JSON:

- Delete Points joining a curve across the gap names the joined segment once in a shape whose edges aren't in the
  curve's order (it was named twice);
- a two-point loop (as the fill tools make) stays a loop with its shape when another point is deleted (it was opened,
  its shape left naming a segment that no longer was);
- Symmetrize makes a smooth point on the axis whose handles now make a V a corner (it stayed aligned);
- the Stroke Eraser and the Vector Trimmer take away a line's tail past where a fill turns off it (they hid it, left
  as invisible points);
- Merge of two neighbours keeps the segment after them hidden as it was;
- Dissolve fits its new segment on its own curve only (a straight line between the same two points was bent too);
- Delete Edges on a fill with no line takes the fill away once it can't close (it stayed, drawing nothing);
- Subdivide leaves whole a segment Edges mode left out between two picked edges (it was cut too);
- a script placing one handle alone (keep_other) leaves the point no longer aligned, as an Alt drag does;
- Dissolve's new segment leaves an aligned end in line with its other handle, its own a stub or none;
- Clear Handles part of the way and Smooth Points below 1 keep an aligned point's handles in line.

Run with:  OpenAnimate --background --python tests/test_line_sweep_fixes.py
"""
import json
import os
import tempfile
import zipfile

import _oanim
import oanim

ops, wm = oanim.ops, oanim.wm
L = oanim.data.layers
TMP = tempfile.gettempdir()


def scene(points, curves, shapes):
    """A new document whose one vector layer holds exactly this drawing. points [(x, y)]; curves [(closed, [point index
    or dict(point=, field=...)])]; shapes [dict(edges=[[curve, segment]], fill=, outline=)]."""
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    layer = L.active
    layer.add_curve([(0, 0), (1, 0)])
    path = os.path.join(TMP, f"line_sweep_{os.getpid()}.oanim")
    ops.wm.save_copy(filepath=path)
    with zipfile.ZipFile(path) as z:
        files = {n: z.read(n) for n in z.namelist()}
    key = [n for n in files if n.endswith(".json") and b'"drawing"' in files[n]][0]
    doc = json.loads(files[key])

    def find(o):
        if isinstance(o, dict):
            if o.get("id") == layer.id and "drawing" in o:
                return o
            o = list(o.values())
        if isinstance(o, list):
            for v in o:
                r = find(v)
                if r:
                    return r
        return None

    drawing = find(doc)["drawing"]
    style = drawing["shapes"][0]
    next_id = 1000
    pts = []
    for x, y in points:
        pts.append({"id": next_id, "pos": [x, y]})
        next_id += 1
    cvs = []
    for closed, cps in curves:
        out = []
        for cp in cps:
            d = dict(cp) if isinstance(cp, dict) else {"point": cp}
            d.setdefault("aligned", True)
            out.append(d)
        cvs.append({"closed": closed, "points": out})
    shs = []
    for s in shapes:
        d = dict(style)
        d.pop("parent", None)
        d.update(id=next_id, name=f"Shape {next_id}", fill=s.get("fill", False), outline=s.get("outline", True),
                 edges=s["edges"])
        next_id += 1
        shs.append(d)
    drawing.update(points=pts, curves=cvs, shapes=shs, next_id=next_id)
    drawing.pop("active_point", None)
    files[key] = json.dumps(doc).encode()
    built = os.path.join(TMP, f"line_sweep_{os.getpid()}_built.oanim")
    with zipfile.ZipFile(built, "w") as z:
        for n, data in files.items():
            z.writestr(n, data)
    assert ops.wm.open_mainfile(filepath=built) == {'FINISHED'}
    os.remove(path)
    os.remove(built)
    layer = [x for x in L.all() if x.type == "VECTOR"][0]
    L.active = layer
    return layer


def drawing():
    return json.loads(_oanim.layer_drawing_json())


def segments(curve):
    n = len(curve["points"])
    return n if curve["closed"] else n - 1


def check_shapes(d, what):
    for s in d["shapes"]:
        seen = set()
        for c, k in s["edges"]:
            assert 0 <= c < len(d["curves"]) and 0 <= k < segments(d["curves"][c]), (what, "names no segment", s["edges"])
            assert (c, k) not in seen, (what, "names a segment twice", s["edges"])
            seen.add((c, k))


def pick(layer, points, edges=False):
    ops.mesh.select_none()
    (ops.mesh.select_mode_edge if edges else ops.mesh.select_mode_point)()
    layer.select_points(points)



def aligned_cross(layer, curve, k):
    kind, hi, ho = layer.curve_handles(curve)[k]
    p = layer.points[layer.curve_points(curve)[k]][:2]
    a = (hi[0] - p[0], hi[1] - p[1])
    b = (ho[0] - p[0], ho[1] - p[1])
    la, lb = (a[0] ** 2 + a[1] ** 2) ** 0.5, (b[0] ** 2 + b[1] ** 2) ** 0.5
    return kind, (a[0] * b[1] - a[1] * b[0]) / max(1e-12, la * lb), a[0] * b[0] + a[1] * b[1]


# --- Delete Points joins across the gap: the joined segment once in a shape listing its edges out of order ------------
layer = scene([(0, 0), (1, 0), (2, 0.3), (3, 0), (4, 0)], [(False, [0, 1, 2, 3, 4])],
              [dict(edges=[[0, 1], [0, 3], [0, 2], [0, 0]])])
pick(layer, [2])
assert ops.mesh.delete_points() == {'FINISHED'}
d = drawing()
assert [len(c["points"]) for c in d["curves"]] == [4], d["curves"]
check_shapes(d, "Delete Points")
assert sorted(map(tuple, d["shapes"][0]["edges"])) == [(0, 0), (0, 1), (0, 2)], d["shapes"][0]["edges"]

# --- A two-point loop stays a loop when another point goes -------------------------------------------------------------
layer = scene([(0, 0), (1, 0), (3, 0), (4, 0)],
              [(True, [{"point": 0, "handle_in": [0, -0.4], "handle_out": [0, 0.4], "handles_set": True},
                       {"point": 1, "handle_in": [0, 0.4], "handle_out": [0, -0.4], "handles_set": True}]),
               (False, [2, 3])],
              [dict(edges=[[0, 0], [0, 1]], fill=True), dict(edges=[[1, 0]])])
pick(layer, [3])
assert ops.mesh.delete_points() == {'FINISHED'}
d = drawing()
assert d["curves"][0]["closed"] and len(d["curves"][0]["points"]) == 2, d["curves"][0]
check_shapes(d, "two-point loop")
assert any(s.get("fill") and len(s["edges"]) == 2 for s in d["shapes"]), "the loop's fill went"

# --- Symmetrize: a smooth point on the axis whose handles make a V is a corner ------------------------------------------
layer = scene([(-0.5, -0.3), (0.0, 0.0), (0.5, 0.4)],
              [(False, [{"point": 0, "handle_out": [0.15, 0.09], "handles_set": True},
                        {"point": 1, "handle_in": [-0.144, -0.1], "handle_out": [0.158, 0.11], "handles_set": True},
                        {"point": 2, "handle_in": [-0.15, -0.12], "handles_set": True}])],
              [dict(edges=[[0, 0], [0, 1]])])
pick(layer, [0, 1, 2])
assert ops.mesh.symmetrize(direction="RIGHT_TO_LEFT") == {'FINISHED'}
kind, h_in, h_out = layer.curve_handles(0)[1]
p = layer.points[1][:2]
a = (h_in[0] - p[0], h_in[1] - p[1])
b = (h_out[0] - p[0], h_out[1] - p[1])
assert abs(a[0] + b[0]) < 1e-4 and abs(a[1] - b[1]) < 1e-4, ("mirror images across the axis", a, b)
assert kind == "FREE", ("a V of handles left aligned", kind, a, b)

# --- Stroke Eraser and Vector Trimmer: a tail past the fill goes, not hidden -----------------------------------------------
for mode in ("STROKE_ERASER", "TRIMMER"):
    # Triangle A B C filled along curve 0's first two segments and curve 1; curve 0 runs on from C to D, a tail.
    layer = scene([(0, 0), (1, 0), (0.5, 0.8), (0.5, 1.6)], [(False, [0, 1, 2, 3]), (False, [2, 0])],
                  [dict(edges=[[0, 0], [0, 1], [1, 0]], fill=True, outline=False),
                   dict(edges=[[0, 0], [0, 1], [0, 2], [1, 0]])])
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=0.1)
    rows = ["%f,%f,1,%f" % (0.3 + 0.4 * i / 29, 1.3, i / 29 * 0.4) for i in range(30)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=2.0 / oanim.data.document.height) == {'FINISHED'}, mode
    ops.wm.tool_select()
    d = drawing()
    hidden = [(ci, k) for ci, c in enumerate(d["curves"]) for k, cp in enumerate(c["points"])
              if cp.get("edge_hidden") and k < segments(c)]
    assert not hidden, (mode, "the erased tail was hidden, not taken away", hidden, d["curves"])
    check_shapes(d, mode)
    assert any(s.get("fill") for s in d["shapes"]), (mode, "the fill went")

# --- Merge: the segment after the merged pair keeps its Hide Edge ------------------------------------------------------
layer = scene([(0, 0), (1, 0), (2, 0), (3, 0)], [(False, [0, 1, {"point": 2, "edge_hidden": True}, 3])],
              [dict(edges=[[0, 0], [0, 1], [0, 2]])])
pick(layer, [1, 2])
assert ops.mesh.merge() == {'FINISHED'}
d = drawing()
assert [cp.get("edge_hidden", False) for cp in d["curves"][0]["points"]][:2] == [False, True], d["curves"][0]

# --- Dissolve: a straight line between the span's two points keeps its handles -----------------------------------------
layer = scene([(0, 0), (1, 0), (1, 1), (0, 1)],
              [(True, [0, 1, 2, 3]),
               (False, [{"point": 0, "handle_out": [0.3, 0.3], "handles_set": True},
                        {"point": 2, "handle_in": [-0.2, -0.2], "handles_set": True}])],
              [dict(edges=[[0, 0], [0, 1], [0, 2], [0, 3]], fill=True), dict(edges=[[1, 0]])])
pick(layer, [1])
assert ops.mesh.dissolve_points() == {'FINISHED'}
d = drawing()
line = [c for c in d["curves"] if not c["closed"] and len(c["points"]) == 2]
assert line, d["curves"]
cps = line[0]["points"]
assert max(abs(u - v) for u, v in zip(cps[0]["handle_out"], (0.3, 0.3))) < 1e-5, ("the line was bent", cps)
assert max(abs(u - v) for u, v in zip(cps[1]["handle_in"], (-0.2, -0.2))) < 1e-5, ("the line was bent", cps)

# --- Delete Edges on a fill with no line: it goes once it can't close ---------------------------------------------------
layer = scene([(0, 0), (1, 0), (1, 1), (0, 1)], [(True, [0, 1, 2, 3])],
              [dict(edges=[[0, 0], [0, 1], [0, 2], [0, 3]], fill=True, outline=False)])
pick(layer, [0, 1], edges=True)
assert ops.mesh.delete_edges() == {'FINISHED'}
d = drawing()
assert not [s for s in d["shapes"] if not s.get("fill") and not s.get("outline")], ("a shape drawing nothing", d["shapes"])


# --- Subdivide in Edges mode: a segment left out between two picked ones stays whole -------------------------------------
layer = scene([(0, 0), (1, 0), (2, 0), (3, 0)], [(False, [0, 1, 2, 3])], [dict(edges=[[0, 0], [0, 1], [0, 2]])])
ops.mesh.select_none()
ops.mesh.select_mode_edge()
wm.select_click(0.5, 0.0)
wm.select_click(2.5, 0.0, shift=True)
d = drawing()
assert [c.get("edge_deselected", False) for c in d["curves"][0]["points"]][:3] == [False, True, False], d["curves"][0]
assert ops.mesh.subdivide() == {'FINISHED'}
d = drawing()
xs = sorted(round(p["pos"][0], 3) for p in d["points"])
assert xs == [0.0, 0.5, 1.0, 2.0, 2.5, 3.0], ("the segment left out was cut", xs)


# --- place_handle(keep_other=True): the line broken, the point no longer aligned ----------------------------------------
layer = scene([(0, 0), (1, 0), (2, 0)],
              [(False, [0, {"point": 1, "handle_in": [-0.3, 0], "handle_out": [0.3, 0], "handles_set": True}, 2])],
              [dict(edges=[[0, 0], [0, 1]])])
x, y = layer.points[1][:2]
layer.place_handle(0, 1, "OUT", (x + 0.2, y + 0.25), keep_other=True)
assert layer.curve_handles(0)[1][0] != "ALIGNED", layer.curve_handles(0)[1]
layer.place_handle(0, 1, "OUT", (x + 0.3, y + 0.25))
kind, h_in, h_out = layer.curve_handles(0)[1]
assert abs(h_in[0] - (x - 0.3)) < 1e-5 and abs(h_in[1] - y) < 1e-5, ("the other handle swung", h_in)


# --- Dissolve: an aligned end with no handle toward the gone point stays in line -----------------------------------------
layer = scene([(0, 0), (1, 0.4), (2, 0), (3, 0.5)],
              [(False, [{"point": 0, "handle_out": [0.3, 0.2], "handles_set": True},
                        {"point": 1, "handle_in": [-0.3, 0.1], "handle_out": [0.3, -0.1], "handles_set": True},
                        {"point": 2, "handle_in": [0.0, 0.0], "handle_out": [0.3, 0.3], "handles_set": True},
                        {"point": 3, "handle_in": [-0.2, 0.0], "handles_set": True}])],
              [dict(edges=[[0, 0], [0, 1], [0, 2]])])
pick(layer, [1])
assert ops.mesh.dissolve_points() == {'FINISHED'}
d = drawing()
cp = [c for c in d["curves"][0]["points"] if c["point"] == 1][0]
assert cp.get("aligned", True)
hi, ho = cp["handle_in"], cp["handle_out"]
cross = (hi[0] * ho[1] - hi[1] * ho[0]) / max(1e-12, (hi[0] ** 2 + hi[1] ** 2) ** 0.5 * (ho[0] ** 2 + ho[1] ** 2) ** 0.5)
assert abs(cross) < 1e-4 and hi[0] * ho[0] + hi[1] * ho[1] < 0, ("aligned, its handles not in line", hi, ho)


# --- Dissolve: an aligned end whose handle toward the gone point is a stub a hair off line comes out in line ------------
layer = scene([(0, 0), (1, 0.4), (2, 0), (3, 0.5)],
              [(False, [{"point": 0, "handle_out": [0.3, 0.2], "handles_set": True},
                        {"point": 1, "handle_in": [-0.3, 0.1], "handle_out": [0.3, -0.1], "handles_set": True},
                        {"point": 2, "handle_in": [-7.9e-6, -6.0e-6], "handle_out": [0.3, 0.3], "handles_set": True},
                        {"point": 3, "handle_in": [-0.2, 0.0], "handles_set": True}])],
              [dict(edges=[[0, 0], [0, 1], [0, 2]])])
pick(layer, [1])
assert ops.mesh.dissolve_points() == {'FINISHED'}
d = drawing()
cp = [c for c in d["curves"][0]["points"] if c["point"] == 1][0]
hi, ho = cp["handle_in"], cp["handle_out"]
cross = (hi[0] * ho[1] - hi[1] * ho[0]) / max(1e-12, (hi[0] ** 2 + hi[1] ** 2) ** 0.5 * (ho[0] ** 2 + ho[1] ** 2) ** 0.5)
assert abs(cross) < 1e-4 and hi[0] * ho[0] + hi[1] * ho[1] < 0, ("a stub's slant made long", hi, ho)

# The same at the span's start: the point before the gone one, its stub out handle a hair off line.
layer = scene([(0, 0), (1, 0.4), (2, 0), (3, 0.5)],
              [(False, [{"point": 0, "handle_out": [0.2, 0.0], "handles_set": True},
                        {"point": 1, "handle_in": [-0.3, -0.3], "handle_out": [7.9e-6, 6.0e-6], "handles_set": True},
                        {"point": 2, "handle_in": [-0.3, 0.1], "handle_out": [0.3, -0.1], "handles_set": True},
                        {"point": 3, "handle_in": [-0.2, 0.0], "handles_set": True}])],
              [dict(edges=[[0, 0], [0, 1], [0, 2]])])
pick(layer, [2])
assert ops.mesh.dissolve_points() == {'FINISHED'}
d = drawing()
cp = [c for c in d["curves"][0]["points"] if c["point"] == 1][0]
hi, ho = cp["handle_in"], cp["handle_out"]
cross = (hi[0] * ho[1] - hi[1] * ho[0]) / max(1e-12, (hi[0] ** 2 + hi[1] ** 2) ** 0.5 * (ho[0] ** 2 + ho[1] ** 2) ** 0.5)
assert abs(cross) < 1e-4 and hi[0] * ho[0] + hi[1] * ho[1] < 0, ("a start stub's slant made long", hi, ho)



# --- Clear Handles at Amount 0.5: an aligned point's two handles turned back together, in line ---------------------------
layer = scene([(0, 0), (1, 0), (2, 0)],
              [(False, [0, {"point": 1, "handle_in": [-0.3, 0.0], "handle_out": [0.1, 0.0], "handles_set": True}, 2])],
              [dict(edges=[[0, 0], [0, 1]])])
oanim.data.document.frame_current = 10
x, y = layer.points[1][:2]
layer.place_handle(0, 1, "OUT", (x + 0.05, y + 0.3))   # turns the in handle with it: in line, unlike the setup's
layer.place_handle(0, 1, "IN", (x - 0.1, y - 0.6))     # longer than the setup's: blended straight, it'd point off
pick(layer, [1])
assert ops.mesh.clear_handles(amount="0.5") == {'FINISHED'}
kind, cross, dot_ = aligned_cross(layer, 0, 1)
assert kind == "ALIGNED" and abs(cross) < 1e-4 and dot_ < 0, ("Clear Handles bent an aligned point", kind, cross)
# --- Clear Handles with nothing to clear: handles exactly as they were (a rounding step off was keyed) -------------------
uneven = [(0.123457, 0.712345), (-0.333331, 0.141421), (0.271828, -0.577215), (-0.618034, -0.301030),
          (0.0577215, 0.9182736), (0.4142136, -0.1732051)]
layer = scene([(float(i), (i % 2) * 0.3) for i in range(8)],
              [(False, [0] + [{"point": i, "handle_in": [-uneven[i - 1][0], -uneven[i - 1][1]],
                               "handle_out": list(uneven[i - 1]), "handles_set": True} for i in range(1, 7)] + [7])],
              [dict(edges=[[0, k] for k in range(7)])])
oanim.data.document.frame_current = 10
pick(layer, list(range(8)))
was = drawing()
assert ops.mesh.clear_handles(amount="0.5") == {'CANCELLED'}
assert drawing() == was, "Clear Handles with nothing to clear changed the drawing"


# --- Smooth Points at 0.5: an aligned point's handles go toward smooth ones together, in line ----------------------------
layer = scene([(0, 0), (1, 0.5), (2, 0)],
              [(False, [0, {"point": 1, "handle_in": [-0.05, 0.3], "handle_out": [0.02, -0.12], "handles_set": True}, 2])],
              [dict(edges=[[0, 0], [0, 1]])])
pick(layer, [1])
assert ops.mesh.smooth_points(factor="0.5") == {'FINISHED'}
kind, cross, dot_ = aligned_cross(layer, 0, 1)
assert kind == "ALIGNED" and abs(cross) < 1e-4 and dot_ < 0, ("Smooth Points bent an aligned point", kind, cross)

print("test_line_sweep_fixes: OK")
