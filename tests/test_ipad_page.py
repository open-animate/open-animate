"""The iPad's drawing page in a real browser, against a private copy of the app (tools/ipad_check/ipad_page.py): what
only the page itself does, that neither the app's side (test_ipad.py) nor the engine alone (test_web_engine.py) shows.

- The Pencil's samples: each taken once and in order, whatever the browser's lists repeat; pressure 0 in the middle of a
  stroke doesn't pinch the line; a frame's worth handed to the engine and the app together, none lost at the lift.
- The brush button keeps one canvas through every header, and shows its brush.
- Made ready for the first stroke, the page has drawn nothing: no stroke, no undo step, the picture as it was.
- A papered brush's first line has its paper, and every brush's line stays in the picture as the Pencil lifts.
- Lines connected in the app show joined and filled.
- Trim at Line Art: the same line as the app's, what goes faint until the lift.
- The Fill Pen's paint joins the fills of its colour.
- Show Timing, off by default.

Needs a Chromium browser (OANIM_BROWSER names one that isn't found), and the engine built; skipped without them.

Run with:  OpenAnimate --background --python tests/test_ipad_page.py
"""

import json
import math
import os
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "ipad_check"))
from ipad_page import Page, browser  # noqa: E402

JS = r"""
window.pen = (() => {
  let clock = performance.now() + 1000;
  const event = (x, y, p, t, more) => Object.assign({ pointerId: 7, pointerType: 'pen', clientX: x, clientY: y, pressure: p,
    tiltX: 0, tiltY: 0, button: 0, buttons: 1, timeStamp: clock + t }, more || {});
  /* A whole stroke through `points` [x, y, pressure], one event each, `per` a frame. */
  async function stroke(points, more, per = 2) {
    clock += 1000;
    penStart(event(...points[0], 0, more));
    for (let i = 1; i < points.length; i++) {
      penMove(event(...points[i], i * 4, more));
      if (i % per === 0) await new Promise((ok) => requestAnimationFrame(ok));
    }
    penEnd(event(...points[points.length - 1], points.length * 4, more));
  }
  const pixels = () => {
    glRender();
    const g = glCanvas.getContext('webgl2'), w = glCanvas.width, h = glCanvas.height, b = new Uint8Array(w * h * 4);
    g.readPixels(0, 0, w, h, g.RGBA, g.UNSIGNED_BYTE, b);
    let n = 0;
    for (const v of b) n = (n * 31 + v) >>> 0;
    return n;
  };
  return { event, stroke, pixels, later: (ms) => { clock += ms; } };
})(); true
"""


def draw_ready(p):
    p.app("doc.frame_current = 0\nops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')")
    p.ready()
    p.wait("state && !state.refused && engineContext && engineContext.setup && engine({t: 'down', eraser: false, "
           "zoom: 1}).render && engine({t: 'cancel'})")
    p.js(JS)


def points(p):
    return p.app_json("print(json.dumps(sum(l.point_count for l in layers.all() if l.type == 'VECTOR')))")


def samples_check(p):
    """Lists as an iPad's browser gives them: ones already sent again, older ones, one with no pressure."""
    got = p.js(r"""(() => {
      const e = pen.event, seen = [];
      const real = engine;
      engine = (m) => { if (m.t === 'move') seen.push(m.s.map((s) => s.slice())); return real(m); };
      penStart(e(300, 300, 0.4, 0));
      const list = (...of) => ({ getCoalescedEvents: () => of });
      const a = e(310, 300, 0.5, 4), b = e(320, 300, 0.5, 8), c = e(330, 300, 0, 12), d = e(340, 300, 0.6, 16);
      penMove(Object.assign({}, a, list(a)));
      penMove(Object.assign({}, b, list(a, b)));               // one sent already
      penMove(Object.assign({}, c, list(e(300, 300, 0.4, 0), b, c)));   // older ones, and no pressure
      penMove(Object.assign({}, d, list(c)));                  // the event's own sample not in its list
      const before = seen.length;
      penFlush();
      const out = { before, moves: seen.length, s: seen.flat(), raw: live.raw.length, waiting: penWaiting.length };
      penCancel();
      engine = real;
      return out;
    })()""")
    s = got["s"]
    assert len(s) == 5, ("each sample once", [r[:3] for r in s])
    assert got["raw"] == 5 and got["waiting"] == 0, got
    assert (got["before"], got["moves"]) == (1, 2), ("a frame's samples in one message", got["before"], got["moves"])
    xs = [r[0] for r in s]
    assert xs == sorted(xs) and len(set(xs)) == 5, ("in the order the Pencil made them", xs)
    times = [r[5] for r in s]
    assert all(b > a for a, b in zip(times, times[1:])), times
    steps = [round((b - a) * 1000, 2) for a, b in zip(times, times[1:])]
    assert steps == [4, 4, 4, 4], ("each its own time", steps)
    assert abs(s[3][2] - s[2][2]) < 1e-6 and s[3][2] > 0.4, ("no pinch where the pressure says 0", [r[2] for r in s])
    # Touching down with none is hardly pressed, and a sample held since doesn't put a real one out of order.
    first = p.js("(() => { penStart(pen.event(300, 300, 0, 5000)); const v = live.raw[0][2]; penCancel(); return v; })()")
    assert first < 0.05, first
    held = p.js(r"""(() => { penStart(pen.event(300, 300, 0.5, 6000)); penTime += 0.05;
      penMove(pen.event(310, 300, 0.5, 6010)); const r = live.raw.map((s) => s[5]); penCancel(); return r; })()""")
    assert len(held) == 2 and held[1] > held[0] + 0.05, held


def lift_check(p):
    """What came since the last frame is in the line at the lift: drawn with no frame between, the app has all of it."""
    was = points(p)
    row = [[400 + 4 * i, 400 + 0.02 * (i - 30) ** 2, 0.5] for i in range(60)]
    got = p.js(r"""(async () => { let sent = 0; const was = ws.send;
      ws.send = function (text) { try { const m = JSON.parse(text); if (m.s) sent += m.s.length; } catch (e) { /* not text */ }
        return was.call(this, text); };
      await pen.stroke(%s, null, 1000);
      delete ws.send;
      return sent; })()""" % json.dumps(row))
    assert got == 60, ("every sample sent", got)
    p.wait("strokesPending().length === 0 && !live")
    assert points(p) > was, "the line is in the app"


