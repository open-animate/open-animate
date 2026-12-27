"""How fast the iPad's drawing page is, in a real browser against a private copy of the app (ipad_page.py).

    python tools/ipad_check/ipad_bench.py [FILE.oanim ...] [--pens Ink,Pencil] [--out times.json]
        [--against before.json] [--frames 90] [--rate 240]

For each document (none: an empty one) and pen, a long waving line is drawn as the Pencil sends it, a frame's samples at a
time, and each frame timed: `move` the samples into the engine, `draw` the render's work on the processor, `gpu` the
same with the picture finished. Then the lift, the layer coming back from the app (how long the page is held by it), Undo
and Redo there, erasing, and a pan and a pinch. Milliseconds: the middle one, the slowest twentieth, and the slowest.

This computer isn't an iPad: hold a run against another of the same computer (--against), not against an iPad's frame.
"""

import argparse
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ipad_page import Page  # noqa: E402

PENS = ["Ink", "Graphite Pencil", "Coloring In Brush", "Ink@200"]

JS = r"""
window.oaBench = (() => {
  const ctx = glCanvas.getContext('webgl2');
  const px = new Uint8Array(4);
  const finish = () => ctx.readPixels(0, 0, 1, 1, ctx.RGBA, ctx.UNSIGNED_BYTE, px);
  const frame = () => new Promise((ok) => requestAnimationFrame(ok));
  const sleep = (ms) => new Promise((ok) => setTimeout(ok, ms));
  const time = (f) => { const t = performance.now(); f(); return performance.now() - t; };
  let clock = 1000;
  const at = (u, wide = 0.32, high = 0.2) =>
    [innerWidth * (0.5 + wide * Math.sin(u * 9.1)), innerHeight * (0.5 + high * Math.sin(u * 13.7 + 0.4))];
  const event = (u, p, o) => {
    const [x, y] = at(u, o.wide, o.high);
    return { pointerId: 7, pointerType: 'pen', clientX: x, clientY: y, pressure: p, tiltX: 20, tiltY: -15, button: 0,
             buttons: o.eraser ? 32 : 1, timeStamp: clock };
  };
  async function stroke(o) {
    const per = Math.round(o.rate / 60), frames = o.frames, out = { down: 0, move: [], draw: [], gpu: [], up: 0 };
    const press = (u) => 0.35 + 0.5 * Math.abs(Math.sin(u * 11));
    clock += 500;
    finish();
    out.down = time(() => { penStart(event(0, 0.4, o)); glRender(); finish(); });
    out.gl = !!(live && live.gl);
    out.local = !!(live && live.local);
    for (let f = 1; f <= frames; f++) {
      const list = [];
      for (let k = 1; k <= per; k++) {
        clock += 1000 / o.rate;
        const u = ((f - 1) * per + k) / (frames * per) * (frames / 90);
        list.push(event(u, press(u), o));
      }
      const e = Object.assign({}, list[list.length - 1], { getCoalescedEvents: () => list });
      out.move.push(time(() => penMove(e)));
      const began = performance.now();
      glRender();
      out.draw.push(performance.now() - began);
      finish();
      out.gpu.push(performance.now() - began);
      if (f % 15 === 0) await frame();
    }
    if (glLiveFrame) { cancelAnimationFrame(glLiveFrame); glLiveFrame = 0; }
    if (!o.keep) { penCancel(); finish(); return out; }
    const views = viewTimes.length ? viewTimes[viewTimes.length - 1] : null;
    out.up = time(() => { penEnd(event(1, 0, o)); finish(); });
    const t = performance.now();
    while ((viewTimes[viewTimes.length - 1] === views) && performance.now() - t < 4000) await sleep(5);
    out.layer_wait = performance.now() - t;
    out.layer = viewTimes[viewTimes.length - 1];
    await sleep(150);
    return out;
  }
  async function undo() {
    const out = { undo: [], redo: [] };
    for (let i = 0; i < 4; i++) {
      out.undo.push(time(() => { undoTap(false); finish(); }));
      await sleep(250);
      out.redo.push(time(() => { undoTap(true); finish(); }));
      await sleep(250);
    }
    return out;
  }
  /* A frame of a pan or a pinch as the page does it (the render only where it draws one while the view moves), and the
   * render once it rests. */
  function moving(frames) {
    const was = { ...V }, out = { pan: [], pinch: [], rest: [] };
    const step = (list) => {
      list.push(time(() => { applyView(); if (glCamera) glRender(true); finish(); }));
      clearTimeout(glTimer);
      if (glMoveFrame) { cancelAnimationFrame(glMoveFrame); glMoveFrame = 0; }
    };
    for (let i = 0; i < frames; i++) {
      V = { ...was, e: was.e + 60 * Math.sin(i / 6), f: was.f + 40 * Math.sin(i / 9) };
      step(out.pan);
    }
    for (let i = 0; i < frames; i++) {
      const s = Math.exp(0.9 * Math.sin(i / 9)), x = innerWidth / 2, y = innerHeight / 2;
      V = multiply({ a: s, b: 0, c: 0, d: s, e: x - s * x, f: y - s * y }, was);
      step(out.pinch);
      if (i % 6 === 5) out.rest.push(time(() => { glRender(); finish(); }));
    }
    V = was;
    applyView();
    glRender();
    finish();
    return out;
  }
  return { stroke, undo, moving, finish, time };
})();
true
"""

