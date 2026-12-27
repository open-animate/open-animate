"""Whether a line on the iPad's page is the line the desktop draws: the same samples drawn on the page (in a real browser,
ipad_page.py) and pictured four times: the last frame before the Pencil lifts, just after it lifts, once the app's own
layer has come, and by the app's renderer at the same size and place.

    python tools/ipad_check/ipad_compare.py [--pens Ink,Pencil] [--shading solid|rendered] [--keep FOLDER]

For each pair: how many of the line's pixels are more than --over (of 255) apart, their share of the line's, the furthest
one, and the average over the line. Between the last frame and the lift the end's taper is the brush's own doing (the
desktop's line does the same), so what is apart further than --end pixels from the pen's last place is counted alone too.
`--camera`: with the camera's pixels one to one with the screen's, where Rendered shows them unfiltered (at any other zoom
the page filters them, and the desktop's picture here doesn't).
`--keep`: the pictures and their differences as PNGs.
"""

import argparse
import base64
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ipad_page import Page  # noqa: E402

JS = r"""
window.oaPictures = {};
/* (Drawn and read in one go: a browser clears the canvas once it has been shown.) */
window.oaPicture = (name) => {
  glRender();
  const g = glCanvas.getContext('webgl2'), w = glCanvas.width, h = glCanvas.height, b = new Uint8Array(w * h * 4);
  g.bindFramebuffer(g.FRAMEBUFFER, null);
  g.readPixels(0, 0, w, h, g.RGBA, g.UNSIGNED_BYTE, b);
  oaPictures[name] = b;
};
/* The app's picture, zlib's bytes in base64. */
window.oaGiven = async (name, text) => {
  const bytes = Uint8Array.from(atob(text), (c) => c.charCodeAt(0));
  const out = new Response(new Blob([bytes]).stream().pipeThrough(new DecompressionStream('deflate')));
  /* (Its first row is the top one, the page's the bottom.) */
  const b = new Uint8Array(await out.arrayBuffer()), h = glCanvas.height, n = b.length / h, o = new Uint8Array(b.length);
  for (let y = 0; y < h; y++) o.set(b.subarray(y * n, (y + 1) * n), (h - 1 - y) * n);
  oaPictures[name] = o;
};
/* Over the pixels either picture has ink in (unlike the corner's): [how many, apart, the furthest, the mean, apart far from the pen's end]. */
window.oaCompare = (a, b, over, end, far) => {
  const A = oaPictures[a], B = oaPictures[b], w = glCanvas.width;
  let ink = 0, apart = 0, most = 0, sum = 0, away = 0;
  for (let i = 0; i < A.length; i += 4) {
    let d = 0, on = false;
    for (let k = i; k < i + 3; k++) { d = Math.max(d, Math.abs(A[k] - B[k])); on = on || A[k] !== A[k - i] || B[k] !== A[k - i]; }
    if (!on) continue;
    ink++; sum += d; most = Math.max(most, d);
    if (d > over) {
      apart++;
      const n = i / 4, x = n % w, y = Math.floor(n / w);
      if ((x - end[0]) ** 2 + (y - end[1]) ** 2 > far * far) away++;
    }
  }
  return [ink, apart, most, sum / Math.max(ink, 1), away];
};
window.oaPng = (a, b) => {
  const A = oaPictures[a], B = b && oaPictures[b], w = glCanvas.width, h = glCanvas.height;
  const c = document.createElement('canvas'); c.width = w; c.height = h;
  const ctx = c.getContext('2d'), im = ctx.createImageData(w, h);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) for (let k = 0; k < 4; k++) {
    const f = ((h - 1 - y) * w + x) * 4 + k, t = (y * w + x) * 4 + k;
    im.data[t] = k === 3 ? 255 : B ? Math.min(255, 8 * Math.abs(A[f] - B[f])) : A[f];
  }
  ctx.putImageData(im, 0, 0);
  return c.toDataURL('image/png').split(',')[1];
};
window.oaPens = () => {
  const n = 90, all = [];
  for (let i = 0; i < n; i++) {
    const u = i / (n - 1);
    all.push([innerWidth * (0.3 + 0.4 * u), innerHeight * (0.5 + 0.12 * Math.sin(u * 8)), 0.25 + 0.7 * Math.sin(Math.PI * Math.min(u * 1.3, 1) * 0.8)]);
  }
  return all;
};
window.oaDraw = (all) => {
  const t0 = performance.now() + 1000;
  const e = (i) => ({ pointerId: 7, pointerType: 'pen', clientX: all[i][0], clientY: all[i][1], pressure: all[i][2], tiltX: 25,
                      tiltY: -10, button: 0, buttons: 1, timeStamp: t0 + i * 4 });
  penStart(e(0));
  if (!live || !live.gl) { penCancel(); return false; }
  for (let i = 1; i < all.length; i++) { penMove(e(i)); if (i % 2 === 0) glRender(); }
  oaPicture('live');
  penEnd(e(all.length - 1));
  oaPicture('lifted');
  return true;
};
true
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pens")
    parser.add_argument("--shading", default="solid,rendered")
    parser.add_argument("--over", type=int, default=8)
    parser.add_argument("--end", type=int, default=150)
    parser.add_argument("--camera", action="store_true")
    parser.add_argument("--keep")
    args = parser.parse_args()
    rows = []
    with Page() as p:
        p.app("doc.frame_current = 0\nops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')")
        p.ready()
        p.js(JS)
        pens = args.pens.split(",") if args.pens else p.app_json(
            "print(json.dumps([p['name'] for p in wm.draw_presets() if p['mode'] == 'FREEHAND']))")
        for shading in args.shading.split(","):
            p.js("Object.assign(render, {shading: %r, quality: 'high'}); true" % shading)
            for pen in pens:
                p.app("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')\n"
                      "ops.draw.preset_load(name=%r)" % pen)
                p.wait("state && engineContext && engineContext.setup && engineContext.setup.style.brush.preset === %s "
                       "&& strokesPending().length === 0" % json.dumps(pen))
                p.js("new Promise((ok) => setTimeout(ok, 300))")
                size = p.js("[glCanvas.width, glCanvas.height, devicePixelRatio]")
                if args.camera:
                    p.js("""(() => { const t = viewToCanvas, k = %r / 2 / (devicePixelRatio * t[0]);
                        V = { a: k, b: 0, c: 0, d: k, e: innerWidth / 2 - k * t[4], f: innerHeight / 2 - k * t[5] };
                        glRender(); return true; })()""" % p.app_json("print(json.dumps(doc.height))"))
                    p.js("new Promise((ok) => setTimeout(ok, 500))")
                line = p.js("oaPens()")
                if not p.js("oaDraw(%s)" % json.dumps(line)):
                    print("%-9s %-18s the page leaves this one to the app" % (shading, pen))
                    continue
                p.wait("strokesPending().length === 0 && !live && !strokes.length")
                p.js("new Promise((ok) => setTimeout(ok, 400))")
                p.js("oaPicture('came')")
                place = p.js("(() => { const t = viewToCanvas, d = devicePixelRatio, m = multiply(V, { a: t[0], b: t[1], c: "
                             "t[2], d: t[3], e: t[4], f: t[5] }); return [m.a * d, m.e * d, glCanvas.height - m.f * d]; })()")
                zoom, tx, ty = place
                w, h = size[0], size[1]
                desk = p.app("import base64, zlib\nr = _oanim.render_kept(%d, %d, %r, %r, %r, fresh=True, final=True, solid=%r, "
                             "plain=%r)\nprint(base64.b64encode(zlib.compress(r[0], 1)).decode())"
                             % (w, h, zoom, (w / 2 - tx) / zoom, (h / 2 - ty) / zoom, shading == "solid", shading == "solid"))
                p.js("oaGiven('desktop', %s)" % json.dumps(desk.strip().splitlines()[-1]))
                end = (line[-1][0] * size[2], h - line[-1][1] * size[2])
                for name, a, b in (("live to lifted", "live", "lifted"), ("lifted to the app's layer", "lifted", "came"),
                                   ("page to desktop", "came", "desktop")):
                    r = p.js("oaCompare(%r, %r, %d, [%r, %r], %d)" % (a, b, args.over, *end, args.end))
                    rows.append([shading, pen, name] + r)
                    print("%-9s %-18s %-26s ink %7d  apart %6d (%5.2f%%)  furthest %3d  mean %6.3f  away from the end %d"
                          % (shading, pen, name, r[0], r[1], r[1] * 100 / max(r[0], 1), r[2], r[3], r[4]), flush=True)
                if args.keep:
                    os.makedirs(args.keep, exist_ok=True)
                    for name, of in (("live", "'live'"), ("lifted", "'lifted'"), ("came", "'came'"),
                                     ("desktop", "'desktop'"), ("apart", "'came', 'desktop'")):
                        with open(os.path.join(args.keep, "%s_%s_%s.png" % (shading, pen.replace(" ", ""), name)),
                                  "wb") as f:
                            f.write(base64.b64decode(p.js("oaPng(%s)" % of)))
    return rows


if __name__ == "__main__":
    main()