def brush_button_check(p):
    count = "document.querySelectorAll('.brush-button canvas').length"
    drawn = r"""(() => { const g = brushRenderer.gl, w = g.drawingBufferWidth, h = g.drawingBufferHeight,
      b = new Uint8Array(w * h * 4); g.readPixels(0, 0, w, h, g.RGBA, g.UNSIGNED_BYTE, b);
      let n = 0; for (let i = 3; i < b.length; i += 4) if (b[i]) n++; return n; })()"""
    p.wait("brushRenderer && brushPainted === brushPreview")
    made = p.js("(() => { window.madeContexts = 0; const was = HTMLCanvasElement.prototype.getContext;"
                "HTMLCanvasElement.prototype.getContext = function (t, o) { if (t === 'webgl') window.madeContexts++; "
                "return was.call(this, t, o); }; return 0; })()")
    seen = [p.js(drawn)]
    for _ in range(5):
        p.js("buildHeader()")
        seen.append(p.js(drawn))
        assert p.js(count) == 1, "one picture on the button"
    assert seen[0] > 100 and len(set(seen)) == 1, seen
    assert made == 0 and p.js("window.madeContexts") == 0, "no new WebGL context for a header"


def warm_check(p):
    names = "names, at = _oanim.undo_history()\nprint(json.dumps([names, at]))"
    history, was, before = p.app_json(names), points(p), p.js("pen.pixels()")
    p.js("warmed.clear(); warm()")
    assert p.js("warmed.size") == 1, "made ready"
    p.js("warm()")
    assert p.js("[warming, penDown, !!live, strokes.filter((s) => s.done === null).length]") == [False, False, False, 0]
    assert p.js("pen.pixels()") == before, "the picture as it was"
    time.sleep(0.2)
    assert p.app_json(names) == history and points(p) == was, "nothing drawn in the app"
    # Not while the Pencil is down: the stroke going on is left alone.
    left = p.js("(() => { warmed.clear(); penStart(pen.event(300, 300, 0.5, 9000)); warm(); clearTimeout(warmTimer); "
                "const r = [warmed.size, !!live, live.raw.length]; penCancel(); return r; })()")
    assert left == [0, True, 1], left


def paper_check(p):
    """The first line with a papered brush has its paper from its first stamp: the picture as it lifts is the one shown
    once the app's layer has come."""
    p.app("ops.draw.preset_load(name='6B Pencil')")
    p.wait("engineContext.setup.style.brush.preset === '6B Pencil' && !(engine(engineContext).want_grains || []).length")
    p.wait("!strokesPending().length")
    time.sleep(0.3)
    lifted = p.js("(async () => { await pen.stroke(%s, null, 1000); return pen.pixels(); })()"
                  % json.dumps([[300 + 6 * i, 650, 0.6] for i in range(60)]))
    p.wait("!strokesPending().length && !live && !strokes.length")
    time.sleep(0.3)
    assert p.js("pen.pixels()") == lifted, "the line as it was at the lift"
    p.app("ops.draw.preset_load(name='Ink')")
    p.wait("engineContext.setup.style.brush.preset === 'Ink'")


def lifted_shown_check(p):
    """Every brush's line stays in the picture as the Pencil lifts, one brush after another: an image one line's stamps
    were read back from, taken for the next line while still bound to be read, had the browser refuse to draw it."""
    pens = p.app_json("print(json.dumps([q['name'] for q in wm.draw_presets() if q['mode'] == 'FREEHAND']))")
    row = json.dumps([[400 + 5 * i, 400 + 0.05 * (i - 40) ** 2, 0.4 + 0.005 * i] for i in range(80)])
    ink = """(() => { const g = glCanvas.getContext('webgl2'), w = glCanvas.width, h = glCanvas.height,
      b = new Uint8Array(w * h * 4); glRender(); g.readPixels(0, 0, w, h, g.RGBA, g.UNSIGNED_BYTE, b);
      let n = 0; for (let i = 0; i < b.length; i += 4) if (b[i] !== b[0]) n++; return n; })()"""
    seen = {}
    for shading, mirror in (("rendered", False), ("solid", False), ("solid", True)):
        p.js("Object.assign(render, {shading: '%s'}); true" % shading)
        for name in pens:
            p.app("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')\n"
                  "ops.draw.preset_load(name=%r)\nops.layer.mirror_x_set(on=%r)" % (name, "1" if mirror else "0"))
            p.wait("(!!(engineContext && engineContext.mirror) === %s) && "
                   "engineContext && engineContext.setup && engineContext.setup.style.brush.preset === %s && "
                   "!strokesPending().length && !strokes.length && viewWhole" % (json.dumps(mirror), json.dumps(name)))
            # (Its tip's pictures there too, asked for as it is picked: until they come its line has nothing to show.)
            p.wait("!(engine(engineContext).want || []).length")
            time.sleep(0.1)
            live, lifted, error = p.js(r"""(async () => { const row = %s, e = (i) => pen.event(...row[i], i * 4);
              pen.later(1000); penStart(e(0)); for (let i = 1; i < row.length; i++) { penMove(e(i)); if (i %% 8 === 0) glRender(); }
              const a = %s; penEnd(e(row.length - 1)); const b = %s;
              return [a, b, glCanvas.getContext('webgl2').getError()]; })()""" % (row, ink, ink))
            assert live > 500 and abs(live - lifted) < 0.05 * live and error == 0, (shading, mirror, name, live, lifted, error)
            p.wait("!strokesPending().length && !strokes.length")
            seen[mirror, name] = live
    for name in pens:
        # Mirror X: its image is in the picture as it is drawn (they cross, so not quite twice the ink).
        assert seen[True, name] > 1.6 * seen[False, name], (name, seen[False, name], seen[True, name])


def guides_check(p):
    """The drawing guides and the Mirror X axis show over the canvas, hidden with the guides; Follow Guides picked in the
    page's header takes the next stroke along them at once, its way shown while it is drawn."""
    p.app("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')\n"
          "ops.guide.add(type='GRID', points='0 0 0.2 0')\nops.layer.mirror_x_set(on='1')")
    p.wait("guides && guides.lines.length > 10 && guides.axis && headerFind('follow_guides') && viewWhole")
    colored = """(() => { redraw(); const c = overlay.getContext('2d'), d = c.getImageData(0, 0, overlay.width, overlay.height).data;
      let n = 0; for (let i = 3; i < d.length; i += 4) if (d[i]) n++; return n; })()"""
    assert p.js(colored) > 2000
    row = json.dumps([[500 + 5 * i, 400 + 4 * math.sin(i / 3), 0.6] for i in range(60)])
    flat, way, after = p.js(r"""(async () => { const row = %s, e = (i) => pen.event(...row[i], i * 4);
      const it = headerFind('follow_guides'); if (!it.on) headerSend(it, true);
      pen.later(1000); penStart(e(0)); for (let i = 1; i < row.length; i++) penMove(e(i));
      penFlush(); const way = live.way, id = String(live.id);
      penEnd(e(row.length - 1));
      const doc = engine({ t: 'view_doc' }).doc, text = JSON.stringify(doc);
      return [text.length > 0, way, live === null]; })()""" % row)
    assert flat and after and way and abs(way[3]) < 1e-3, (flat, way, after)
    p.wait("!strokesPending().length && !strokes.length")
    ys = p.app_json("print(json.dumps([q[1] for q in oanim.data.layers.active.points]))")
    assert max(ys) - min(ys) < 1e-3, ys
    p.app("oanim.wm.set_draw(follow_guides=False)\nops.guide.delete_all()")
    p.wait("guides && !guides.lines.length && guides.axis && !headerFind('follow_guides')")