START = r"""
def pick():
    doc.frame_current = 0
    plain = [l for l in layers.all() if l.type == 'VECTOR' and l.visible and not l.locked]
    if ACTIVE:
        plain = [l for l in plain if l.name == ACTIVE]
    for best in sorted(plain, key=lambda l: -l.point_count):
        layers.active = best
        ops.wm.tool_draw(mode='FREEHAND')
        if not _oanim.ipad_draw_refused():
            break
    print(json.dumps([best.name, _oanim.ipad_draw_refused(), len(layers.all()), best.point_count]))
pick()
"""


def stats(values):
    v = sorted(values)
    if not v:
        return None
    return [round(v[len(v) // 2], 2), round(v[min(len(v) - 1, int(len(v) * 0.95))], 2), round(v[-1], 2)]


def preset(page, pen):
    name, _, size = pen.partition("@")
    page.app("ops.draw.preset_load(name=%r)" % name)
    if size:
        page.app("wm.set_draw(line_width=%r / (doc.height * 0.5))" % float(size))
    # The page has the pen's setup and its brushes.
    page.js("new Promise((ok) => setTimeout(ok, 250))")
    page.wait("pcPreset === %s && engine({t: 'down', eraser: false, zoom: zoomOf(V)}).render && "
              "(engine({t: 'cancel'}), true)" % json.dumps(name), 20)


def bench(document, args):
    out = {}
    with Page(document=document, exe=args.exe, engine=args.engine) as p:
        picked = p.app_json("ACTIVE = %r\n" % args.layer + START)
        # (The app takes up a layer's own last tool a frame after it is picked.)
        time.sleep(0.2)
        p.app("ops.wm.tool_draw(mode='FREEHAND')")
        out["open"] = {"ready": round(p.ready() * 1000)}
        out["open"]["views"] = p.js("viewTimes.map((v) => v[0])")
        out["layer"] = picked
        if picked[1]:
            raise RuntimeError("can't draw: " + picked[1])
        p.wait("!state.refused && engineContext.setup")
        p.js(JS)
        if args.render != "solid":
            p.js("renderSet({shading: %s})" % json.dumps(args.render))
        out["pens"] = {}
        for pen in args.pens.split(","):
            preset(p, pen)
            opts = {"frames": args.frames, "rate": args.rate}
            r = p.js("oaBench.stroke(%s)" % json.dumps(dict(opts, frames=20)))  # (Shaders and brush pictures made.)
            r = p.js("oaBench.stroke(%s)" % json.dumps(dict(opts, keep=True)))
            n = len(r["draw"]) // 5
            slow = sorted(range(len(r["draw"])), key=lambda i: -r["draw"][i])[:3]
            out["pens"][pen] = {
                "slowest_frames": sorted(slow),
                "gl": r["gl"], "down": round(r["down"], 2), "move": stats(r["move"]), "draw": stats(r["draw"]),
                "gpu": stats(r["gpu"]), "end": stats([a + b for a, b in zip(r["move"][-n:], r["gpu"][-n:])]),
                "up": round(r["up"], 2), "layer_wait": round(r["layer_wait"]), "layer": (r["layer"] or [0])[0]}
        r = p.js("oaBench.undo()")
        out["undo"], out["redo"] = stats(r["undo"]), stats(r["redo"])
        r = p.js("oaBench.stroke(%s)" % json.dumps({"frames": args.frames // 2, "rate": args.rate, "eraser": True,
                                                    "keep": True}))
        out["erase"] = {"gl": r["gl"], "down": round(r["down"], 2), "move": stats(r["move"]), "draw": stats(r["draw"]),
                        "gpu": stats(r["gpu"]), "up": round(r["up"], 2)}
        r = p.js("oaBench.moving(30)")
        out["pan"], out["pinch"], out["rest"] = stats(r["pan"]), stats(r["pinch"]), stats(r["rest"])
        out["errors"] = len(p.console)
        if p.console:
            print(json.dumps(p.console[0])[:800], file=sys.stderr)
        if args.shot:
            p.screenshot(args.shot + "_" + os.path.basename(document or "empty") + ".png")
    return out


def flat(r, path=""):
    if isinstance(r, dict):
        for k, v in r.items():
            yield from flat(v, path + "/" + k)
    elif isinstance(r, (int, float)) and not isinstance(r, bool):
        yield path, [r]
    elif isinstance(r, list) and r and all(isinstance(v, (int, float)) for v in r):
        yield path, r


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("documents", nargs="*")
    ap.add_argument("--pens", default=",".join(PENS))
    ap.add_argument("--out")
    ap.add_argument("--against")
    ap.add_argument("--exe")
    ap.add_argument("--engine", help="a folder with another build of the engine")
    ap.add_argument("--layer", default="")
    ap.add_argument("--render", default="solid", choices=["solid", "rendered"])
    ap.add_argument("--frames", type=int, default=90)
    ap.add_argument("--rate", type=int, default=240)
    ap.add_argument("--shot")
    args = ap.parse_args()
    before = json.load(open(args.against)) if args.against else {}
    results = {}
    for d in args.documents or [None]:
        name = os.path.basename(d) if d else "empty"
        r = results[name] = bench(d, args)
        was = dict(flat(before.get(name, {})))
        print("== %s (%s)" % (name, r["layer"][0]))
        for path, v in flat(r):
            old = was.get(path)
            ratio = "   %.2fx" % (old[0] / v[0]) if old and v[0] else ""
            print("%-42s %s%s" % (path[1:], "  ".join("%8.2f" % x for x in v),
                                  ("   was " + " ".join("%.2f" % x for x in old) + ratio) if old else ""), flush=True)
    if args.out:
        json.dump(results, open(args.out, "w"), indent=1)


if __name__ == "__main__":
    main()
