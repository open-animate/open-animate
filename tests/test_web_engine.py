"""The iPad page's engine (src/web/engine_web.cc, built for Safari by tools/build_web_engine.py and run here in Node.js)
makes the PC's lines: given the Draw tool's setup (draw_stroke_setup) and the layer's drawing, a stroke's samples give
the drawing draw.stroke gives, to the bit, for several pens and options (Close and Fill, Weld, Trim), with holds, tilt,
a finger and Size Unit View. And the setup goes through JSON and back the same with every field changed.

Needs Node.js and the built engine (CMake leaves it out without them).

Run with:  OpenAnimate --background --python tests/test_web_engine.py
"""

import base64
import json
import math
import os
import re
import shutil
import struct
import subprocess
import tempfile
import zlib

import oanim

ops = oanim.ops
_oanim = oanim._oanim
wm = oanim.wm

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUN = os.path.join(ROOT, "tests", "web_engine_run.js")
node = shutil.which("node")
assert node, "Node.js isn't on the PATH"
assert os.path.exists(os.path.join(ROOT, "scripts", "ipad", "oa_engine.wasm")), "build the engine first"


def engine(messages):
    with tempfile.TemporaryDirectory() as tmp:
        i, o = os.path.join(tmp, "in.json"), os.path.join(tmp, "out.json")
        with open(i, "w", encoding="utf-8") as f:
            json.dump(messages, f)
        # A console of its own: on the app's, Node was sometimes stopped as by Ctrl C (0xC000013A).
        r = subprocess.run([node, RUN, i, o], capture_output=True, text=True,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        if r.returncode != 0 and os.environ.get("OA_WEB_KEEP"):
            shutil.copy(i, os.environ["OA_WEB_KEEP"])
        assert r.returncode == 0, (r.returncode, r.stdout, r.stderr)
        with open(o, encoding="utf-8") as f:
            return json.load(f)


# --- The setup through JSON and back, every field changed.
ops.wm.read_homefile(confirmed="1")
setup = json.loads(_oanim.draw_stroke_setup())


def changed(v, key=""):
    if isinstance(v, bool):
        return not v
    if isinstance(v, int):
        # Enums and shapes: another value they take.
        return 1 if v == 0 else 0
    if isinstance(v, float):
        # A float's value, as the setup keeps it.
        return struct.unpack("f", struct.pack("f", v * 0.5 + 0.0625))[0]
    if isinstance(v, list):
        return [changed(x) for x in v]
    if isinstance(v, dict):
        return {k: changed(x, k) for k, x in v.items()}
    return v


ink = changed(setup["ink"])
ink["taper_start_curve"] = [[0, 0, 0, 0, 0.3, 0.1, True], [1, 1, 0.7, 0.9, 1, 1, True]]
ink["taper_end_curve"] = [[0, 0, 0, 0, 0.2, 0.4, False], [1, 1, 0.6, 0.8, 1, 1, True]]
whole = dict(setup, ink=ink, mode=2, width=0.0123, eraser_width=0.0234, document_pixel=0.004, fill=True, weld=True, trim=True,
             line_art_trim=True, line_art_thin=True, join_fills=False,
             eraser_erase=dict(setup["eraser_erase"], stabilize_window=21, wobble_filter=43, wobble_expression=65),
             pressure_curve=[[0, 0, 0, 0, 0.25, 0.5, True], [1, 1, 0.75, 0.875, 1, 1, True]])
back = json.loads(_oanim.stroke_setup_roundtrip(json.dumps(whole)))


def same(a, b):
    """The same, numbers as the floats they are kept as."""
    if isinstance(a, bool) or isinstance(b, bool):
        return a is b
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        return struct.pack("f", a) == struct.pack("f", b)
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(same(x, y) for x, y in zip(a, b))
    return a == b


assert all(same(back["ink"].get(k), ink[k]) for k in ink),     [(k, ink[k], back["ink"].get(k)) for k in ink if not same(back["ink"].get(k), ink[k])]
for k in ("mode", "width", "eraser_width", "document_pixel", "fill", "weld", "trim", "pressure_curve", "eraser_erase",
          "line_art_trim", "line_art_thin", "join_fills"):
    assert same(back[k], whole[k]), (k, back[k], whole[k])
assert set(back["ink"]) == set(ink)


# --- Lines: the engine's drawing is draw.stroke's.
def stroke_rows(points):
    return ";".join(",".join(repr(v) for v in p) if p[0] != "hold" else "hold,%r" % p[1] for p in points)


def engine_samples(points):
    return [list(p) if p[0] != "hold" else ["hold", p[1]] for p in points]


def wave(x0, y0, length, n=60, amp=0.05, t0=0.0, pressure=True, tilt=False):
    pts = []
    for i in range(n):
        u = i / (n - 1)
        p = 0.3 + 0.7 * math.sin(math.pi * u) if pressure else 1.0
        row = [x0 + length * u, y0 + amp * math.sin(u * 7.0), p, t0 + 0.008 * i]
        if tilt:
            row += [20.0 + 30.0 * u, -15.0 + 10.0 * u]
        pts.append(tuple(row))
    return pts


def loop(cx, cy, r, n=80, t0=0.0):
    # A circle that ends near its start: Close and Fill closes it.
    return [(cx + r * math.cos(6.1 * i / (n - 1)), cy + r * math.sin(6.1 * i / (n - 1)), 0.8, t0 + 0.009 * i)
            for i in range(n)]


NEW_DYNAMICS = {"pickup": {"pressure": {"min": 0.39999998, "max": 1.0}}}


def without_ids(drawing):
    """Ids are the document's to give (after the operator, document-wide): the PC's line wins, ids and all."""
    if isinstance(drawing, dict):
        # A new brush's dynamics are written out where an input turned off keeps the numbers it had: the same brush.
        return {k: without_ids(v) for k, v in drawing.items()
                if k not in ("id", "next_id") and (k, v) != ("dynamics", NEW_DYNAMICS)}
    if isinstance(drawing, list):
        return [without_ids(v) for v in drawing]
    return drawing


def near(a, b, off, path=""):
    """The same, numbers within a few float steps: sin, atan2 and the rest round their last bit their own way in
    Windows' maths library and the web's (an azimuth from atan2 came out a millionth off). Those that differ are put
    in `off`."""
    if isinstance(a, bool) or isinstance(b, bool) or isinstance(a, str) or isinstance(b, str) or a is None or b is None:
        return a == b
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        if a == b:
            return True
        if abs(a - b) <= 4 * 1.2e-7 * max(abs(a), abs(b), 1e-6):
            off.append((path, a, b))
            return True
        return False
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(near(x, y, off, "%s[%d]" % (path, i)) for i, (x, y) in enumerate(zip(a, b)))
    if isinstance(a, dict) and isinstance(b, dict):
        return a.keys() == b.keys() and all(near(a[k], b[k], off, path + "." + k) for k in a)
    return a == b



def brush_set(settings):
    for k, v in settings.items():
        value = json.dumps(v) if isinstance(v, (dict, list)) else str(v)
        assert ops.brush.setting_set(setting=k, value=value, target="TOOL") == {"FINISHED"}, (k, v)


def far(a, b, path=""):
    """Where two JSON values differ by more than near's few steps: [(place, PC's, web's)]."""
    if near(a, b, []):
        return []
    if isinstance(a, dict) and isinstance(b, dict):
        return [d for k in sorted(set(a) | set(b)) for d in far(a.get(k), b.get(k), path + "." + k)]
    if isinstance(a, list) and isinstance(b, list) and len(a) == len(b):
        return [d for i, (x, y) in enumerate(zip(a, b)) for d in far(x, y, "%s[%d]" % (path, i))]
    return [(path, str(a)[:200], str(b)[:200])]


def check(name, strokes, preset="Ink", stab=None, touch=False, settings=None, **draw):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    ops.draw.preset_reset(name=preset)
    ops.draw.preset_load(name=preset)
    ops.wm.tool_draw(mode="FREEHAND")
    wm.set_draw(**dict(dict(size_view=False, fill=False, weld=False, trim=False), **draw))
    if stab is not None:
        brush_set({"stabilizeWindow": stab})
    brush_set(settings or {})
    ps = 2.0 / oanim.data.document.height
    messages = [{"t": "setup", "setup": json.loads(_oanim.draw_stroke_setup())},
                {"t": "drawing", "drawing": json.loads(_oanim.layer_drawing_json())}]
    for points in strokes:
        assert ops.draw.stroke(samples=stroke_rows(points), pixel=ps, live="0",
                               touch="1" if touch else "0") == {"FINISHED"}, name
        messages.append({"t": "line", "samples": engine_samples(points), "pixel": ps, "touch": touch, "keep": True})
    pc = without_ids(json.loads(_oanim.layer_drawing_json()))
    answers = engine(messages)
    assert all("error" not in a for a in answers), (name, answers)
    web = without_ids(answers[-1]["drawing"])
    off = []
    if not near(pc, web, off) and web != pc:
        if os.environ.get("OA_WEB_KEEP"):
            with open(os.environ["OA_WEB_KEEP"] + ".pc.json", "w") as f:
                json.dump(pc, f, indent=1, sort_keys=True)
            with open(os.environ["OA_WEB_KEEP"] + ".web.json", "w") as f:
                json.dump(web, f, indent=1, sort_keys=True)
        raise AssertionError("%s: the engine's line isn't the PC's: %s" % (name, far(pc, web)[:12]))
    if off:
        print("web_engine:", name, len(off), "numbers a float step or two off (the maths libraries' last bits):",
              off[:3])
    assert len(pc["shapes"]) >= len(strokes) or draw.get("weld") or draw.get("trim"), (name, len(pc["shapes"]))
    print("web_engine:", name, "matches,", len(pc["points"]), "points")


check("Ink", [wave(-0.6, 0.0, 1.2)])
check("Ink, stabilized, two lines", [wave(-0.6, 0.2, 1.0, t0=0.0), wave(-0.5, -0.2, 0.9, t0=2.0)], stab=12)
check("Pencil with holds and tilt",
      [wave(-0.5, 0.0, 0.5, n=30, tilt=True) + [("hold", 0.5), ("hold", 0.7)] +
       [p[:3] + (p[3] + 0.8,) + p[4:] for p in wave(0.0, 0.0, 0.5, n=30, tilt=True)]], preset="Pencil")
check("Tapered", [wave(-0.6, 0.1, 1.1, n=90)], preset="Tapered")
check("Close and Fill", [loop(0.0, 0.0, 0.4)], fill=True)
check("Weld", [wave(-0.6, 0.0, 0.6, n=40, pressure=False), [(0.0, 0.0, 1.0, 3.0)] +
               [(0.0 + 0.01 * i, 0.3 * i / 39, 1.0, 3.0 + 0.01 * i) for i in range(1, 40)]], weld=True)
check("Trim", [wave(-0.6, 0.0, 1.2, n=60, amp=0.0, pressure=False),
               [(0.1, -0.4 + 0.45 * i / 39, 1.0, 5.0 + 0.01 * i) for i in range(40)]], trim=True)
check("Finger", [wave(-0.6, 0.0, 1.2)], touch=True)
check("Size Unit View", [wave(-0.6, 0.0, 1.2)], size_view=True)

# Every line brush that comes with the app, and the settings a line's points or stamps go by, each on its own.
LINE_BRUSHES = [p["name"] for p in wm.draw_presets() if p["mode"] == "FREEHAND"]
assert len(LINE_BRUSHES) >= 12, LINE_BRUSHES


def follows(what, name, low=0.2):
    return {"dynamics": {what: {name: {"on": True, "min": low, "max": 1.0}}}}


SETTINGS = {
    "Wobble Filter": {"wobbleFilter": 40},
    "Wobble Filter, less Expression": {"wobbleFilter": 60, "wobbleExpression": 10},
    "Wobble Filter and Stabilization": {"wobbleFilter": 30, "stabilizeWindow": 15},
    "Direction": follows("size", "direction"),
    "Line Random": follows("size", "line"),
    "Distance once": dict(follows("size", "distance"), distanceLength=8),
    "Distance repeated": dict(follows("opacity", "distance"), distanceLength=5, distanceMode=1),
    "Distance back and forth": dict(follows("size", "distance"), distanceLength=5, distanceMode=2),
    "Pressure on Opacity": follows("opacity", "pressure"),
    "Tilt": follows("size", "tilt"),
    "Post Correction": {"postCorrection": 50},
    "Color Mixing on": {"wetPaint": 1},
    "Watercolor Edge on": {"waterEdge": 1},
    "Color Mixing and Watercolor Edge": {"wetPaint": 1, "waterEdge": 1},
}
for brush in LINE_BRUSHES:
    check("Every brush: " + brush, [wave(-0.6, 0.0, 1.2, tilt=True)], preset=brush)
for name, settings in SETTINGS.items():
    check("Setting: " + name, [wave(-0.6, 0.0, 1.2, tilt=True)], settings=settings)



# --- A stroke drawn on the iPad: the engine's live messages (what the page shows at once) are Open Animate's
# (_oanim.ipad_stroke_add, from the same web/ipad_live code), batch by batch, and at the lift its end tapered.
def ids_in_order(messages):
    """Each message with its pictures' ids numbered by first use (each side counts its own) and no "n"."""
    order = {}

    def key(i):
        return order.setdefault(str(i), len(order))

    out = []
    for m in messages:
        m = dict(m)
        m.pop("n", None)
        m.pop("id", None)
        if "images" in m:
            m["images"] = [dict(im, id=key(im["id"])) for im in m["images"]]
        if "pngs" in m:
            m["pngs"] = {key(k): v for k, v in m["pngs"].items()}
        out.append(m)
    return out


def brush_layers(brush):
    dual = brush.get("dual") or []
    return [brush] + (dual if isinstance(dual, list) else [dual])


def live_check(name, preset="Ink", eraser=False, mode="FREEHAND", zoom=1.5, settings=None, **draw):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    ops.draw.preset_reset(name=preset)
    ops.draw.preset_load(name=preset)
    ops.wm.tool_draw(mode=mode)
    if draw:
        wm.set_draw(**draw)
    brush_set(settings or {})
    w, h = 1600, 900
    context = json.loads(_oanim.ipad_engine_context(w, h))
    assert context.get("setup"), (name, "the iPad can draw", _oanim.ipad_draw_refused())
    _oanim.ipad_images_reset()
    assert _oanim.ipad_stroke_begin(w, h, zoom, eraser) == ""
    rows = [(400 + 8 * i, 450 + 60 * math.sin(i * 0.2), 0.3 + 0.6 * math.sin(i * 0.05), 10.0, -20.0, 1.0 + 0.008 * i)
            for i in range(80)]
    batches = [rows[i:i + 7] for i in range(0, len(rows), 7)]
    pc = []
    for b in batches:
        text = _oanim.ipad_stroke_add(b)
        pc.append(json.loads(text) if text else {})
    _oanim.ipad_stroke_cancel()
    # Brushes with pictures: without them the engine leaves the line to Open Animate, and asks for them by hash.
    wanted = [b["hash"] for b in context["brushes"] if b["hash"] != "round"]
    if wanted:
        answers = engine([dict(context, t="context"), {"t": "down", "eraser": eraser, "zoom": zoom}])
        assert answers[0]["ok"] and answers[0]["want"] == wanted and answers[1].get("local") is False, (name, answers)
    sent = [dict(json.loads(_oanim.ipad_engine_brush(b["name"])), t="brush") for b in context["brushes"]
            if b["hash"] != "round"]
    assert [b["hash"] for b in sent] == wanted and all(b["pictures"] for b in sent), name
    # An eraser cuts the scene's drawings.
    if eraser or mode in ("STROKE_ERASER", "FILL_ERASER", "TRIMMER"):
        sent.append(dict(json.loads(_oanim.ipad_engine_scene()), t="scene"))
    messages = sent + [dict(context, t="context"), {"t": "down", "eraser": eraser, "zoom": zoom}]
    messages += [{"t": "move", "s": [list(r) for r in b]} for b in batches]
    messages.append({"t": "up", "s": []})
    answers = engine(messages)
    assert all(a == {"ok": True} for a in answers[:len(sent)]), (name, answers[:len(sent)])
    answers = answers[len(sent):]
    # A papered brush's paper is asked for with it (its line showed plain until the canvas brought the paper).
    papers = {b["grainName"] for b in brush_layers(context["setup"]["style"]["brush"]) if b.get("grain")}
    assert set(answers[0].pop("want_grains")) >= papers, (name, "its papers asked for", papers)
    assert answers[0] == {"ok": True, "want": []}, (name, answers[0])
    # Local, and with no renderer here (Node has no WebGL) drawn by the page from the live messages.
    assert answers[1].get("local") is True and answers[1].get("render") is False, (name, answers[1])
    web = answers[2:-1]
    assert ids_in_order(web) == ids_in_order(pc), (name, json.dumps(ids_in_order(web))[:600],
                                                    json.dumps(ids_in_order(pc))[:600])
    last = answers[-1]
    assert last.get("t") == "live", (name, last)
    print("web_engine:", name, "live messages match,", len(batches), "batches; lifted:", last.get("kind"))
    return last


live_check("Ink on the iPad")
live_check("Pencil on the iPad", preset="Pencil")
live_check("Fill Pen on the iPad", mode="FILL_PEN")
# Picture tips, sent to the engine once under a hash of what they are.
live_check("6B Pencil (Soft Lead's pictures) on the iPad", preset="6B Pencil")
live_check("Graphite Pencil on the iPad", preset="Graphite Pencil")
# A brush changed on the PC since it was sent: a new hash, so the engine's copy isn't drawn with, and is asked for again.
context = json.loads(_oanim.ipad_engine_context(1600, 900))
assert context["brushes"][0]["hash"] == _oanim.ipad_engine_brush_hash("Graphite Pencil") != "", context["brushes"]
kept = dict(json.loads(_oanim.ipad_engine_brush("Graphite Pencil")), t="brush")
changed_brush = [dict(b, hash="0123456789abcdef") for b in context["brushes"]]
answers = engine([kept, dict(context, t="context", brushes=changed_brush), {"t": "down", "eraser": False, "zoom": 1}])
assert answers[1]["want"] == ["0123456789abcdef"] and answers[2].get("local") is False, answers
# A paper sent isn't asked for again, until it changes.
papered = [{"name": "Charcoal", "hash": json.loads(_oanim.ipad_engine_grain("Charcoal"))["hash"]}]
answers = engine([dict(context, t="context", grains=papered), dict(json.loads(_oanim.ipad_engine_grain("Charcoal")), t="grain"),
                  dict(context, t="context", grains=papered),
                  dict(context, t="context", grains=[dict(papered[0], hash="changed")])])
assert [a.get("want_grains") for a in answers] == [["Charcoal"], None, [], ["Charcoal"]], answers
assert engine([{"t": "brush", "name": "x", "hash": "y", "max_size": 256, "defaults": {}, "pictures": [
    {"w": 2, "h": 2, "rgba": "AAAA"}]}])[0].get("error"), "pixels that don't inflate to the picture's size are refused"


# The same brush sent again with other pictures (changed on the PC: a new hash) is drawn with them, not with the pictures
# it was first sent with (brushes_set_packed kept an engine brush by its name and its bytes, which it has none of).
def other_pictures(brush, hash_):
    """The brush with each picture a wide solid bar, under another hash."""
    w, h = 32, 8
    rgba = base64.b64encode(zlib.compress(bytes([0, 0, 0, 255]) * (w * h))).decode()
    return dict(brush, hash=hash_, pictures=[dict(p, w=w, h=h, rgba=rgba) for p in brush["pictures"]])


def drawn_with(brushes, hash_):
    """A Graphite Pencil stroke's answers, the engine sent `brushes` first and the context naming the brush's `hash_`."""
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    ops.draw.preset_reset(name="Graphite Pencil")
    ops.draw.preset_load(name="Graphite Pencil")
    ops.wm.tool_draw(mode="FREEHAND")
    context = json.loads(_oanim.ipad_engine_context(1600, 900))
    rows = [(400 + 8 * i, 450 + 60 * math.sin(i * 0.2), 0.3 + 0.6 * math.sin(i * 0.05), 10.0, -20.0, 1.0 + 0.008 * i)
            for i in range(80)]
    messages = list(brushes) + [dict(context, t="context", brushes=[dict(b, hash=hash_) for b in context["brushes"]]),
                                {"t": "down", "eraser": False, "zoom": 1.5}]
    messages += [{"t": "move", "s": [list(r) for r in rows[i:i + 7]]} for i in range(0, len(rows), 7)]
    answers = engine(messages + [{"t": "up", "s": []}])[len(brushes):]
    assert answers[1].get("local") is True, answers[1]
    return answers


real = dict(json.loads(_oanim.ipad_engine_brush("Graphite Pencil")), t="brush")
bar = other_pictures(real, "00000000000000aa")
with_real, with_bar = drawn_with([real], real["hash"]), drawn_with([bar], bar["hash"])
assert with_real != with_bar, "the bar's line differs (the test sees the pictures)"
assert drawn_with([real, bar], bar["hash"]) == with_bar, "sent again with other pictures: drawn with them"
print("web_engine: a brush sent again with other pictures draws with them")

for brush in LINE_BRUSHES:
    live_check("Every brush's stamps: " + brush, preset=brush)
for name, settings in SETTINGS.items():
    live_check("Setting's stamps: " + name, settings=settings)

erase = live_check("The Pencil's eraser end", eraser=True)
assert erase["kind"] == "erase" and erase["r"] > 0, erase



# --- An eraser's stroke cut by the engine as it goes: the canvas the page shows is the PC's own as the stroke cuts.
def layer_group(svg, layer_id):
    """What layer_id draws on the canvas: its elements, each marked data-layer="layer_id" on a line of its own (the
    mark taken off, as the engine writes them)."""
    mark = ' data-layer="%s"' % layer_id
    assert 'data-layer-group="%s"' % layer_id not in svg, "a plain layer has no group of its own"
    return "".join(line.replace(mark, "", 1) + chr(10) for line in svg.split(chr(10)) if mark in line)


def lines_and_fill(layer):
    for y in (-0.3, 0.0, 0.3):
        layer.add_curve([(-0.8 + 0.08 * i, y) for i in range(21)], fill=False)
        layer.set_shape_style(layer.shape_count - 1, line_width=0.05, line=(0.1, 0.2, 0.3, 1.0))
    ring = [(0.4 * math.cos(a * math.pi / 12), 0.15 + 0.4 * math.sin(a * math.pi / 12)) for a in range(24)]
    layer.add_curve(ring, closed=True, fill=True)
    layer.set_shape_style(layer.shape_count - 1, fill=(0.9, 0.5, 0.2, 1.0))


def same_drawn(a, b):
    """The same SVG, but for at most three points of the outlines a rounding step apart (.02 of a pixel): the page's
    engine and the app are built by different compilers, and a place halfway between two hundredths goes either way."""
    if a == b:
        return True
    outline = r'(?<= d=")[^"]*'
    lines_a, lines_b = re.findall(outline, a), re.findall(outline, b)
    if re.sub(outline, "", a) != re.sub(outline, "", b) or len(lines_a) != len(lines_b):
        return False
    moved = 0
    for one, other in zip(lines_a, lines_b):
        if re.sub(r"[-\d. ]", "", one) != re.sub(r"[-\d. ]", "", other):
            return False
        one, other = ([(float(x), float(y)) for x, y in re.findall(r"(-?[\d.]+) (-?[\d.]+)", t)] for t in (one, other))
        for here, there in ((one, other), (other, one)):
            known = set(there)
            for p in here:
                if p not in known:
                    moved += 1
                    if min(math.dist(p, q) for q in there) > 0.02:
                        return False
    return moved <= 6


def cut_check(name, preset=None, eraser=False, zoom=1.5, pen=None, content=lines_and_fill, **erase):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    layer = oanim.data.layers.active
    content(layer)
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    ops.wm.tool_draw(mode="FREEHAND")
    if pen:
        # The pen's own erase settings (the Pencil's other end goes by the eraser's).
        wm.set_draw(**pen)
    if preset:
        ops.draw.preset_load(name=preset)
        ops.draw.preset_reset(name=preset)
        wm.set_draw(fill_size=0.06, use_pressure=False, stabilization=0.0, **erase)
    w, h = 1600, 900
    context = json.loads(_oanim.ipad_engine_context(w, h))
    scene = json.loads(_oanim.ipad_engine_scene())
    assert scene.get("layers") == [str(layer.id)], (name, scene.keys())
    before = layer_group(json.loads(_oanim.ipad_canvas(w, h))["svg"], layer.id)
    # Down through the middle of everything, across the lines and the fill.
    rows = [(800 + 40 * math.sin(i * 0.15), 250 + 6 * i, 0.8, 0.0, 0.0, 1.0 + 0.01 * i) for i in range(70)]
    batches = [rows[i:i + 7] for i in range(0, len(rows), 7)]
    assert _oanim.ipad_stroke_begin(w, h, zoom, eraser) == ""
    for b in batches:
        _oanim.ipad_stroke_add(b)
    pc = json.loads(_oanim.ipad_stroke_cut_canvas(w, h))
    _oanim.ipad_stroke_cancel()
    pc_layer = layer_group(pc["svg"], layer.id)
    assert pc_layer != before, (name, "the PC's stroke cuts")
    messages = [dict(scene, t="scene"), dict(context, t="context"), {"t": "down", "eraser": eraser, "zoom": zoom}]
    messages += [{"t": "move", "s": [list(r) for r in b]} for b in batches]
    messages.append({"t": "cut", "w": w, "h": h})
    answers = engine(messages)
    assert answers[0] == {"ok": True} and answers[2].get("local") is True and answers[2]["r"] > 0, (name, answers[:3])
    cut = answers[-1]
    assert cut["cut"] and [x["id"] for x in cut["layers"]] == [str(layer.id)], (name, cut)
    web_layer = cut["layers"][0]["svg"]
    assert same_drawn(web_layer, pc_layer), (name, len(web_layer), len(pc_layer), web_layer[:300], pc_layer[:300])
    print("web_engine:", name, "cut as the PC cuts it,", len(pc_layer), "characters of SVG")


cut_check("The Pencil's eraser end cutting", eraser=True)
cut_check("The Pencil's eraser end cutting, the pen's own erase settings other", eraser=True,
          pen=dict(erase="BOTH", erase_line="WHOLE"))
cut_check("Stroke Eraser, Touched", preset="Stroke Eraser")
cut_check("Stroke Eraser, Whole Line", preset="Stroke Eraser", erase_line="WHOLE")
cut_check("Fill Eraser smoothed", preset="Fill Eraser", stabilize_window=40, wobble_filter=60)
cut_check("Stroke Eraser, Both, Eraser Edge", preset="Stroke Eraser", erase="BOTH", erase_ends="ERASER_EDGE")
cut_check("Stroke Eraser, To Crossings", preset="Stroke Eraser", erase_line="TO_CROSSINGS")
cut_check("Fill Eraser", preset="Fill Eraser")
cut_check("Vector Trimmer", preset="Vector Trimmer")


def one_line(layer):
    layer.add_curve([(-0.3 + 0.06 * i, 0.0) for i in range(11)], fill=False)
    layer.set_shape_style(0, line_width=0.05, line=(0.1, 0.2, 0.3, 1.0))


# Cut to nothing: the layer comes back with nothing in it, so the page empties it (left out, it kept its line).
cut_check("Stroke Eraser, Whole Line, the layer's only line", preset="Stroke Eraser", erase_line="WHOLE",
          content=one_line)



# --- Cuts the engine leaves to Open Animate: To Crossings stopping at other layers' lines (they aren't sent), and a
# stroke on a layer the scene wasn't sent for -----------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
ops.layer.new()
lines_and_fill(oanim.data.layers.active)
ops.wm.tool_draw(mode="FREEHAND")
ops.draw.preset_load(name="Stroke Eraser")
wm.set_draw(fill_size=0.06, use_pressure=False, stabilization=0.0, erase_line="TO_CROSSINGS",
            erase_crossings_all_layers=True)
context = json.loads(_oanim.ipad_engine_context(1600, 900))
scene = json.loads(_oanim.ipad_engine_scene())
answers = engine([dict(scene, t="scene"), dict(context, t="context"), {"t": "down", "eraser": False, "zoom": 1.5}])
assert answers[2].get("local") is False, ("To Crossings at every layer's lines is the PC's", answers)
wm.set_draw(erase_crossings_all_layers=False)
context = json.loads(_oanim.ipad_engine_context(1600, 900))
assert engine([dict(scene, t="scene"), dict(context, t="context"),
               {"t": "down", "eraser": False, "zoom": 1.5}])[2].get("local") is True
# The scene sent for the first layer, the stroke on a second.
first = oanim.data.layers.active
ops.layer.new()
lines_and_fill(oanim.data.layers.active)
context = json.loads(_oanim.ipad_engine_context(1600, 900))
oanim.data.layers.active = first
scene = json.loads(_oanim.ipad_engine_scene())
answers = engine([dict(scene, t="scene"), dict(context, t="context"), {"t": "down", "eraser": False, "zoom": 1.5}])
assert answers[0] == {"ok": True} and answers[2].get("local") is False, ("a scene for another layer", answers)
print("web_engine: cuts left to the PC")


# --- The view a layer at a time (ipad_engine_view_message): the engine puts the PC's document back together from the
# layers sent, sent again only when changed, through a group, a raster layer's tiles and frame changes --------------
VIEW_LEFT_OUT = ("frame_current", "viewport_view", "ui_open", "ui_panel_order", "workspaces", "timeline_search",
                 "timeline_locked", "active_guide")


def pc_document():
    d = json.loads(_oanim.ipad_engine_view())["doc"]["document"]
    for k in VIEW_LEFT_OUT:
        d.pop(k, None)
    return d


def first_difference(a, b, path=""):
    """Where two JSON values first differ, and what each has there."""
    if type(a) is not type(b):
        return path, a, b
    if isinstance(a, dict):
        for k in sorted(set(a) | set(b)):
            if a.get(k) != b.get(k):
                return first_difference(a.get(k), b.get(k), path + "." + k)
    elif isinstance(a, list):
        if len(a) != len(b):
            return path + " (length)", len(a), len(b)
        for i, (x, y) in enumerate(zip(a, b)):
            if x != y:
                return first_difference(x, y, "%s[%d]" % (path, i))
    elif a != b:
        return path, a, b
    return None


def view_message(budget=1 << 30):
    """The view message, with the ids of the layers it sent ("ids"), each one's bytes ("bytes") and all of them as the
    runner takes them ("blob_b64", given to the engine first as the page gives the binary message after it)."""
    text, blob, more = _oanim.ipad_engine_view_message(1600, 900, budget)
    m = json.loads(text)
    assert bool(m.get("more")) == more, (m.get("more"), more)
    m["ids"], m["bytes"], at = [], {}, 0
    for i, size in m.get("blob", []):
        m["ids"].append(str(i))
        m["bytes"][str(i)] = blob[at:at + size]
        at += size
    assert at == len(blob), (at, len(blob))
    m["blob_b64"] = base64.b64encode(blob).decode()
    return m


def as_view(m, **more):
    """A view message as the engine takes it."""
    return dict({k: v for k, v in m.items() if k not in ("ids", "bytes")}, t="view", **more)


ops.wm.read_homefile(confirmed="1")
ops.layer.new()
lines_and_fill(oanim.data.layers.active)
drawn = oanim.data.layers.active.id
ops.layer.new()
lines_and_fill(oanim.data.layers.active)
assert ops.layer.group() == {"FINISHED"}
group = oanim.data.layers.active.id
assert ops.layer.new_raster() == {"FINISHED"}
raster = oanim.data.layers.active.id
_oanim.layer_raster_fill(raster, -300, -200, 300, 200, 0.2, 0.6, 0.9, 1.0)
_oanim.ipad_view_reset()
first = view_message()
assert first["t"] == "view" and "shell" in first, first.keys()
ids = set(int(k) for k in first["ids"])
assert {drawn, group, raster} <= ids, (ids, drawn, group, raster)
tiles = set(first["raster"])
assert tiles and all(k.startswith("raster/%d/" % raster) for k in tiles), tiles
assert first["frame"] == 0 and len(first["to_canvas"]) == 6
# Nothing changed: no layers, tiles or shell again.
again = view_message()
assert not again["ids"] and "raster" not in again and "shell" not in again, again.keys()
views = [first]
pcs = [pc_document()]
# One layer's points moved: only it.
oanim.data.layers.active = next(l for l in oanim.data.layers.all() if l.id == drawn)
assert ops.mesh.select_all() == {"FINISHED"}
assert ops.mesh.translate(move_x="0.1", move_y="-0.05") == {"FINISHED"}
moved = view_message()
assert moved["ids"] == [str(drawn)], moved["ids"]
assert "raster" not in moved
views.append(moved)
pcs.append(pc_document())
# A tile painted: only that tile, and the layer listing it.
_oanim.layer_raster_fill(raster, 0, 0, 40, 40, 0.9, 0.1, 0.1, 1.0)
painted = view_message()
assert painted["ids"] == [str(raster)], painted["ids"]
assert 0 < len(painted["raster"]) < len(tiles), (len(painted["raster"]), len(tiles))
views.append(painted)
pcs.append(pc_document())
# Another frame: only the frame (the engine works it out there).
oanim.data.document.frame_current = 4
framed = view_message()
assert framed["frame"] == 4 and not framed["ids"] and "shell" not in framed, framed.keys()
views.append(framed)
pcs.append(pc_document())
# A layer moved down the stack: the tree alone changes (the layers are put in again in its order).
oanim.data.layers.active = next(l for l in oanim.data.layers.all() if l.id == raster)
assert ops.layer.move_down() == {"FINISHED"}
lowered = view_message()
assert lowered["tree"] != painted["tree"] and not lowered.get("raster"), lowered["tree"]
views.append(lowered)
pcs.append(pc_document())
# A layer deleted: the tree no longer names it, and the engine lets it go.
oanim.data.document.frame_current = 0
oanim.data.layers.active = next(l for l in oanim.data.layers.all() if l.id == drawn)
assert ops.layer.delete() == {"FINISHED"}
gone = view_message()


def tree_ids(tree):
    return [i for item in tree for i in [item[0]] + (tree_ids(item[1]) if len(item) > 1 else [])]


assert drawn not in tree_ids(gone["tree"]) and group in tree_ids(gone["tree"]) and not gone["ids"], gone
views.append(gone)
pcs.append(pc_document())
messages = []
for v in views:
    messages += [as_view(v), {"t": "view_doc"}]
answers = engine(messages)
for k, pc in enumerate(pcs):
    assert answers[2 * k].get("ok") is True, (k, answers[2 * k])
    web = answers[2 * k + 1]["doc"]["document"]
    assert web["frame_current"] == views[k]["frame"], (k, web["frame_current"])
    for key in VIEW_LEFT_OUT:
        web.pop(key, None)
    # A raster layer's session and its tiles' serials are each run's own (the tiles are read from what was sent).
    for d in (web, pc):
        for l in d["layers"]:
            if "raster" in l:
                l["raster"].pop("session", None)
                l["raster"]["tiles"] = [t[:2] for t in l["raster"]["tiles"]]
    assert web == pc, (k, first_difference(pc, web))
# A tree naming a layer the engine wasn't sent: it asks for everything again, and keeps what it showed.
lost = as_view(view_message())
lost["tree"] = lost["tree"] + [[987654]]
answers = engine([as_view(first), lost, {"t": "view_doc"}])
assert answers[1] == {"ok": False, "waiting": 1, "want_brushes": []}, answers[1]
assert "doc" in answers[2]
# The brushes a view names that the engine hasn't: asked for by hash (Round never).
answer = engine([as_view(framed, brushes=[{"name": "Somebrush", "hash": "00ff00ff00ff00ff"},
                                                  {"name": "Ink", "hash": "round"}])])[0]
assert answer["want_brushes"] == ["00ff00ff00ff00ff"], answer
print("web_engine: the view a layer at a time")


# --- A big view in parts: the active layer first, each part within the budget, the engine putting the document
# together once every layer is in; layers the page kept named by hash, never a raster layer -------------------------
ops.wm.read_homefile(confirmed="1")
made = []
for i in range(5):
    ops.layer.new()
    lines_and_fill(oanim.data.layers.active)
    made.append(oanim.data.layers.active.id)
assert ops.layer.new_raster() == {"FINISHED"}
raster = oanim.data.layers.active.id
_oanim.layer_raster_fill(raster, -100, -100, 100, 100, 0.2, 0.6, 0.9, 1.0)
oanim.data.layers.active = next(l for l in oanim.data.layers.all() if l.id == made[2])
_oanim.ipad_view_reset()
parts = []
while True:
    parts.append(view_message(budget=1))
    if not parts[-1].get("more"):
        break
count = len(list(oanim.data.layers.all()))
assert len(parts) == count, (len(parts), count)
assert all(len(p["ids"]) == 1 for p in parts), [p["ids"] for p in parts]
assert parts[0]["ids"] == [str(made[2])], "the active layer goes first"
assert "shell" in parts[0] and all("shell" not in p for p in parts[1:])
hashes = {}
for p in parts:
    hashes.update(p.get("hashes", {}))
assert str(raster) not in hashes and len(hashes) == count - 1, hashes
pc = pc_document()
answers = engine([as_view(p) for p in parts] + [{"t": "view_doc"}])
assert [a.get("waiting") for a in answers[:-2]] == list(range(count - 1, 0, -1)), answers[:-2]
assert answers[-2].get("ok") is True, answers[-2]
web = answers[-1]["doc"]["document"]
# Parts of a view while another is shown (its layers' ids the same): it waits for the last, never mixing the two.
mixed = engine([as_view(p) for p in parts] + [as_view(p) for p in parts[:2]] + [{"t": "view_doc"}])
assert [a.get("ok") for a in mixed[-3:-1]] == [False, False] and mixed[-3]["waiting"] == 0, mixed[-3:-1]
for key in VIEW_LEFT_OUT:
    web.pop(key, None)
for d in (web, pc):
    for l in d["layers"]:
        if "raster" in l:
            l["raster"].pop("session", None)
            l["raster"]["tiles"] = [t[:2] for t in l["raster"]["tiles"]]
assert web == pc, first_difference(pc, web)
# A page that kept three of them: those named by hash alone, the rest (and the raster layer, whatever it says) sent.
texts = {}
for p in parts:
    texts.update(p["bytes"])
kept = {k: hashes[k] for k in list(hashes)[:3]}
_oanim.ipad_view_reset()
_oanim.ipad_view_have(list(kept.values()))
again = view_message()
assert again.get("stored") == kept, (again.get("stored"), kept)
assert set(again["ids"]) == set(texts) - set(kept), (sorted(again["ids"]), sorted(kept))
# As the page does: the kept layers' bytes put after those sent, then the same document.
blob = base64.b64decode(again["blob_b64"])
for k in kept:
    again["blob"].append([int(k), len(texts[k])])
    blob += texts[k]
again["blob_b64"] = base64.b64encode(blob).decode()
answers = engine([as_view(again), {"t": "view_doc"}])
assert answers[0].get("ok") is True, answers[0]
web = answers[1]["doc"]["document"]
for key in VIEW_LEFT_OUT:
    web.pop(key, None)
for l in web["layers"]:
    if "raster" in l:
        l["raster"].pop("session", None)
        l["raster"]["tiles"] = [t[:2] for t in l["raster"]["tiles"]]
assert web == pc, first_difference(pc, web)
print("web_engine: a view in parts, layers kept by the page")


# --- Raster layers by the view: the level whose pixels are no bigger than the screen's, only the tiles on screen (and
# a margin), a pan sending only the tiles new to it, the engine letting go of the rest ---------------------------------
ops.wm.read_homefile(confirmed="1")
assert ops.layer.new_raster() == {"FINISHED"}
raster = oanim.data.layers.active.id
_oanim.layer_raster_fill(raster, -1536, -1024, 1536, 1024, 0.2, 0.6, 0.9, 1.0)
base = _oanim.layer_raster_tiles(raster)
assert len(base) == 96, len(base)


def raster_of(doc):
    return next(l for l in doc["layers"] if l.get("id") == raster)["raster"]


def raster_view(rect, scale):
    _oanim.ipad_view_rect(*rect, scale)
    return view_message()


# The layer painted on goes at full size, zoomed out too: the page paints on what it is sent.
_oanim.ipad_view_reset()
key = _oanim.ipad_canvas_key()
painted = raster_view((0, 0, 1600, 900), 0.25)
assert len(painted["raster"]) == 96, len(painted["raster"])
# Another picked: a smaller copy, sent as the active layer changes.
assert ops.layer.new() == {"FINISHED"}
other = _oanim.ipad_canvas_key()
oanim.data.layers.active = next(l for l in oanim.data.layers.all() if l.id == raster)
assert _oanim.ipad_canvas_key() != other, "picking a layer sends the view again"
oanim.data.layers.active = next(l for l in oanim.data.layers.all() if l.id != raster)
_oanim.ipad_view_reset()
far = raster_view((0, 0, 1600, 900), 0.25)
answers = engine([as_view(far), {"t": "view_doc"}])
assert answers[0].get("ok") is True, answers[0]
seen = raster_of(answers[1]["doc"]["document"])
full = raster_of(pc_document())
ratio = seen["pixel_size"] / full["pixel_size"]
assert abs(ratio - 4) < 1e-5, ("zoomed out to a quarter: a pixel of 4 by 4", ratio)
# Tiles -6..5 by -4..3 at level 2: -2..1 by -1..0.
assert len(seen["tiles"]) == len(far["raster"]) == 8, (len(seen["tiles"]), len(far["raster"]))
# Zoomed in on the middle: the layer's own tiles, only those on screen.
zoomed = raster_view((700, 350, 900, 550), 8.0)
assert zoomed["ids"] == [str(raster)] and 0 < len(zoomed["raster"]) <= 16, (zoomed["ids"], len(zoomed.get("raster", {})))
# A small pan: nothing new. A bigger one: only the tiles it brings in.
assert not raster_view((705, 352, 905, 552), 8.0)["ids"]
panned = raster_view((900, 350, 1100, 550), 8.0)
answers = engine([as_view(far), as_view(zoomed), as_view(panned), {"t": "view_doc"}])
assert all(a.get("ok") is True for a in answers[:3]), answers[:3]
seen = raster_of(answers[3]["doc"]["document"])
assert abs(seen["pixel_size"] / full["pixel_size"] - 1) < 1e-6, (seen["pixel_size"], full["pixel_size"])
assert 0 < len(panned["raster"]) < len(seen["tiles"]), (len(panned["raster"]), len(seen["tiles"]))
held = set((t[0], t[1]) for t in seen["tiles"])
assert held <= set((t[0], t[1]) for t in full["tiles"]), "a level 0 tile is the layer's own"
assert answers[3]["raster_entries"] == len(held), ("the engine keeps only the tiles shown", answers[3]["raster_entries"])
_oanim.ipad_view_rect(0, 0, 0, 0, 0)
print("web_engine: raster layers by the view")
# A media layer's picture: kept by its file, what it can't take refused.
import zlib, base64
px = base64.b64encode(zlib.compress(bytes([10, 20, 30, 255] * 4))).decode()
answers = engine([{"t": "media", "file": "C:/clip.png", "w": 2, "h": 2, "rgba": px},
                  {"t": "media", "file": "C:/clip.png", "w": 3, "h": 2, "rgba": px},
                  {"t": "media", "file": "", "w": 2, "h": 2, "rgba": px}])
assert answers[0] == {"ok": True} and "error" in answers[1] and "error" in answers[2], answers



# --- A stroke shown finished before the PC's answer (the iPad render plan's stage 3): lifted, the engine's view has
# the line the PC's stroke makes, or the cut it makes; the PC refusing takes it out again, and the PC sending the layer
# again leaves nothing to take out --------------------------------------------------------------------------------------
def view_layer(doc, layer_id):
    """Layer layer_id in a document as the file writes it (the engine's view_doc, the PC's ipad_engine_view)."""
    doc = doc.get("document", doc)
    for l in doc["layers"]:
        if l["id"] == layer_id:
            return l
        if "children" in l:
            found = view_layer(l, layer_id)
            if found:
                return found
    return None


def predict_check(name, preset, eraser=False, **draw):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    layer = oanim.data.layers.active
    lines_and_fill(layer)
    # (A step, as every edit in the app makes: the lines get their stamps' seeds.)
    ops.layer.mirror_x_set(on="1")
    ops.layer.mirror_x_set(on="0")
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    ops.wm.tool_draw(mode="FREEHAND")
    ops.draw.preset_reset(name=preset)
    ops.draw.preset_load(name=preset)
    if draw:
        wm.set_draw(**draw)
    w, h = 1600, 900
    _oanim.ipad_view_reset()
    before = view_message()
    context = json.loads(_oanim.ipad_engine_context(w, h))
    scene = json.loads(_oanim.ipad_engine_scene())
    brushes = [dict(json.loads(_oanim.ipad_engine_brush(b["name"])), t="brush") for b in context["brushes"]
               if b["hash"] != "round"]
    rows = [(800 + 40 * math.sin(i * 0.15), 250 + 6 * i, 0.8, 0.0, 0.0, 1.0 + 0.01 * i) for i in range(70)]
    batches = [rows[i:i + 7] for i in range(0, len(rows), 7)]
    # The PC's stroke.
    assert _oanim.ipad_stroke_begin(w, h, 1.5, eraser) == ""
    for b in batches:
        _oanim.ipad_stroke_add(b)
    assert _oanim.ipad_stroke_end() != "", name
    pc = view_layer(json.loads(_oanim.ipad_engine_view())["doc"], layer.id)
    after = view_message()
    assert after["ids"] == [str(layer.id)], (name, after["ids"])
    stroke = [dict(scene, t="scene"), dict(context, t="context"), {"t": "down", "eraser": eraser, "zoom": 1.5}]
    stroke += [{"t": "move", "s": [list(r) for r in b], "quiet": True} for b in batches]
    stroke.append({"t": "up", "s": [], "quiet": True})
    answers = engine(brushes + [as_view(before), {"t": "view_doc"}] + stroke +
                     [{"t": "view_doc"}, {"t": "unpredict"}, {"t": "view_doc"}])
    answers = answers[len(brushes):]
    assert answers[0].get("ok") is True, (name, answers[0])
    was = view_layer(answers[1]["doc"], layer.id)
    assert answers[4].get("local") is True, (name, answers[4])
    assert all(a == {"n": a.get("n")} for a in answers[5:5 + len(batches) + 1]), (name, "quiet: no live messages")
    shown = view_layer(answers[-3]["doc"], layer.id)
    off = []
    # A cut's new ends are drawn as the PC's (the SVG checks above), but some keep their handles' Aligned, which the
    # PC's let go of: it says how a handle drag moves the other, not how the line is drawn, and the PC's layer that
    # comes after has the PC's.
    left_out = ("id", "next_id", "aligned") if eraser or preset in ("Stroke Eraser",) else ("id", "next_id")

    def compared(v):
        if isinstance(v, dict):
            return {k: compared(x) for k, x in v.items() if k not in left_out}
        return [compared(x) for x in v] if isinstance(v, list) else v
    assert near(compared(shown["drawing"]), compared(pc["drawing"]), off), (
        name, "shown as the PC makes it", str(first_difference(compared(shown["drawing"]), compared(pc["drawing"]))))
    assert shown["drawing"] != was["drawing"], name
    assert view_layer(answers[-1]["doc"], layer.id)["drawing"] == was["drawing"], (name, "refused: taken out")
    # The PC's layer came before a refusal (of a later stroke): it stays.
    answers = engine(brushes + [as_view(before)] + stroke + [as_view(after), {"t": "unpredict"}, {"t": "view_doc"}])
    kept = view_layer(answers[-1]["doc"], layer.id)
    assert kept["drawing"] == pc["drawing"], (name, "the PC's layer stays")
    print("web_engine:", name, "shown finished as the PC makes it;", len(off), "numbers a float step off")


predict_check("A line shown finished", "Ink")
predict_check("A brushed line shown finished", "Graphite Pencil")
predict_check("An eraser's cut shown finished", "Ink", eraser=True)
predict_check("A Stroke Eraser's cut shown finished", "Stroke Eraser", fill_size=0.06, use_pressure=False,
              stabilization=0.0)


# --- The iPad owns its strokes until the PC's layers have them: drawn quickly, the PC's layer can come a stroke behind
# (it had the first, not the second); the second goes on it again, the view showing both. A refused one goes alone ------
def own_check(name, second_eraser=False):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    layer = oanim.data.layers.active
    lines_and_fill(layer)
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    ops.wm.tool_draw(mode="FREEHAND")
    w, h = 1600, 900
    _oanim.ipad_view_reset()
    before = view_message()
    context = json.loads(_oanim.ipad_engine_context(w, h))
    scene = json.loads(_oanim.ipad_engine_scene())
    first = [(760 + 40 * math.sin(i * 0.15), 250 + 6 * i, 0.8, 0.0, 0.0, 1.0 + 0.01 * i) for i in range(70)]
    second = [(600 + 7 * i, 420 + 20 * math.sin(i * 0.1), 0.8, 0.0, 0.0, 3.0 + 0.01 * i) for i in range(60)]
    views, scenes, pcs = [], [], []
    cut_pc = None
    for rows, eraser in ((first, False), (second, second_eraser)):
        assert _oanim.ipad_stroke_begin(w, h, 1.5, eraser) == ""
        for i in range(0, len(rows), 7):
            _oanim.ipad_stroke_add(rows[i:i + 7])
        if eraser:
            cut_pc = layer_group(json.loads(_oanim.ipad_stroke_cut_canvas(w, h))["svg"], layer.id)
        assert _oanim.ipad_stroke_end() != "", name
        pcs.append(view_layer(json.loads(_oanim.ipad_engine_view())["doc"], layer.id))
        views.append(view_message())
        scenes.append(json.loads(_oanim.ipad_engine_scene()))

    def stroke(sid, rows, eraser):
        out = [{"t": "down", "eraser": eraser, "zoom": 1.5}]
        out += [{"t": "move", "s": [list(r) for r in rows[i:i + 7]], "quiet": True} for i in range(0, len(rows), 7)]
        return out + [{"t": "up", "s": [], "quiet": True, "id": sid}]

    begin = [as_view(before), dict(scene, t="scene"), dict(context, t="context")]
    both = stroke("1", first, False) + stroke("2", second, second_eraser)
    left_out = ("id", "next_id", "aligned") if second_eraser else ("id", "next_id")

    def compared(v):
        if isinstance(v, dict):
            return {k: compared(x) for k, x in v.items() if k not in left_out}
        return [compared(x) for x in v] if isinstance(v, list) else v

    def like(doc, pc, what):
        shown = view_layer(doc, layer.id)["drawing"]
        assert near(compared(shown), compared(pc["drawing"]), []), (
            name, what, str(first_difference(compared(shown), compared(pc["drawing"]))))

    # The PC's layer with the first stroke comes (and its scene), the second still its own: both shown.
    answers = engine(begin + both + [
        as_view(views[0], pending=["2"]), {"t": "view_doc"},
        dict(scenes[0], t="scene", pending=["2"]), {"t": "view_doc"},
        as_view(views[1], pending=[]), {"t": "view_doc"}])
    like(answers[-5]["doc"], pcs[1], "a stroke behind: the second put on again")
    like(answers[-3]["doc"], pcs[1], "the scene a stroke behind: the view as it was")
    assert view_layer(answers[-1]["doc"], layer.id)["drawing"] == pcs[1]["drawing"], (name, "the PC's, both in")
    # The page's old way (no "pending"): the PC's layer as it is.
    answers = engine(begin + both + [as_view(views[0]), {"t": "view_doc"}])
    assert view_layer(answers[-1]["doc"], layer.id)["drawing"] == pcs[0]["drawing"], name
    # The second refused while the first is still the iPad's: the first stays, the second goes.
    answers = engine(begin + both + [{"t": "unpredict", "id": "2"}, {"t": "view_doc"},
                                     as_view(views[0], pending=[]), {"t": "unpredict", "id": "1"}, {"t": "view_doc"}])
    like(answers[-4]["doc"], pcs[0], "the second refused")
    assert view_layer(answers[-1]["doc"], layer.id)["drawing"] == pcs[0]["drawing"], (name, "a stroke it has stays")
    # An eraser after the PC's scene came a stroke behind cuts the first stroke too (the scene had it put on again).
    if second_eraser:
        answers = engine(begin + stroke("1", first, False) + [dict(scene, t="scene", pending=["1"])] +
                         stroke("2", second, True) + [{"t": "view_doc"}])
        like(answers[-1]["doc"], pcs[1], "cut from a scene a stroke behind")
        # And the cut shown while it is drawn, worked out on the scene: the first stroke cut too, as the PC cuts it.
        answers = engine(begin + stroke("1", first, False) + [dict(scene, t="scene", pending=["1"])] +
                         stroke("2", second, True)[:-1] + [{"t": "cut", "w": w, "h": h}])
        cut = answers[-1]
        assert cut.get("cut") and cut["layers"][0]["svg"] == cut_pc, (name, "the cut so far, from a scene a stroke behind")
    print("web_engine:", name)


own_check("Two lines drawn quickly")
own_check("A line and an eraser drawn quickly", second_eraser=True)


# --- Mirror X: a line and an eraser's cut are shown on both sides, on the layer itself or on its other side's layer, as
# the PC makes them; quickly drawn ones too, with the PC's layers a stroke behind ----------------------------------------
def mirror_check(name, sided):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    layer = oanim.data.layers.active
    lines_and_fill(layer)
    # Turned and moved, so its axis is not the canvas's.
    layer.location_x, layer.location_y = 0.15, 0.05
    layer.rotation = 12.0
    ids = [layer.id]
    if sided:
        layer.name = "Ear_L"
        ops.layer.new()
        other = oanim.data.layers.active
        lines_and_fill(other)
        other.name = "Ear_R"
        other.location_x = -0.3
        ids.append(other.id)
        oanim.data.layers.active = layer
    if not layer.mirror_x:
        assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    ops.wm.tool_draw(mode="FREEHAND")
    w, h = 1600, 900
    _oanim.ipad_view_reset()
    before = view_message()
    context = json.loads(_oanim.ipad_engine_context(w, h))
    scene = json.loads(_oanim.ipad_engine_scene())
    assert len(context["mirror"]) == 6 and scene["reached"] == [str(i) for i in ids], (name, scene.get("reached"))
    line = [(900 + 4 * i, 300 + 60 * math.sin(i * 0.1), 0.8, 0.0, 0.0, 1.0 + 0.01 * i) for i in range(70)]
    cut = [(1050 + 20 * math.sin(i * 0.15), 200 + 7 * i, 0.8, 0.0, 0.0, 3.0 + 0.01 * i) for i in range(70)]
    pcs, views, cut_pc = [], [], None
    for rows, eraser in ((line, False), (cut, True)):
        assert _oanim.ipad_stroke_begin(w, h, 1.5, eraser) == ""
        for i in range(0, len(rows), 7):
            _oanim.ipad_stroke_add(rows[i:i + 7])
        if eraser:
            svg = json.loads(_oanim.ipad_stroke_cut_canvas(w, h))["svg"]
            cut_pc = {str(i): layer_group(svg, i) for i in ids}
        assert _oanim.ipad_stroke_end() != "", name
        doc = json.loads(_oanim.ipad_engine_view())["doc"]
        pcs.append([view_layer(doc, i)["drawing"] for i in ids])
        views.append(view_message())
    left_out = ("id", "next_id", "aligned")

    def compared(v):
        if isinstance(v, dict):
            return {k: compared(x) for k, x in v.items() if k not in left_out}
        return [compared(x) for x in v] if isinstance(v, list) else v

    def like(doc, pc, what):
        for i, want in zip(ids, pc):
            got = view_layer(doc, i)["drawing"]
            assert near(compared(got), compared(want), []), (
                name, what, i, str(first_difference(compared(got), compared(want))))

    def stroke(sid, rows, eraser):
        out = [{"t": "down", "eraser": eraser, "zoom": 1.5}]
        out += [{"t": "move", "s": [list(r) for r in rows[i:i + 7]], "quiet": True} for i in range(0, len(rows), 7)]
        return out + [{"t": "up", "s": [], "quiet": True, "id": sid}]

    begin = [as_view(before), dict(scene, t="scene"), dict(context, t="context")]
    drawn, erased = stroke("1", line, False), stroke("2", cut, True)
    answers = engine(begin + drawn + [{"t": "view_doc"}] + erased[:-1] + [{"t": "cut", "w": w, "h": h}, erased[-1],
                     {"t": "view_doc"}, as_view(views[0], pending=["2"]), {"t": "view_doc"},
                     as_view(views[1], pending=[]), {"t": "view_doc"}])
    like(answers[len(begin) + len(drawn)]["doc"], pcs[0], "the line on both sides")
    shown_cut = next(a for a in answers if "cut" in a)
    cut_web = {x["id"]: x["svg"] for x in shown_cut["layers"]}
    assert cut_web.keys() == cut_pc.keys() and all(same_drawn(cut_web[i], cut_pc[i]) for i in cut_pc), (
        name, "the cut as it goes")
    like(answers[-5]["doc"], pcs[1], "the cut on both sides")
    like(answers[-3]["doc"], pcs[1], "the PC's layers a stroke behind")
    assert [view_layer(answers[-1]["doc"], i)["drawing"] for i in ids] == pcs[1], (name, "the PC's, both in")
    # Refused: both sides as they were.
    first = [view_layer(engine(begin + [{"t": "view_doc"}])[-1]["doc"], i)["drawing"] for i in ids]
    answers = engine(begin + drawn + [{"t": "unpredict", "id": "1"}, {"t": "view_doc"}])
    assert [view_layer(answers[-1]["doc"], i)["drawing"] for i in ids] == first, (name, "refused")
    print("web_engine:", name)


mirror_check("Mirror X on one layer", False)
mirror_check("Mirror X on the other side's layer", True)


# --- Follow Guides: along the guides of each kind as the PC's stroke goes, an eraser's too; switched on the iPad before
# the PC has it; a dot, which picks no way, stays a dot ----------------------------------------------------------------
def guide_check(name, kind, points, start, way, eraser=False, short=False):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    layer = oanim.data.layers.active
    lines_and_fill(layer)
    layer.location_x, layer.rotation = 0.1, 9.0
    assert ops.guide.add(type=kind, points=" ".join("%r %r" % p for p in points)) == {"FINISHED"}
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    ops.wm.tool_draw(mode="FREEHAND")
    w, h, zoom = 1600, 900, 1.5
    contexts = {}
    for on in (False, True):
        wm.set_draw(follow_guides=on)
        contexts[on] = json.loads(_oanim.ipad_engine_context(w, h))
        assert contexts[on]["follow_guides"] is on and len(contexts[on]["guides"]) == 1, name
    assert any(i["id"] == "follow_guides" and i["on"] for i in json.loads(_oanim.draw_header())["left"]), name
    _oanim.ipad_view_reset()
    before, scene = view_message(), json.loads(_oanim.ipad_engine_scene())
    n = 2 if short else 60
    # Roughly along `way`, never quite.
    rows = [(start[0] + 6 * i * way[0] - 5 * math.sin(i / 3) * way[1],
             start[1] + 6 * i * way[1] + 5 * math.sin(i / 3) * way[0], 0.8, 0.0, 0.0, 1.0 + 0.01 * i) for i in range(n)]
    batches = [rows[i:i + 7] for i in range(0, len(rows), 7)]
    assert _oanim.ipad_stroke_begin(w, h, zoom, eraser) == ""
    for b in batches:
        _oanim.ipad_stroke_add(b)
    assert _oanim.ipad_stroke_end() != "", name
    pc = view_layer(json.loads(_oanim.ipad_engine_view())["doc"], layer.id)["drawing"]

    def lifted(context, *more):
        answers = engine([as_view(before), dict(scene, t="scene"), dict(context, t="context"), *more,
                          {"t": "down", "eraser": eraser, "zoom": zoom}] +
                         [{"t": "move", "s": [list(r) for r in b], "quiet": True} for b in batches] +
                         [{"t": "up", "s": [], "quiet": True, "id": "1"}, {"t": "view_doc"}])
        ways = [a["way"] for a in answers if "way" in a]
        return view_layer(answers[-1]["doc"], layer.id)["drawing"], ways[-1] if ways else None

    def compared(v):
        if isinstance(v, dict):
            return {k: compared(x) for k, x in v.items() if k not in ("id", "next_id", "aligned")}
        return [compared(x) for x in v] if isinstance(v, list) else v
    shown, along = lifted(contexts[True])
    assert near(compared(shown), compared(pc), []), (name, str(first_difference(compared(shown), compared(pc))))
    assert (along is None) == short, (name, along)
    if not short:
        assert abs(along[2] * way[1] - along[3] * way[0]) < 0.05, (name, "the way it heads", along, way)
    # Switched here, before the PC's context says so.
    assert lifted(contexts[False], {"t": "own", "values": {}, "follow_guides": True}) == (shown, along), name
    off, none = lifted(contexts[True], {"t": "own", "values": {}, "follow_guides": False})
    assert none is None and (short or off != shown), name
    print("web_engine:", name)


# Canvas pixels are 450 a document unit, the middle (800, 450), y down.
turned = (math.cos(0.3), math.sin(0.3))
guide_check("Follow Guides along a grid", "GRID", [(0.0, 0.0), (0.1 * turned[0], 0.1 * turned[1])], (600, 500),
            (turned[0], -turned[1]))
guide_check("Follow Guides toward a vanishing point", "PERSPECTIVE", [(0.9, 0.5), (-0.9, 0.5)], (500, 675),
            (705 / math.hypot(705, 450), -450 / math.hypot(705, 450)))
guide_check("Follow Guides on a Line guide", "LINE", [(-0.8, -0.2), (0.8, -0.2)], (500, 545), (1.0, 0.0))
guide_check("Follow Guides, an eraser", "GRID", [(0.0, 0.0), (0.1, 0.0)], (700, 250), (0.0, 1.0), eraser=True)
guide_check("Follow Guides, a dot", "GRID", [(0.0, 0.0), (0.1, 0.0)], (600, 500), (1.0, 0.0), short=True)


# --- Undo and Redo of strokes on the iPad (the iPad render plan's stage 4): the engine puts a stroke's layers back at
# once, before the PC has even made it, and keeps them so while the PC's layers come without its undo; the PC's layer
# after its own undo is the same; Redo puts the stroke back; a refused undo goes, the stroke shown again ------------------
def undo_check(name, eraser=False):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    layer = oanim.data.layers.active
    lines_and_fill(layer)
    ops.draw.preset_reset(name="Ink")
    ops.draw.preset_load(name="Ink")
    ops.wm.tool_draw(mode="FREEHAND")
    w, h = 1600, 900
    _oanim.ipad_view_reset()
    before = view_message()
    context = json.loads(_oanim.ipad_engine_context(w, h))
    scene = json.loads(_oanim.ipad_engine_scene())
    first = [(760 + 40 * math.sin(i * 0.15), 250 + 6 * i, 0.8, 0.0, 0.0, 1.0 + 0.01 * i) for i in range(70)]
    second = [(600 + 7 * i, 420 + 20 * math.sin(i * 0.1), 0.8, 0.0, 0.0, 3.0 + 0.01 * i) for i in range(60)]
    views, pcs = [], []
    for rows, cut in ((first, False), (second, eraser)):
        assert _oanim.ipad_stroke_begin(w, h, 1.5, cut) == ""
        for i in range(0, len(rows), 7):
            _oanim.ipad_stroke_add(rows[i:i + 7])
        assert _oanim.ipad_stroke_end() != "", name
        pcs.append(view_layer(json.loads(_oanim.ipad_engine_view())["doc"], layer.id))
        views.append(view_message())
    # The PC's own undo of the second, and its redo.
    assert ops.ed.undo() == {"FINISHED"}
    undone = view_message()
    assert ops.ed.redo() == {"FINISHED"}
    redone = view_message()

    def stroke(sid, rows, cut):
        out = [{"t": "down", "eraser": cut, "zoom": 1.5}]
        out += [{"t": "move", "s": [list(r) for r in rows[i:i + 7]], "quiet": True} for i in range(0, len(rows), 7)]
        return out + [{"t": "up", "s": [], "quiet": True, "id": sid}]

    left_out = ("id", "next_id", "aligned") if eraser else ("id", "next_id")

    def compared(v):
        if isinstance(v, dict):
            return {k: compared(x) for k, x in v.items() if k not in left_out}
        return [compared(x) for x in v] if isinstance(v, list) else v

    def like(answer, pc, what):
        shown = view_layer(answer["doc"], layer.id)["drawing"]
        assert near(compared(shown), compared(pc["drawing"]), []), (
            name, what, str(first_difference(compared(shown), compared(pc["drawing"]))))

    begin = [as_view(before), dict(scene, t="scene"), dict(context, t="context")]
    both = stroke("1", first, False) + stroke("2", second, eraser)
    look = {"t": "view_doc"}
    # Undone before the PC made either: the first alone at once; the PC's layer with both (its undo not yet done) keeps
    # it so; the PC's after its undo, the same; redone, both again, and the PC's after its redo.
    answers = engine(begin + both + [
        {"t": "undo", "stroke": "2", "id": "u1"}, look,
        as_view(views[1], pending=["u1"]), look,
        as_view(undone, pending=[]), look,
        {"t": "redo", "stroke": "2", "id": "u2"}, look,
        as_view(undone, pending=["u2"]), look,
        as_view(redone, pending=[]), look])
    assert answers[-12] == {"ok": True}, (name, answers[-12])
    like(answers[-11], pcs[0], "undone at once")
    like(answers[-9], pcs[0], "the PC's layer before its undo: still undone")
    assert view_layer(answers[-7]["doc"], layer.id)["drawing"] == pcs[0]["drawing"], (name, "the PC's after its undo")
    assert answers[-6] == {"ok": True}, (name, answers[-6])
    like(answers[-5], pcs[1], "redone at once")
    like(answers[-3], pcs[1], "the PC's layer before its redo: still redone")
    assert view_layer(answers[-1]["doc"], layer.id)["drawing"] == pcs[1]["drawing"], (name, "the PC's after its redo")
    # Undone twice, the first too: the layer as before both.
    answers = engine(begin + both + [{"t": "undo", "stroke": "2", "id": "u1"}, {"t": "undo", "stroke": "1", "id": "u2"},
                                     look])
    assert view_layer(answers[-1]["doc"], layer.id)["drawing"] == view_layer(
        engine([as_view(before), look])[-1]["doc"], layer.id)["drawing"], (name, "both undone")
    # The PC refused the undo: the stroke shown again.
    answers = engine(begin + both + [{"t": "undo", "stroke": "2", "id": "u1"}, {"t": "unpredict", "id": "u1"}, look])
    like(answers[-1], pcs[1], "a refused undo goes")
    # A stroke it didn't keep (not lifted here, or refused by the PC): nothing done.
    answers = engine(begin + both + [{"t": "unpredict", "id": "2"}, {"t": "undo", "stroke": "2", "id": "u1"},
                                     {"t": "undo", "stroke": "9", "id": "u2"}, look])
    assert answers[-3] == {"ok": False} and answers[-2] == {"ok": False}, (name, answers[-3:-1])
    like(answers[-1], pcs[0], "only the first shown")
    print("web_engine:", name)


undo_check("Undo and Redo of a line here")
undo_check("Undo and Redo of an eraser's cut here", eraser=True)


# --- The iPad's own Render options (the iPad render plan's stage 5): Solid or Rendered with its Quality, as a PC
# viewport's. What a render draws ("render_plan": the engine has no WebGL under Node) is what a PC viewport with that
# shading draws at the same view: Rendered at the camera's pixels over the view (viewport_detail_image's picture and
# grid), at the quality picked; Solid in the view's own pixels zoomed in, and zoomed out past the camera's as Camera
# detail at High Quality.
def render_plan_check():
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    lines_and_fill(oanim.data.layers.active)
    _oanim.ipad_view_reset()
    view = view_message()
    doc = oanim.data.document
    density = doc.height / 2.0
    W, H = 1180, 820
    cases = []
    for zoom in (density * 3.1, density * 0.93, density * 0.37, density * 0.04):
        for cx, cy in ((0.0, 0.0), (0.37, -0.21)):
            for shading, quality in (("solid", "default"), ("rendered", "fast"), ("rendered", "default"),
                                     ("rendered", "high")):
                cases.append((zoom, cx, cy, shading, quality))
    messages = [as_view(view)]
    for zoom, cx, cy, shading, quality in cases:
        # The PC's to_pixels for that view (viewport_canvas_plan's), y up from the bottom as the page sends it.
        to_pixels = [zoom, 0.0, 0.0, zoom, W * 0.5 - cx * zoom, H * 0.5 - cy * zoom]
        messages.append(dict(t="render_plan", w=W, h=H, to_pixels=to_pixels, shading=shading, line_art=False,
                             camera_quality=quality, fresh=True))
    answers = engine(messages)[-len(cases):]
    seen = set()
    for (zoom, cx, cy, shading, quality), got in zip(cases, answers):
        oanim.wm.set_shading("camera_detail", shading == "rendered")
        oanim.wm.set_shading("camera_quality", quality.upper())
        # The camera canvas a PC viewport would make first (the camera frame and a quarter round it at the view's
        # level, and the view's margin), which the iPad keeps while zooming and panning within it.
        camera, level, w, h, t, _ = _oanim.viewport_canvas_plan(W, H, zoom, cx, cy)
        pc_quality = _oanim.viewport_camera_quality(W, H, zoom, cx, cy).lower()
        name = (zoom / density, cx, cy, shading, quality)
        assert "error" not in got, (name, got)
        assert got["camera"] == camera, (name, "camera's pixels", got, camera)
        assert got["solid"] == (shading == "solid") and got["line_art"] is False, (name, got)
        if not camera:
            assert (got["w"], got["h"], got["level"]) == (W, H, -1), (name, got)
            continue
        assert (got["w"], got["h"], got["level"]) == (w, h, level), (name, "picture size", got, (w, h, level))
        assert all(abs(a - b) <= 1e-3 * max(1.0, abs(b)) for a, b in zip(got["to_image"], t)),             (name, "grid", got["to_image"], t)
        assert got["quality"] == pc_quality, (name, got["quality"], pc_quality)
        seen.add((shading, got["quality"], got["level"] > 0))
    oanim.wm.set_shading("camera_detail", False)
    oanim.wm.set_shading("camera_quality", "DEFAULT")
    # Every kind met: Rendered at each quality zoomed in and out, Solid zoomed out at High Quality.
    for want in (("rendered", "fast", False), ("rendered", "default", True), ("rendered", "high", True),
                 ("solid", "high", True)):
        assert want in seen, (want, sorted(seen))
    print("web_engine: the iPad's Render options plan as a PC viewport's")


render_plan_check()


# --- The header's size, opacity and stabilization changed on the iPad: its engine draws with them before the PC's
# setup has them, as the PC's setup will be once it does -------------------------------------------------------------
def owned_check(preset, item, value, **draw):
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    ops.draw.preset_reset(name=preset)
    ops.draw.preset_load(name=preset)
    if draw:
        wm.set_draw(**draw)
    before = json.loads(_oanim.ipad_engine_context(1600, 900))
    _oanim.draw_header_apply(item, json.dumps(value))
    after = json.loads(_oanim.ipad_engine_context(1600, 900))
    assert after["setup"] != before["setup"], (preset, item, "changes the setup")
    got = engine([dict(before, t="context"), {"t": "own", "values": {item: value}}])[1]["setup"]
    assert got == after["setup"], (preset, item, str(first_difference(got, after["setup"])))


modes = {}
for p in wm.draw_presets():
    modes.setdefault(p["mode"], p["name"])
owned_check("Ink", "draw_size", 37.5)
owned_check("Ink", "draw_size", 21.0, size_view=True)
owned_check("Ink", "opacity", 0.4)
owned_check("Ink", "stabilize_window", 12)
owned_check(modes["FILL_PEN"], "draw_size", 44.0)
owned_check(modes["FILL_PEN"], "opacity", 0.3)
owned_check(modes["STROKE_ERASER"], "draw_size", 51.0)
owned_check(modes["STROKE_ERASER"], "stabilize", 55)
wm.set_draw(size_view=False)
print("web_engine: the iPad's size, opacity and stabilization drawn with as the PC's")
print("web_engine: all passed")