def onion_check(p):
    """Faded onion skins lie under the drawing on the page as in the viewport, tinted and faded; Wireframe ones are wires."""
    p.app("""ops.wm.read_homefile(confirmed='1')
doc, l = oanim.data.document, oanim.data.layers.active
l.add_primitive('BOX', [(-1.0, -0.2), (-0.6, 0.2)], fill=True)
l.set_shape_style(0, fill=(0.0, 0.0, 1.0, 1.0), has_outline=False)
doc.auto_key = True
doc.frame_current = 1
l.location_x = 0.001
doc.frame_current = 10
l.location_x = 1.0
doc.frame_current = 11  # (its key made)
doc.frame_current = 10
wm.set_onion_colors(before=(1.0, 0.0, 0.0, 1.0), after=(0.0, 1.0, 0.0, 1.0))
doc.onion_skin, doc.onion_mode, doc.onion_before, doc.onion_after = True, 'FRAMES', 1, 0
doc.onion_step, doc.onion_style, doc.onion_tint, doc.onion_opacity, doc.onion_fade = 9, 'FADED', 1.0, 1.0, False""")
    p.js("Object.assign(render, {shading: 'rendered'}); true")
    at = """(async (x, y) => { for (let i = 0; i < 3; i++) glRender();
      const g = glCanvas.getContext('webgl2'), b = new Uint8Array(4), k = devicePixelRatio, box = glCanvas.getBoundingClientRect();
      const [px, py] = apply(V, canvasW / 2 + x * canvasH / 2, canvasH / 2 - y * canvasH / 2);
      g.readPixels(Math.round(px * k), glCanvas.height - Math.round(py * k), 1, 1, g.RGBA, g.UNSIGNED_BYTE, b); return [...b]; })"""
    p.wait("viewWhole && glOn && !onion.length")
    time.sleep(0.5)
    ghost, drawn = p.js(at + "(-0.8, 0)"), p.js(at + "(0.2, 0)")
    assert ghost == [255, 0, 0, 255] and drawn == [0, 0, 255, 255], (ghost, drawn)
    p.app("oanim.data.document.onion_tint = 0.5\noanim.data.document.onion_opacity = 0.5")
    time.sleep(1.0)
    ghost, drawn = p.js(at + "(-0.8, 0)"), p.js(at + "(0.2, 0)")
    assert all(abs(a - b) <= 2 for a, b in zip(ghost, (181, 118, 181, 255))) and drawn == [0, 0, 255, 255], (ghost, drawn)
    p.app("oanim.data.document.onion_style = 'WIREFRAME'")
    p.wait("onion.length === 1")
    time.sleep(0.5)
    assert p.js(at + "(-0.8, 0)") == [235, 235, 235, 255]


SHOTS = r"""window.oaShot = () => { glRender(); const g = glCanvas.getContext('webgl2'), w = glCanvas.width, h = glCanvas.height,
        b = new Uint8Array(w * h * 4); g.bindFramebuffer(g.FRAMEBUFFER, null); g.readPixels(0, 0, w, h, g.RGBA, g.UNSIGNED_BYTE, b); return b; };
      /* How many pixels are more than `over` apart, and the furthest. */
      window.oaApart = (a, b, over) => { let n = 0, most = 0; for (let i = 0; i < a.length; i += 4) {
        const d = Math.max(Math.abs(a[i] - b[i]), Math.abs(a[i + 1] - b[i + 1]), Math.abs(a[i + 2] - b[i + 2]));
        if (d > over) n++; if (d > most) most = d; } return [n, most]; }; true"""


def raster_check(p):
    """The brush paints on a raster layer as the Pencil goes: plain, mixing with what is there (smudged and blended),
    erased, on both sides with Mirror X and within the raster selection; lifted it is the same picture, and once the
    app's own layer has come still that; Undo there takes it out at once."""
    p.js("Object.assign(render, {shading: 'solid'}); true")
    p.js(SHOTS)
    row = json.dumps([[600 + 5 * i, 400 + 60 * math.sin(i / 9), 0.7] for i in range(90)])
    cases = [("plain", {}, "", False), ("smudge", {"wetPaint": 1, "rasterMode": 1}, "", False),
             ("blend", {"wetPaint": 1, "rasterMode": 2}, "", False), ("erase", {}, "", True),
             ("mirrored", {}, "ops.layer.mirror_x_set(on='1')", False),
             ("in the selection", {}, "ops.raster.select_box(x='852', y='0', width='216', height='1080')", False)]
    changed = {}
    for name, settings, more, eraser in cases:
        # (Another kind of layer picks the tool last used on it, at the window's next frame.)
        p.app("ops.wm.read_homefile(confirmed='1')\nops.layer.new_raster()")
        time.sleep(0.2)
        p.app("ops.wm.tool_draw(mode='FREEHAND')\n"
              "ops.draw.preset_reset(name='Ink')\nops.draw.preset_load(name='Ink')\n"
              "wm.set_draw(line_width=0.08, line_color=(0.9, 0.2, 0.1, 1.0))\n"
              "for x in (-0.3, 0.0, 0.3):\n"
              "    ops.draw.stroke(samples='%r,-0.4,1,0;%r,0,1,0.1;%r,0.4,1,0.2' % (x, x, x), pixel=0.002)\n"
              "wm.set_draw(line_width=0.05, line_color=(0.1, 0.3, 0.9, 1.0))\n"
              "for k, v in " + repr(settings) + ".items():\n"
              "    ops.brush.setting_set(setting=k, value=str(v), target='TOOL')\n" + more)
        p.wait("engineContext && engineContext.raster && viewWhole && !strokesPending().length && !strokes.length")
        time.sleep(0.4)
        gl, went, lift, error = p.js(r"""(async () => { const row = %s, button = %s;
          const e = (i) => Object.assign(pen.event(...row[i], i * 4), button ? { button: 5, buttons: 32 } : {});
          pen.later(1000); window.oaBefore = oaShot(); penStart(e(0)); const gl = live.gl && live.local;
          for (let i = 1; i < row.length; i++) { penMove(e(i)); if (i %% 8 === 0) glRender(); }
          penFlush(); window.oaLive = oaShot(); penEnd(e(row.length - 1)); window.oaLifted = oaShot();
          return [gl, oaApart(oaBefore, oaLive, 8), oaApart(oaLive, oaLifted, 8), glCanvas.getContext('webgl2').getError()]; })()""" % (
            row, json.dumps(eraser)))
        p.wait("!strokesPending().length && !strokes.length")
        time.sleep(0.3)
        app = p.js("(() => { window.oaApp = oaShot(); return oaApart(oaLifted, oaApp, 8); })()")
        undone = p.js("""(async () => { undoTap(); const now = oaApart(oaBefore, oaShot(), 8); return now; })()""")
        print("ipad page: raster", name, "changed", went[0], "live to lifted", lift, "lifted to the app's", app, "undone", undone)
        assert gl and went[0] > 1500 and error == 0, (name, gl, went, error)
        assert lift[0] < 0.05 * went[0], (name, went, lift)
        assert app[0] <= 0.005 * went[0], (name, went, app)
        assert undone[0] == 0, (name, undone)
        changed[name] = went[0]
        p.wait("!strokesPending().length")
    assert changed["mirrored"] > 1.8 * changed["plain"] and changed["in the selection"] < 0.6 * changed["plain"], changed
    assert p.js("guides.ants.length") >= 4, "the selection's edge shows"
    # Zoomed out, where layers not painted on come as smaller copies: mixed on the layer at full size, so the same picture.
    p.app("ops.raster.select_none()\nops.brush.setting_set(setting='wetPaint', value='1', target='TOOL')\n"
          "ops.brush.setting_set(setting='rasterMode', value='1', target='TOOL')")
    p.js("""(() => { const k = 0.3, x = innerWidth / 2, y = innerHeight / 2; window.oaV = V;
        V = { a: V.a * k, b: 0, c: 0, d: V.d * k, e: x + (V.e - x) * k, f: y + (V.f - y) * k }; glRender(); return true; })()""")
    p.wait("!strokesPending().length && !strokes.length")
    time.sleep(1.0)
    small = json.dumps([[683 + (5 * i - 225) * 0.3, 512 + 18 * math.sin(i / 9), 0.7] for i in range(90)])
    went = p.js("""(() => { const row = %s, e = (i) => pen.event(...row[i], i * 4); pen.later(1000); window.oaBefore = oaShot();
        penStart(e(0)); for (let i = 1; i < row.length; i++) { penMove(e(i)); if (i %% 8 === 0) glRender(); }
        penEnd(e(row.length - 1)); window.oaLifted = oaShot(); return oaApart(oaBefore, oaLifted, 8); })()""" % small)
    p.wait("!strokesPending().length && !strokes.length")
    time.sleep(0.5)
    app = p.js("(() => { const a = oaApart(oaLifted, oaShot(), 8); V = oaV; glRender(); return a; })()")
    assert went[0] > 500 and app[0] <= 0.005 * went[0], ("zoomed out", went, app)


def frames_check(p):
    """Drawing on other frames than 0, as in the viewport: in Edit Frame 0 on a layer moved and turned there, bent by a
    bone or with Mirror X, on a raster layer, on a frame-by-frame layer's drawing and where it has none yet, and erased.
    The line lifted stays as it was drawn, is still that once the app's own has come, and Undo there takes it out."""
    p.js("Object.assign(render, {shading: 'solid'}); true")
    p.js(SHOTS)
    row = json.dumps([[600 + 5 * i, 400 + 60 * math.sin(i / 9), 0.7] for i in range(90)])
    down = json.dumps([[790, 200 + 6 * i, 0.7] for i in range(90)])
    line = "ops.draw.stroke(samples=';'.join('%f,%f,0.6,%f' % (-0.5 + 0.03 * i, 0.12, i / 60) for i in range(34)), pixel=0.002)\n"
    moved = ("l = layers.active\ndoc.auto_key = True\n" + line +
             "doc.frame_current = 8\nl.location_x = 0.2\nl.rotation = 25\nl.location_y = -0.1\ndoc.frame_current = 9\n"
             "doc.frame_current = 8\nwm.set_edit_mode('EDIT_FRAME_0')\n")
    cases = [("moved", "", moved, False), ("mirrored", "", "ops.layer.mirror_x_set(on='1')\n" + moved, False),
             ("raster", "ops.layer.new_raster()", "doc.frame_current = 5\nwm.set_edit_mode('EDIT_FRAME_0')\n", False),
             ("a drawing", "ops.layer.new_fbf_vector()", line + "doc.frame_current = 1\n", False),
             ("none yet", "ops.layer.new_fbf_vector()", "doc.frame_current = 4\n", False),
             ("erased", "", moved, True)]
    for name, first, more, eraser in cases:
        p.app("ops.wm.read_homefile(confirmed='1')\n" + first)
        time.sleep(0.2)
        p.app("layers = oanim.data.layers\nops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')\n"
              "wm.set_draw(line_width=0.03)\n" + more)
        frame = p.app_json("print(json.dumps(doc.frame_current))")
        time.sleep(0.4)
        why = p.app_json("import _oanim\nprint(json.dumps(_oanim.ipad_draw_refused()))")
        assert frame != 0 and not why, (name, frame, why)
        p.wait("state && !state.refused && viewWhole && !strokesPending().length && !strokes.length")
        count = p.app_json("print(json.dumps(len(layers.active.points)))") if "raster" not in name else 0
        gl, went, lift, error = p.js(r"""(async () => { const row = %s, button = %s;
          const e = (i) => Object.assign(pen.event(...row[i], i * 4), button ? { button: 5, buttons: 32 } : {});
          pen.later(1000); window.oaBefore = oaShot(); penStart(e(0)); const gl = live.gl && live.local;
          for (let i = 1; i < row.length; i++) { penMove(e(i)); if (i %% 8 === 0) glRender(); }
          penFlush(); window.oaLive = oaShot(); penEnd(e(row.length - 1)); window.oaLifted = oaShot();
          return [gl, oaApart(oaBefore, oaLive, 8), oaApart(oaLive, oaLifted, 8), glCanvas.getContext('webgl2').getError()]; })()""" % (
            down if eraser else row, json.dumps(eraser)))
        p.wait("!strokesPending().length && !strokes.length")
        time.sleep(0.3)
        app = p.js("(() => { window.oaApp = oaShot(); return oaApart(oaLifted, oaApp, 8); })()")
        now = p.app_json("print(json.dumps([doc.frame_current, len(layers.active.points) if %r else 0]))" % ("raster" not in name))
        undone = p.js("(async () => { undoTap(); return oaApart(oaBefore, oaShot(), 8); })()")
        p.wait("!strokesPending().length")
        print("ipad page: frame", frame, name, "changed", went[0], "live to lifted", lift, "lifted to the app's", app,
              "undone", undone, "points", count, now)
        assert gl and went[0] > 300 and error == 0, (name, gl, went, error)
        assert now[0] == frame and ("raster" in name or now[1] != count), (name, now, count)
        assert lift[0] < 0.05 * went[0], (name, went, lift)
        assert app[0] <= 0.01 * went[0], (name, went, app)
        assert undone[0] == 0, (name, undone)


def follows_check(p):
    """Every change made in the app reaches the page, whenever in the app's frame it is made."""
    p.app("ops.wm.read_homefile(confirmed='1')\nops.layer.new()")
    p.wait("connected && viewWhole")
    shown = "(() => { const m = JSON.stringify(engine({ t: 'view_doc' }).doc).match(/\"visible\":(true|false)/); return m && m[1]; })()"
    for k in range(24):
        p.app("oanim.data.layers.active.visible = %s" % bool(k % 2))
        p.wait("%s === '%s'" % (shown, "true" if k % 2 else "false"))
        time.sleep(0.03 + 0.007 * (k % 5))


def midline_check(p):
    """What happens in the app or on the page in the middle of a line leaves the page showing what the app has: just what
    a page newly connected shows, with nothing left waiting, and the next stroke draws."""
    p.js("Object.assign(render, {shading: 'solid'}); true")
    p.js(SHOTS)
    row = json.dumps([[600 + 5 * i, 400 + 60 * math.sin(i / 9), 0.7] for i in range(60)])
    drawn = "ops.draw.stroke(samples='-0.6,-0.3,0.6,0;-0.2,-0.2,0.6,0.2;0.3,-0.3,0.6,0.4', pixel=0.002)\n"
    settled = "connected && viewWhole && !penDown && !live && !strokesPending().length && !strokes.length"
    app = {"undo in the app": "ops.ed.undo()", "another layer": "layers.active = other",
           "another brush": "ops.draw.preset_load(name='Pencil')", "layer locked": "layers.active.locked = True",
           "layer hidden": "layers.active.visible = False", "another frame": "doc.frame_current = 5",
           "layer gone": "ops.layer.delete()", "another tool": "ops.wm.tool_select()",
           "a new file": "ops.wm.read_homefile(confirmed='1')", "nothing": "pass"}
    page = {"connection gone": "ws.close()", "undo on the page": "undoTap()", "header changed": "headerSend(headerFind('opacity'), 0.3)"}
    broken = []
    for kind in ("vector", "raster", "fill"):
        for name in list(app) + list(page):
            p.app("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\noanim.data.layers.active.name = 'Other'\n" +
                  ("ops.layer.new_raster()" if kind == "raster" else "ops.layer.new()"))
            time.sleep(0.15)
            p.app("global other\nlayers = oanim.data.layers\nother = [l for l in layers.all() if l.name == 'Other'][0]\n"
                  "ops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')\nwm.set_draw(line_width=0.03)\n" + drawn +
                  ("ops.wm.tool_draw(mode='FILL_PEN')\nwm.set_draw(fill_size=0.06)" if kind == "fill" else ""))
            time.sleep(0.2)
            p.wait("state && !state.refused && " + settled)
            p.js("""(() => { const row = %s; window.oaE = (i) => pen.event(...row[i], i * 4); pen.later(1000); penStart(oaE(0));
                for (let i = 1; i < 30; i++) penMove(oaE(i)); glRender(); return true; })()""" % row)
            if name in app:
                p.app("layers = oanim.data.layers\n" + app[name])
            else:
                p.js(page[name] + "; true")
            time.sleep(0.15)
            p.js("""(() => { for (let i = 30; i < 60; i++) penMove(oaE(i)); penEnd(oaE(59)); return true; })()""")
            try:
                p.wait(settled)
                time.sleep(0.5)
                # (With everything hidden too the paper shows: read twice, the canvas shown in between.)
                bare = p.js("(() => { const a = oaShot(); return a[4 * (a.length >> 3) + 3]; })()")
                if bare != 255:
                    broken.append((kind, name, "no paper", bare))
                time.sleep(0.05)
                p.js("window.oaA = oaShot(); ws.close(); true")
                p.wait("!connected")
                p.wait(settled)
                time.sleep(0.5)
                apart = p.js("oaApart(oaA, oaShot(), 8)")
                if apart[0]:
                    broken.append((kind, name, "shows other than a new page", apart))
                p.app("layers = oanim.data.layers\ndoc.frame_current = 0\n"
                      "ops.wm.tool_draw(mode='%s')\nfor l in layers.all():\n    l.locked = False\n    l.visible = True" %
                      ("FILL_PEN" if kind == "fill" else "FREEHAND"))
                time.sleep(0.3)
                p.wait("state && !state.refused && " + settled)
                ink = p.js("""(() => { const a = oaShot(), e = (i) => Object.assign(oaE(i), { clientY: oaE(i).clientY + 170 });
                    pen.later(1000); penStart(e(0)); for (let i = 1; i < 60; i++) penMove(e(i));
                    penEnd(e(59)); return oaApart(a, oaShot(), 8)[0]; })()""")
                p.wait(settled)
                if ink < 1000 and name not in ("nothing", "another tool", "header changed", "another brush"):
                    broken.append((kind, name, "the next stroke didn't show", ink))
            except RuntimeError as error:
                broken.append((kind, name, str(error)[:300], p.js("[connected, viewWhole, penDown, !!live, strokesPending(), strokes.length, state && state.refused]")))
    assert not broken, broken
    # The active layer changed in the app just before the Pencil touched, the page not knowing yet: the app's line is on
    # the new layer, and the page keeps none on the old one.
    p.app("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\noanim.data.layers.active.name = 'Other'\nops.layer.new()")
    time.sleep(0.2)
    p.app("ops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')\nwm.set_draw(line_width=0.03)")
    time.sleep(0.3)
    p.wait("state && !state.refused && " + settled)
    p.js("window.oaSet = engineContextSet; engineContextSet = (m) => { window.oaHeld = m; }; true")
    p.app("layers.active = [l for l in layers.all() if l.name == 'Other'][0]")
    p.wait("window.oaHeld")
    p.js("pen.stroke(%s)" % row)
    p.wait("!strokesPending().length && !strokes.length")
    p.js("engineContextSet = oaSet; engineContextSet(oaHeld); true")
    time.sleep(0.5)
    assert p.app_json("print(json.dumps([l.shape_count for l in layers.all() if l.name == 'Other']))") == [1]
    p.js("window.oaA = oaShot(); ws.close(); true")
    p.wait("!connected")
    p.wait(settled)
    time.sleep(0.5)
    assert p.js("oaApart(oaA, oaShot(), 8)")[0] == 0, "the line is on one layer"


def connect_check(p):
    """Lines drawn on the page and connected in the app (Connect Lines) show there joined and filled, just what a page
    newly connected shows; undone, the lines are back, and the next line draws over the joined shape."""
    p.js("Object.assign(render, {shading: 'solid'}); true")
    p.js(SHOTS)
    p.app("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')\n"
          "wm.set_draw(line_width=0.03)")
    settled = "connected && viewWhole && !strokesPending().length && !strokes.length"
    p.wait("state && !state.refused && " + settled)
    middle = p.js("[Math.round(innerWidth / 2), Math.round(innerHeight / 2)]")
    for a0, a1 in ((4, 86), (176, 94), (184, 266), (356, 274)):
        turns = [math.radians(a0 + (a1 - a0) * k / 40) for k in range(41)]
        p.js("pen.stroke(%s)" % json.dumps([[middle[0] + 180 * math.cos(t), middle[1] + 180 * math.sin(t), 0.7] for t in turns]))
        p.wait(settled)
    counts = "l = oanim.data.layers.active\nprint(json.dumps([l.shape_count, l.curve_count]))"
    assert p.app_json(counts) == [4, 4], p.app_json(counts)
    time.sleep(0.3)
    p.js("window.oaLines = oaShot(); true")
    p.app("ops.mesh.select_all()\nops.mesh.connect_lines()")
    assert p.app_json(counts) == [1, 1], p.app_json(counts)
    p.wait(settled)
    time.sleep(0.5)
    at = """(() => { const b = oaShot(), k = devicePixelRatio, box = glCanvas.getBoundingClientRect(), i = 4 * (Math.round((%d - box.left) * k) +
      glCanvas.width * (glCanvas.height - 1 - Math.round((%d - box.top) * k))); return [...b.slice(i, i + 4)]; })()""" % tuple(middle)
    filled = p.js("(() => { window.oaJoined = oaShot(); return oaApart(oaLines, oaJoined, 8); })()")
    fill = p.app_json("print(json.dumps(oanim.data.layers.active.shape_style(0)))")
    assert fill["has_fill"] and filled[0] > 50000, ("the joined shape is filled on the page", filled)
    inside = p.js(at)
    p.js("ws.close(); true")
    p.wait("!connected")
    p.wait(settled)
    time.sleep(0.5)
    assert p.js("oaApart(oaJoined, oaShot(), 8)")[0] == 0, "what a new page shows"
    # The page's Undo is for strokes alone: it says so and leaves this step to the app.
    p.js("undoTap(); true")
    time.sleep(0.5)
    assert p.app_json(counts) == [1, 1] and p.js("oaApart(oaJoined, oaShot(), 8)")[0] == 0
    p.app("ops.ed.undo()")
    p.wait(settled)
    time.sleep(0.5)
    assert p.app_json(counts) == [4, 4]
    assert p.js("oaApart(oaLines, oaShot(), 8)")[0] == 0 and p.js(at) != inside, "Undo gives the lines back"
    p.app("ops.ed.redo()")
    time.sleep(0.5)
    p.js("pen.stroke(%s)" % json.dumps([[middle[0] - 100 + 5 * i, middle[1], 0.7] for i in range(40)]))
    p.wait(settled)
    assert p.app_json(counts) == [2, 2] and p.js(at) != inside, "the next line lies over the shape"


def line_art_check(p):
    """Trim at Line Art on the page: what will go is faint while the line is drawn, it is trimmed as the Pencil lifts, and
    is still that once the app's own has come; Thin to Fit, a layer with Mirror X, other frames, and line art on a raster
    layer whose area reaches past the screen. On a raster layer strokes stay inside instead."""
    p.js("Object.assign(render, {shading: 'solid'}); true")
    p.js(SHOTS)
    box = ";".join("%r,%r,1,%r" % (x, y, i / 60) for i, (x, y) in enumerate(
        [(-0.3 + 0.03 * k, -0.4) for k in range(21)] + [(0.3, -0.4 + 0.04 * k) for k in range(1, 21)] +
        [(0.3 - 0.03 * k, 0.4) for k in range(1, 21)] + [(-0.3, 0.4 - 0.04 * k) for k in range(1, 21)] + [(-0.27, -0.4)]))
    pen_set = ("ops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')\n"
               "for k, v in {'drawStartTaper': 0, 'drawEndTaper': 0, 'dynamics': '{}'}.items():\n"
               "    ops.brush.setting_set(setting=k, value=str(v), target='TOOL')\n")
    art = ("ops.wm.read_homefile(confirmed='1')\n%s\n", pen_set + "wm.set_draw(line_width=0.01, line_color=(0, 0, 0, 1), "
           "stay_inside_line_art=False, trim_thin=False)\nops.draw.stroke(samples='" + box + "', pixel=0.002)\n"
           "oanim.data.layers.active.line_art = True\n%s\n")
    draw = pen_set + ("wm.set_draw(line_width=%r, line_color=(0.1, 0.3, 0.9, 1), stay_inside_line_art=True, trim_thin=%r)\n")
    moved = ("l = oanim.data.layers.active\ndoc.auto_key = True\n"
             "ops.draw.stroke(samples='-0.1,-0.3,1,0;0.1,-0.3,1,0.2', pixel=0.002)\n"
             "doc.frame_current = 8\nl.location_x = 0.1\nl.rotation = 20\ndoc.frame_current = 9\ndoc.frame_current = 8\n"
             "wm.set_edit_mode('EDIT_FRAME_0')\n")
    # From inside the box out over its right side, its places in the document's units.
    out = [[0.05 + 0.008 * i, 0.1 + 0.05 * math.sin(i / 12), 0.7] for i in range(80)]
    # Along inside its right side, so near that a wide line's side pokes out.
    beside = [[0.28, -0.3 + 0.008 * i, 0.7] for i in range(75)]
    cases = [("plain", "ops.layer.new()", "ops.layer.new()", out, 0.03, False, ""),
             ("thin", "ops.layer.new()", "ops.layer.new()", beside, 0.08, True, ""),
             ("mirrored", "ops.layer.new()", "ops.layer.new()", out, 0.03, False, "ops.layer.mirror_x_set(on='1')\n"),
             ("another frame", "ops.layer.new()", "ops.layer.new()", out, 0.03, False, moved),
             ("raster art", "ops.layer.new_raster()", "ops.layer.new()", out, 0.03, False, ""),
             ("raster layer", "ops.layer.new()", "ops.layer.new_raster()", out, 0.03, False, "")]
    for name, first, second, row, width, thin, more in cases:
        p.app(art[0] % first)
        time.sleep(0.2)
        p.app(art[1] % second)
        time.sleep(0.2)
        p.app(draw % (width, thin) + more)
        time.sleep(0.4)
        p.wait("state && !state.refused && viewWhole && !strokesPending().length && !strokes.length && "
               "engineContext && engineContext.setup && engineContext.setup.line_art_trim")
        if name == "raster art":
            # Close in on the box's right side: its left one is off the screen.
            p.js("""(() => { window.oaV = V; const k = 4, h = canvasH / 2, s = apply(V, canvasW / 2 + 0.3 * h, h - 0.1 * h);
                V = { a: V.a * k, b: 0, c: 0, d: V.d * k, e: innerWidth / 2 + (V.e - s[0]) * k, f: innerHeight / 2 + (V.f - s[1]) * k };
                glRender(); return true; })()""")
            time.sleep(1.0)
            p.wait("viewWhole")
        if name != "raster layer":
            assert p.js("engine({t: 'areas'}).ok"), (name, "the areas are there before the line")
        count = "l = oanim.data.layers.active\nprint(json.dumps(l.shape_count if l.type == 'VECTOR' else 0))"
        before = p.app_json(count)
        gl, live, lifted, went, error = p.js(r"""(async () => { const h = canvasH / 2;
          const row = %s.map(([x, y, q]) => [...apply(V, canvasW / 2 + x * h, h - y * h), q]);
          const e = (i) => pen.event(...row[i], i * 4);
          pen.later(1000); window.oaBefore = oaShot(); penStart(e(0)); const gl = live.gl && live.local;
          for (let i = 1; i < row.length; i++) { penMove(e(i)); if (i %% 8 === 0) glRender(); }
          penFlush(); window.oaLive = oaShot(); penEnd(e(row.length - 1)); window.oaLifted = oaShot();
          return [gl, oaApart(oaBefore, oaLive, 8), oaApart(oaBefore, oaLifted, 8), [oaApart(oaLive, oaLifted, 8)[0], oaApart(oaLive, oaLifted, 130)[0]],
                  glCanvas.getContext('webgl2').getError()]; })()""" % json.dumps(row))
        p.wait("!strokesPending().length && !strokes.length")
        time.sleep(0.4)
        app = p.js("(() => { window.oaApp = oaShot(); return oaApart(oaLifted, oaApp, 8); })()")
        made = p.app_json(count) - before
        undone = p.js("(async () => { undoTap(); return oaApart(oaBefore, oaShot(), 8); })()")
        p.wait("!strokesPending().length")
        if name == "raster art":
            p.js("V = oaV; glRender(); true")
        print("ipad page: line art", name, "live", live, "lifted", lifted, "went", went, "lifted to the app's", app,
              "undone", undone, "shapes", made)
        assert gl and error == 0 and lifted[0] > 300, (name, gl, error, lifted)
        assert made == (0 if name == "raster layer" else 2 if name == "mirrored" else 1), (name, made)
        if name == "raster layer":
            assert went[0] < 0.05 * lifted[0], (name, went)
        else:
            assert went[0] > 0.1 * lifted[0] and live[0] > lifted[0], (name, went, live, lifted)
            # What goes was there, faint, but for the line's end over the line art (a line narrowed is whole until it is
            # lifted).
            assert thin or went[1] < 0.05 * went[0], (name, went, lifted)
        assert app[0] <= 0.01 * lifted[0], (name, app)
        assert undone[0] == 0, (name, undone)


def fill_check(p):
    """The Fill Pen on the page: paint joins the fills of its colour it touches, as in the app, and with Join Same Colour
    turned off in the page's own Options each stroke is a shape of its own; what is shown is what a new page shows."""
    p.js("Object.assign(render, {shading: 'solid'}); true")
    p.js(SHOTS)
    p.app("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FILL_PEN')\n"
          "wm.set_draw(fill_size=0.1, fill_color=(0.9, 0.6, 0.4, 1.0))")
    settled = "connected && viewWhole && !strokesPending().length && !strokes.length"
    p.wait("state && state.mode === 'FILL_PEN' && !state.refused && headerFind('join_fills') && " + settled)
    assert p.js("headerFind('join_fills').on") is True
    count = "print(json.dumps(oanim.data.layers.active.shape_count))"

    def bar(x0, y0, x1, y1):
        p.js("pen.stroke(%s)" % json.dumps([[x0 + (x1 - x0) * i / 40, y0 + (y1 - y0) * i / 40, 0.7] for i in range(41)]))
        p.wait(settled)
        time.sleep(0.2)
        return p.app_json(count)

    assert (bar(450, 350, 750, 350), bar(450, 600, 750, 600)) == (1, 2)
    p.js("window.oaTwo = oaShot(); true")
    assert bar(600, 320, 600, 630) == 1, "the two bars and what joins them are one shape"
    assert p.js("oaApart(oaTwo, oaShot(), 8)")[0] > 5000
    p.js("undoTap(); true")
    time.sleep(0.5)
    p.wait(settled)
    assert p.app_json(count) == 2 and p.js("oaApart(oaTwo, oaShot(), 8)")[0] == 0, "Undo gives the two back"
    p.js("headerSend(headerFind('join_fills'), false); true")
    p.wait("!headerFind('join_fills').on && !owned.size")
    p.wait("engineContext.setup.join_fills === false")
    p.js("pen.stroke(%s)" % json.dumps([[600, 320 + 8 * i, 0.7] for i in range(40)]))
    shapes = "JSON.stringify(engine({t: 'view_doc'}).doc).split('\"edges\"').length - 1"
    held = p.js(shapes)
    p.wait(settled)
    assert held == p.js(shapes) and p.app_json(count) == 3, ("a shape of its own, on the page at once", held)
    p.app("wm.set_draw(join_fills=True, fill_color=(0.2, 0.4, 0.8, 1.0))")
    time.sleep(0.3)
    assert bar(450, 350, 750, 350) == 4, "another colour is a new shape"
    p.js("window.oaA = oaShot(); ws.close(); true")
    p.wait("!connected")
    p.wait(settled)
    time.sleep(0.5)
    assert p.js("oaApart(oaA, oaShot(), 8)")[0] == 0, "what a new page shows"

    # Shown in its place and already joined as it is drawn, just as it is once lifted and once the app's own has come:
    # over a fill of its colour under line art, half see-through, with a thin tapered nib, mirrored, and on other frames.
    box = "l = layers.active\nl.add_primitive('BOX', [(-0.5, -0.2), (-0.1, 0.2)], fill=True)\n" \
          "l.set_shape_style(l.shape_count - 1, fill=(0.9, 0.6, 0.4, %r), has_outline=False)\n"
    over = "l.add_curve([(-0.6, 0.05), (0.0, 0.1), (0.6, 0.0)])\n"
    moved = ("doc.auto_key = True\ndoc.frame_current = 8\nl.location_x = 0.1\nl.rotation = 20\ndoc.frame_current = 9\n"
             "doc.frame_current = 8\nwm.set_edit_mode('EDIT_FRAME_0')\n")
    nib = ("for k, v in {'roundness': 0.3, 'angle': 40, 'drawStartTaper': 6, 'drawEndTaper': 6, 'stabilizeWindow': 20}.items():\n"
           "    ops.brush.setting_set(setting=k, value=str(v), target='TOOL')\n")
    cases = [("joined", "", 1.0, over), ("see-through", "", 0.5, over), ("nib", "", 1.0, nib),
             ("mirrored", "", 1.0, "ops.layer.mirror_x_set(on='1')\n"), ("moved", "", 1.0, over + moved),
             ("a drawing", "ops.layer.new_fbf_vector()", 1.0, "doc.frame_current = 1\n")]
    row = json.dumps([[560 + 5 * i, 500 + 60 * math.sin(i / 9), 0.4 + 0.004 * i] for i in range(90)])
    for name, first, alpha, more in cases:
        p.app("ops.wm.read_homefile(confirmed='1')\n" + first)
        time.sleep(0.2)
        p.app("ops.wm.tool_draw(mode='FILL_PEN')\nops.draw.preset_reset(name='Fill Pen')\nops.draw.preset_load(name='Fill Pen')\n"
              "wm.set_draw(fill_size=0.08, fill_color=(0.9, 0.6, 0.4, %r))\n" % alpha + box % alpha + more)
        time.sleep(0.4)
        p.wait("state && state.mode === 'FILL_PEN' && !state.refused && " + settled)
        gl, went, lift, error, first_ms, last_ms = p.js(r"""(async () => { const row = %s, e = (i) => pen.event(...row[i], i * 4), ms = [];
          pen.later(1000); window.oaBefore = oaShot(); penStart(e(0)); const gl = live.gl && live.local;
          for (let i = 1; i < row.length; i++) { penMove(e(i)); if (i %% 8 === 0) { const t = performance.now(); glRender(); ms.push(performance.now() - t); } }
          penFlush(); window.oaLive = oaShot(); penEnd(e(row.length - 1)); window.oaLifted = oaShot();
          return [gl, oaApart(oaBefore, oaLive, 8), oaApart(oaLive, oaLifted, 8), glCanvas.getContext('webgl2').getError(), ms[1], ms[ms.length - 1]]; })()""" % row)
        p.wait(settled)
        time.sleep(0.3)
        app = p.js("(() => { window.oaApp = oaShot(); return oaApart(oaLifted, oaApp, 8); })()")
        undone = p.js("(async () => { undoTap(); return oaApart(oaBefore, oaShot(), 8); })()")
        p.wait("!strokesPending().length")
        print("ipad page: fill", name, "changed", went[0], "live to lifted", lift, "lifted to the app's", app, "undone", undone,
              "ms a frame %.1f to %.1f" % (first_ms, last_ms))
        assert gl and error == 0 and went[0] > 3000, (name, gl, error, went)
        assert lift[0] == 0 and app[0] <= 0.002 * went[0] and undone[0] == 0, (name, lift, app, undone)

    # The Fill Eraser with its own Stabilization, changed on the page just before the stroke: its cut stays put at the
    # lift and once the app's has come, and is not the one it makes without.
    lifted = []
    wavy = json.dumps([[480 + 5 * i, 460 + 25 * math.sin(i / 2), 0.7] for i in range(60)])
    for window, mirror in ((0, False), (60, False), (0, True)):
        p.app("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FILL_ERASER')\nops.draw.preset_reset(name='Fill Eraser')\n"
              "ops.draw.preset_load(name='Fill Eraser')\nwm.set_draw(fill_size=0.05)\n" + box % 1.0 +
              ("l.add_primitive('BOX', [(0.1, -0.2), (0.5, 0.2)], fill=True)\nops.layer.mirror_x_set(on='1')\n" if mirror else ""))
        time.sleep(0.4)
        p.wait("state && state.mode === 'FILL_ERASER' && !state.refused && " + settled)
        gl, lift = p.js("""(async () => { const row = %s, e = (i) => pen.event(...row[i], i * 8); pen.later(1000);
          const item = headerFind('stabilize_window'); if (%d) headerSend(item, %d);
          penStart(e(0)); const gl = live.gl && live.local; for (let i = 1; i < row.length; i++) penMove(e(i));
          penFlush(); window.oaLive = oaShot(); penEnd(e(row.length - 1)); window.oaLifted = oaShot();
          return [gl, oaApart(oaLive, oaLifted, 8)]; })()""" % (wavy, window, window))
        p.wait(settled)
        time.sleep(0.3)
        app = p.js("oaApart(oaLifted, oaShot(), 8)")
        if window:
            lifted = p.js("oaApart(oaPlain, oaLifted, 8)")
        elif not mirror:
            p.js("window.oaPlain = oaLifted; 1")
        print("ipad page: Fill Eraser, Stabilization", window, "Mirror X" if mirror else "", "live to lifted", lift, "lifted to the app's", app)
        assert gl and lift[0] == 0 and app[0] == 0, (window, gl, lift, app)
    assert lifted[0] > 100, ("Stabilization changes the cut", lifted)


def timing_check(p):
    assert p.js("[timingOn, !!document.getElementById('timing')]") == [False, False], "off by default"
    p.js("timingSet(true)")
    p.js("pen.stroke(%s)" % json.dumps([[300 + 5 * i, 500, 0.5] for i in range(40)]))
    p.wait("timed && timed.line !== null")
    rows = p.js("[...document.getElementById('timing').children].map((c) => c.textContent)")
    assert len(rows) == 6 and rows[0].startswith("Pencil: ") and all(": " in r and not r.endswith(": ") for r in rows), rows
    p.js("timingSet(false)")
    assert p.js("!document.getElementById('timing') && timed === null"), "gone when turned off"


try:
    browser()
    found = os.path.exists(os.path.join(ROOT, "scripts", "ipad", "oa_engine.wasm"))
except RuntimeError:
    found = False
if not found:
    print("ipad page: skipped (no browser, or no engine built)")
else:
    with Page() as p:
        draw_ready(p)
        if not p.js("glOn"):
            print("ipad page: skipped (the browser has no WebGL2 here)")
        else:
            only = os.environ.get("OANIM_PAGE_CHECKS", "")
            for check in (samples_check, lift_check, brush_button_check, warm_check, paper_check, timing_check, guides_check, onion_check, raster_check, frames_check, follows_check, midline_check, connect_check, line_art_check, fill_check, lifted_shown_check):
                if only and check.__name__ not in only.split(','):
                    continue
                check(p)
                print("ipad page:", check.__name__, "ok")
            assert not p.console, p.console[:3]
