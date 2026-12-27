/* Open Animate's drawing page for the iPad (Window > Draw on iPad... on the PC; scripts/modules/oanim/ipad.py is the
 * other side). The Pencil draws, fingers pan, zoom and turn the canvas; two fingers tapped undo, three redo. Each
 * stroke's samples go to Open Animate, whose own Stroke Pen makes the line and sends it back as it grows, so the line
 * shown is the line it will be; the canvas comes back as the frame's SVG once the stroke is in. The header and the
 * shelf are the PC's Draw header and shelf, both ways. */
'use strict';

const $ = (id) => document.getElementById(id);
const art = $('art'), overlay = $('overlay'), dabsCanvas = $('dabs'), view = $('view');
const toolStrip = $('tool-strip'), sharedStrip = $('shared-strip'), shelfTabs = $('shelf-tabs'), shelfTiles = $('shelf-tiles');
const popoverLayer = $('popover-layer');
/* Where a canvas's new pictures wait to go in (see canvasApply). */
const staging = document.createElement('div');
staging.id = 'art-staging';
staging.setAttribute('aria-hidden', 'true');
view.insertBefore(staging, art);
/* The frame as the engine's renderer draws it (the PC's renderer on WebGL2), over the canvas's white, when it can:
 * in place of the SVG. The size of the screen, in its pixels; moved by CSS while the view moves, drawn again at rest. */
const glCanvas = document.createElement('canvas');
glCanvas.id = 'gl';
view.insertBefore(glCanvas, dabsCanvas);

/* ---------------------------------------------------------------------------------------------------------------
 * The connection: the one-time key from the QR code's address. */

const params = new URLSearchParams(location.search);
const KEY = params.get('k') || localStorage.getItem('oa-key') || '';
if (params.get('k')) {
  try { localStorage.setItem('oa-key', KEY); } catch (e) { /* private browsing */ }
}

let ws = null, connected = false, state = null, tiles = {}, tileSize = 64;
let retry = 500;

function connect() {
  $('connect-screen').hidden = false;
  $('connect-text').textContent = KEY ? 'Connecting to Open Animate' : 'Scan the QR code in Open Animate';
  if (!KEY) return;
  ws = new WebSocket(`ws://${location.host}/ws?k=${encodeURIComponent(KEY)}`);
  ws.onopen = () => {
    connected = true;
    retry = 500;
    brushAsked.clear();
    grainAsked.clear();
    if (glOn) viewOn();
  };
  ws.binaryType = 'arraybuffer';
  ws.onmessage = (e) => {
    if (typeof e.data !== 'string') {
      viewBytes(new Uint8Array(e.data));
      return;
    }
    let m;
    try { m = JSON.parse(e.data); } catch (err) { return; }
    receive(m);
  };
  ws.onclose = () => {
    connected = false;
    penCancel(false);
    strokes = [];
    dirty();
    $('connect-screen').hidden = false;
    $('connect-text').textContent = 'Not connected: is Draw on iPad still on in Open Animate?';
    setTimeout(connect, retry);
    retry = Math.min(retry * 2, 5000);
  };
}

/* Messages that change the settings carry this page's id and a number: Open Animate's state and engine messages say
 * the last number of this page's they had handled ("acked"), and until then the page's own values are what it shows
 * and draws with (it owns them meanwhile). */
const PAGE_ID = Math.random().toString(36).slice(2, 12);
const SETTING_MESSAGES = new Set(['header', 'set', 'keep', 'preset', 'preset_reset', 'brush', 'brush_recent']);
let settingSeq = 0;

/* Sends `m`; answers its number when it changes the settings. */
function send(m) {
  if (SETTING_MESSAGES.has(m.t)) {
    m.page = PAGE_ID;
    m.seq = ++settingSeq;
  }
  if (ws && ws.readyState === 1) ws.send(JSON.stringify(m));
  return m.seq || 0;
}

/* ---------------------------------------------------------------------------------------------------------------
 * The view: canvas pixels to the screen, x' = a x + c y + e, y' = b x + d y + f. */

let canvasW = 0, canvasH = 0, docHeight = 1080;
let V = { a: 1, b: 0, c: 0, d: 1, e: 0, f: 0 };
let fitted = false;

const apply = (m, x, y) => [m.a * x + m.c * y + m.e, m.b * x + m.d * y + m.f];
const zoomOf = (m) => Math.hypot(m.a, m.b);
function invert(m) {
  const det = m.a * m.d - m.b * m.c || 1e-9;
  return { a: m.d / det, b: -m.b / det, c: -m.c / det, d: m.a / det,
           e: (m.c * m.f - m.d * m.e) / det, f: (m.b * m.e - m.a * m.f) / det };
}
function multiply(p, q) {
  return { a: p.a * q.a + p.c * q.b, b: p.b * q.a + p.d * q.b, c: p.a * q.c + p.c * q.d, d: p.b * q.c + p.d * q.d,
           e: p.a * q.e + p.c * q.f + p.e, f: p.b * q.e + p.d * q.f + p.f };
}

function fitView() {
  const top = toolStrip.getBoundingClientRect().bottom || 0;
  const bottom = $('shelf').getBoundingClientRect().top || innerHeight;
  const w = innerWidth, h = Math.max(bottom - top, 50);
  const s = Math.min(w / canvasW, h / canvasH) * 0.92;
  V = { a: s, b: 0, c: 0, d: s, e: (w - canvasW * s) / 2, f: top + (h - canvasH * s) / 2 };
  applyView();
}

function applyView() {
  art.style.transform = `matrix(${V.a},${V.b},${V.c},${V.d},${V.e},${V.f})`;
  staging.style.transform = art.style.transform;
  if (glOn) {
    if (glCamera) glMoveSoon();
    else { glPlace(); glSoon(); }
  }
  dirty();
}

/* ---------------------------------------------------------------------------------------------------------------
 * The frame drawn by the engine: Open Animate sends the document a layer at a time ("view"), the engine works the
 * frame out and renders it as the PC does, at the screen's own pixels. */

let glOn = false;
let glView = null;          // the view the last render was made at
let viewToCanvas = null;    // document to canvas pixels, [a, b, c, d, e, f]
let glTimer = 0;
/* The last render showed the camera's pixels (Rendered, or Solid zoomed out): the engine keeps the camera canvas, so a
 * view that moves is drawn again every frame (only refiltered), not stretched till it rests. */
let glCamera = false;
let glMoveFrame = 0;
const grainAsked = new Set();   // papers on their way

function grainsWant(names) {
  for (const name of names || []) {
    if (!grainAsked.has(name)) { grainAsked.add(name); send({ t: 'grain_want', name }); }
  }
}
/* Until the engine has every layer: Open Animate's picture of the frame, shown in the canvas's place. */
let viewWhole = false;
const standin = document.createElement('img');
standin.style.cssText = 'display:block;width:100%;height:100%';
/* The view messages, taken in order (one with layers kept here waits for them to be read). */
let viewQueue = Promise.resolve();
/* Brushes the view's lines are stamped with, by hash: their names, to ask Open Animate for them. */
const viewBrushes = new Map();
const viewTimes = [];

function glStart() {
  const g = engine({ t: 'gl', canvas: '#gl' });
  if (!g || !g.ok) return;
  glOn = true;
  /* The SVG canvas goes: the canvas's white stays under the render, its edge and shadow the frame's. */
  art.textContent = '';
  svgRoot = null;
  if (connected) viewOn();
}

/* Open Animate sends views from now on, leaving out the layers kept here from earlier visits. */
async function viewOn() {
  viewWhole = false;
  viewRectSent = null;
  const have = await layersKeptHashes();
  if (connected) send({ t: 'view_on', have });
}

/* This iPad's own Viewport Shading (Options > Render), kept here: Solid (with Clip Line Art Lines) or Rendered (with
 * its Quality), as a PC viewport's. Solid at first, as a PC viewport is. */
const RENDER_DEFAULT = { shading: 'solid', lineArt: true, quality: 'default' };
let render = Object.assign({}, RENDER_DEFAULT);
try {
  const kept = JSON.parse(localStorage.getItem('oa-render'));
  if (kept && typeof kept === 'object') {
    if (kept.shading === 'solid' || kept.shading === 'rendered') render.shading = kept.shading;
    if (typeof kept.lineArt === 'boolean') render.lineArt = kept.lineArt;
    if (['fast', 'default', 'high'].includes(kept.quality)) render.quality = kept.quality;
  }
} catch (e) { /* not kept */ }

function renderSet(change) {
  Object.assign(render, change);
  try { localStorage.setItem('oa-render', JSON.stringify(render)); } catch (e) { /* not kept */ }
  popoverRefresh();
  if (glOn) glRender();
}

/* At rest: the view moved, the render follows once it stops. */
function glSoon(ms = 120) {
  clearTimeout(glTimer);
  glTimer = setTimeout(() => glRender(), ms);
}

/* The view moved with the camera's pixels shown: drawn at the next frame, and once more when it rests. */
function glMoveSoon() {
  if (glMoveFrame) return;
  glMoveFrame = requestAnimationFrame(() => {
    glMoveFrame = 0;
    glRender(true);
  });
}

/* ---------------------------------------------------------------------------------------------------------------
 * Timing (Options > Show Timing, off by default): what the last stroke took on this iPad, in a corner. How many
 * samples the Pencil sent, how many frames were drawn and the longest wait between two, how long one takes to draw, how
 * old the newest sample is by the time the line with it is drawn, and how long lifting and Open Animate's own line took.
 * (The screen shows a frame later still, and the GPU may finish it after: neither can be asked about here.) */

let timingOn = localStorage.getItem('oa-timing') === '1';
let timed = null, timingBox = null;

function timingSet(on) {
  timingOn = on;
  try { localStorage.setItem('oa-timing', on ? '1' : '0'); } catch (e) { /* not kept */ }
  timed = null;
  timingShow();
}

function timingStart() {
  timed = timingOn ? { from: performance.now(), events: 0, samples: 0, newest: 0, frames: [], gaps: [], late: [],
                       last: 0, lift: null, up: 0, line: null } : null;
}

function timingSamples(e, count) {
  if (!timed) return;
  timed.events++;
  timed.samples += count;
  timed.newest = e.timeStamp;
}

/* A frame of the stroke drawn, begun at `t0`. */
function timingFrame(t0) {
  if (!timed || !penDown) return;
  const now = performance.now();
  if (timed.last) timed.gaps.push(now - timed.last);
  timed.last = now;
  timed.frames.push(now - t0);
  if (timed.newest) timed.late.push(now - timed.newest);
  timed.newest = 0;
}

function timingLift(t0) {
  if (!timed) return;
  timed.up = performance.now();
  timed.lift = timed.up - t0;
  timingShow();
}

/* Open Animate's own layers for it have come. */
function timingLine() {
  if (!timed || !timed.up || timed.line !== null) return;
  timed.line = performance.now() - timed.up;
  timingShow();
}

function timingRows() {
  if (!timed) return ['Draw a stroke'];
  const t = timed;
  const seconds = Math.max(((t.up || performance.now()) - t.from) / 1000, 0.001);
  const ms = (v) => (v < 10 ? v.toFixed(1) : Math.round(v)) + ' ms';
  const middle = (a) => a.slice().sort((x, y) => x - y)[Math.floor(a.length / 2)];
  const spread = (a) => (a.length ? ms(middle(a)) + ', longest ' + ms(Math.max(...a)) : 'none');
  return [
    `Pencil: ${Math.round(t.samples / seconds)} samples a second, ${(t.samples / Math.max(t.events, 1)).toFixed(1)} an event`,
    `Frames: ${Math.round(t.frames.length / seconds)} a second, longest wait ${t.gaps.length ? ms(Math.max(...t.gaps)) : 'none'}`,
    'Drawing one: ' + spread(t.frames),
    'Pencil to drawn: ' + spread(t.late),
    'Lifting: ' + (t.lift === null ? '' : ms(t.lift)),
    "Open Animate's line: " + (t.line === null ? '' : ms(t.line)),
  ];
}

function timingShow() {
  if (!timingOn) {
    if (timingBox) timingBox.remove();
    timingBox = null;
    return;
  }
  if (!timingBox) {
    timingBox = el('div', '');
    timingBox.id = 'timing';
    $('stage').append(timingBox);
  }
  timingBox.replaceChildren(...timingRows().map((row) => el('div', '', row)));
}

/* `moving`: a pinch or pan going on, the engine's kept canvas shown even where it would draw a new one, which it
 * draws at rest. */
function glRender(moving = false) {
  clearTimeout(glTimer);
  /* (With every sample come so far in the line.) */
  if (penDown) penFlush();
  if (glLiveFrame) { cancelAnimationFrame(glLiveFrame); glLiveFrame = 0; }
  if (!glOn || !viewToCanvas || !canvasW) return;
  const dpr = devicePixelRatio || 1;
  const w = Math.round(innerWidth * dpr), h = Math.round(innerHeight * dpr);
  if (glCanvas.width !== w || glCanvas.height !== h) { glCanvas.width = w; glCanvas.height = h; }
  const t = viewToCanvas;
  const m = multiply(V, { a: t[0], b: t[1], c: t[2], d: t[3], e: t[4], f: t[5] });
  /* The screen's pixels, y up from the bottom, as the renderer's are. */
  const toPixels = [m.a * dpr, -m.b * dpr, m.c * dpr, -m.d * dpr, m.e * dpr, h - m.f * dpr];
  const t0 = performance.now();
  /* A stroke the engine draws as it goes is in the picture: a line laid over it, an eraser's cut in it. */
  const r = engine({ t: 'render', w, h, to_pixels: toPixels, background: true, guides: true,
                     live: warming || !!(penDown && live && live.gl), shading: render.shading, line_art: render.lineArt,
                     camera_quality: render.quality, moving });
  if (r && r.error) return;
  timingFrame(t0);
  glCamera = !!(r && r.camera);
  glView = Object.assign({}, V);
  glPlace();
  viewRectSend();
  if (moving) glSoon();
  /* Something it stood in for (a new line's stamps): drawn again shortly. */
  if (r && r.complete === false) glSoon(30);
}

/* The first line drawn with a brush waited up to 100 ms on its first frame, the GPU making ready what draws it: a short
 * one is drawn and taken back as soon as the brush is here, before the screen is next shown, while nothing is touched. */
let warming = false, warmTimer = 0;
const warmed = new Set();

function warmSoon() {
  clearTimeout(warmTimer);
  warmTimer = setTimeout(warm, 200);
}

function warm() {
  if (!glOn || !engineContext || !engineContext.setup || !viewToCanvas || !viewWhole) return;
  if (penDown || touches.size) { warmSoon(); return; }
  /* Trim at Line Art's areas, worked out anew when the line art changed: here, not as the next line begins. */
  if (engineContext.setup.line_art_trim) engine({ t: 'areas' });
  const key = JSON.stringify([engineContext.brushes, render]);
  if (warmed.has(key)) return;
  const down = engine({ t: 'down', eraser: false, zoom: zoomOf(V) });
  if (down && down.local && down.render && down.r === undefined) {
    warmed.add(key);
    const s = [];
    for (let i = 0; i < 12; i++) s.push([canvasW * (0.4 + i * 0.015), canvasH * 0.5, 0.5, 0, 0, i / 120]);
    engine({ t: 'move', s, quiet: true });
    warming = true;
    glRender();
    warming = false;
  }
  engine({ t: 'cancel' });
  if (warmed.has(key)) glRender();
}

/* The stroke being drawn shown again at the next frame (once a frame however many samples came). */
let glLiveFrame = 0;
function glLiveSoon() {
  if (glLiveFrame) return;
  glLiveFrame = requestAnimationFrame(() => {
    glLiveFrame = 0;
    if (penDown && live && live.gl) glRender();
  });
}

/* What of the canvas shows (canvas pixels) and the screen's pixels a canvas pixel takes, to Open Animate when it
 * changed by more than a little: raster layers come for it (their tiles on screen, at the detail it needs). */
let viewRectSent = null;

function viewRectSend() {
  if (!connected) return;
  const inv = invert(V);
  const xs = [], ys = [];
  for (const [x, y] of [[0, 0], [innerWidth, 0], [0, innerHeight], [innerWidth, innerHeight]]) {
    const p = apply(inv, x, y);
    xs.push(p[0]);
    ys.push(p[1]);
  }
  const rect = [Math.min(...xs), Math.min(...ys), Math.max(...xs), Math.max(...ys)];
  const scale = Math.sqrt(Math.abs(V.a * V.d - V.b * V.c)) * (devicePixelRatio || 1);
  const was = viewRectSent;
  const w = rect[2] - rect[0], h = rect[3] - rect[1];
  if (was && Math.abs(Math.log(scale / was.scale)) < 0.1 &&
      rect.every((v, i) => Math.abs(v - was.rect[i]) < 0.1 * (i % 2 ? h : w))) return;
  viewRectSent = { rect, scale };
  send({ t: 'view_rect', rect, scale });
}

/* The last render where the view now puts it, cut to the frame. */
function glPlace() {
  if (!glView) return;
  const d = multiply(V, invert(glView));
  glCanvas.style.transform = `matrix(${d.a},${d.b},${d.c},${d.d},${d.e},${d.f})`;
  const corners = [[0, 0], [canvasW, 0], [canvasW, canvasH], [0, canvasH]].map(([x, y]) => apply(glView, x, y));
  glCanvas.style.clipPath = `polygon(${corners.map((p) => `${p[0]}px ${p[1]}px`).join(',')})`;
}

/* A view whose layers ("blob") come next, as a binary message. */
let viewWaiting = null;

function viewReceive(m) {
  if (!glOn) return;
  if (m.blob && m.blob.length) {
    viewWaiting = m;
    return;
  }
  viewQueue = viewQueue.then(whenPenUp).then(() => viewTake(m, null)).catch(() => send({ t: 'view_full' }));
}

function viewBytes(bytes) {
  const m = viewWaiting;
  viewWaiting = null;
  if (!m || !glOn) return;
  viewQueue = viewQueue.then(whenPenUp).then(() => viewTake(m, bytes)).catch(() => send({ t: 'view_full' }));
}

async function viewTake(m, bytes) {
  if (!glOn) return;
  /* The layers sent (CBOR, as "blob" lists them), and those it left out because they are kept here, read back in. */
  const blob = (m.blob || []).slice();
  const parts = bytes ? [bytes] : [];
  const stored = Object.keys(m.stored || {});
  if (stored.length) {
    const kept = await layersKept(m.stored);
    for (const id of stored) {
      const layer = kept.get(id);
      if (!layer) {
        /* Gone from here meanwhile (cleared, or pruned): everything sent again. */
        layersForget();
        send({ t: 'view_full' });
        return;
      }
      blob.push([Number(id), layer.length]);
      parts.push(layer);
    }
    /* (The Pencil may have come down while they were read.) */
    await whenPenUp();
  }
  if (blob.length) {
    let size = 0;
    for (const p of parts) size += p.length;
    const all = parts.length === 1 ? parts[0] : new Uint8Array(size);
    if (parts.length > 1) {
      let at = 0;
      for (const p of parts) { all.set(p, at); at += p.length; }
    }
    engineBlob(all);
  }
  for (const b of m.brushes || []) viewBrushes.set(b.hash, b.name);
  const began = performance.now();
  const a = engine(Object.assign({}, m, { t: 'view', blob, stored: undefined,
                                           pending: strokesPending(m.strokes, m.undos) }));
  /* How long each view took the engine (for measuring): all of it, and its own parts (layers, put together, frame). */
  viewTimes.push([Math.round(performance.now() - began), a && a.ms]);
  if (viewTimes.length > 50) viewTimes.shift();
  if (bytes && m.hashes) layersKeep(m.blob, bytes, m.hashes);
  if (m.more) send({ t: 'view_more' });
  if (!a || a.error || (a.ok === false && !m.more)) {
    send({ t: 'view_full' });
    return;
  }
  for (const hash of a.want_brushes || []) brushWant(hash);
  if (a.ok === false) {
    /* Many new layers (another document): Open Animate's picture until they are in. */
    if (viewWhole) {
      viewWhole = false;
      send({ t: 'view_waiting' });
    }
    return;
  }
  grainsWant(a.want);
  viewToCanvas = m.to_canvas;
  canvasShown(m);
  glRender();
  if (!strokesPending(m.strokes, m.undos).length) timingLine();
  if (!viewWhole) {
    viewWhole = true;
    standin.remove();
    send({ t: 'view_ready' });
  }
  warmSoon();
}

/* Open Animate's picture of the frame (until the engine has every layer), in the canvas's place. */
function standinReceive(m) {
  if (!glOn || viewWhole) return;
  canvasShown(m);
  standin.src = 'data:image/png;base64,' + m.png;
  if (standin.parentNode !== art) art.appendChild(standin);
}

/* ---------------------------------------------------------------------------------------------------------------
 * Layers the engine has read, kept on the iPad under a hash of what each is (IndexedDB), so a document opened again
 * comes from Open Animate as only the layers changed since. The least lately used go past LAYERS_KEPT. */

const LAYERS_KEPT = 20000;
let layerDb = null;

function layerDbOpen() {
  if (!layerDb) {
    layerDb = new Promise((ok) => {
      try {
        /* 2: layers as CBOR bytes (1 kept them as objects). */
        const r = indexedDB.open('oa_layers', 2);
        r.onupgradeneeded = () => {
          if (r.result.objectStoreNames.contains('layers')) r.result.deleteObjectStore('layers');
          r.result.createObjectStore('layers').createIndex('used', 'used');
        };
        r.onsuccess = () => ok(r.result);
        r.onerror = () => ok(null);
      } catch (e) { ok(null); }
    });
  }
  return layerDb;
}

async function layersKeptHashes() {
  const db = await layerDbOpen();
  if (!db) return [];
  return new Promise((ok) => {
    try {
      const q = db.transaction('layers').objectStore('layers').getAllKeys();
      q.onsuccess = () => ok(q.result || []);
      q.onerror = () => ok([]);
    } catch (e) { ok([]); }
  });
}

/* The layers kept (their CBOR bytes) under `stored`'s hashes ({id: hash}), by id: those used now marked so. */
async function layersKept(stored) {
  const db = await layerDbOpen();
  const out = new Map();
  if (!db) return out;
  return new Promise((ok) => {
    try {
      const tx = db.transaction('layers', 'readwrite');
      const store = tx.objectStore('layers');
      const now = Date.now();
      for (const [id, hash] of Object.entries(stored)) {
        const q = store.get(hash);
        q.onsuccess = () => {
          if (q.result) {
            out.set(id, q.result.layer);
            q.result.used = now;
            store.put(q.result, hash);
          }
        };
      }
      tx.oncomplete = () => ok(out);
      tx.onerror = tx.onabort = () => ok(out);
    } catch (e) { ok(out); }
  });
}

/* The layers a view sent (`blob`'s [[id, bytes]] through `bytes`), each kept under its hash. */
async function layersKeep(blob, bytes, hashes) {
  const db = await layerDbOpen();
  if (!db) return;
  try {
    const tx = db.transaction('layers', 'readwrite');
    const store = tx.objectStore('layers');
    const now = Date.now();
    let at = 0;
    for (const [id, size] of blob) {
      const hash = hashes[id];
      if (hash) store.put({ layer: bytes.slice(at, at + size), used: now }, hash);
      at += size;
    }
    tx.oncomplete = () => layersPrune(db);
  } catch (e) { /* full, or private browsing: sent again next visit */ }
}

function layersPrune(db) {
  try {
    const store = db.transaction('layers', 'readwrite').objectStore('layers');
    const c = store.count();
    c.onsuccess = () => {
      let over = c.result - LAYERS_KEPT;
      if (over <= 0) return;
      const q = store.index('used').openCursor();
      q.onsuccess = () => {
        const cur = q.result;
        if (!cur || over-- <= 0) return;
        cur.delete();
        cur.continue();
      };
    };
  } catch (e) { /* left for next time */ }
}

async function layersForget() {
  const db = await layerDbOpen();
  if (!db) return;
  try { db.transaction('layers', 'readwrite').objectStore('layers').clear(); } catch (e) { /* as it was */ }
}

/* ---------------------------------------------------------------------------------------------------------------
 * Drawing what isn't the canvas's SVG: onion skins, the line being drawn, the pen's tip, the width circle. */

let onion = [];
let guides = null;            // the drawing guides and the Mirror X axis (the "guides" message)
/* The lines drawn here that the canvas doesn't show yet, oldest first: the one being drawn and those lifted whose
 * canvas hasn't come (Open Animate sends none while a line is being drawn, so lines drawn fast one after another wait
 * for it together). Each is the line as Open Animate has made it so far, and raw, the samples sent: those it hasn't
 * answered yet are drawn as the pen's tip until it is done with the line. done is the count of strokes the canvas
 * must have made to show it. */
let strokes = [];
let strokeSeq = 0;
let live = null;         // the line being drawn
function newStroke(erasing) {
  return { id: ++strokeSeq, kind: '', color: [0, 0, 0, 1], pts: [], own: false, dabs: new Map(), n: 0, raw: [], erasing, done: null };
}
function strokeById(id) {
  return strokes.find((s) => s.id === id);
}
function strokeDrop(s) {
  strokes = strokes.filter((x) => x !== s);
  if (live === s) live = null;
  dirty();
}
let hover = null;        // the Pencil hovering: [x, y] on the screen
let drawQueued = false;

function dirty() {
  if (!drawQueued) {
    drawQueued = true;
    requestAnimationFrame(redraw);
  }
}

function sizeCanvases() {
  const dpr = devicePixelRatio || 1;
  for (const c of [overlay, dabsCanvas]) {
    const w = Math.round(innerWidth * dpr), h = Math.round(innerHeight * dpr);
    if (c.width !== w || c.height !== h) { c.width = w; c.height = h; }
  }
  dirty();
}

function rgba(c, alpha = 1) {
  return `rgba(${Math.round(c[0] * 255)},${Math.round(c[1] * 255)},${Math.round(c[2] * 255)},${c[3] * alpha})`;
}

/* A line of varying width (flat [x, y, half width, opacity] in `m`'s space), round at every point as the renderer's:
 * capsules filled together, each run of one opacity at once so they don't darken where they overlap. */
function drawVarLine(ctx, pts, color, m, stride = 4) {
  const n = Math.floor(pts.length / stride);
  if (n === 0) return;
  const z = zoomOf(m);
  const level = (i) => (stride > 3 ? Math.round(Math.min(Math.max(pts[i * stride + 3], 0), 1) * 32) / 32 : 1);
  let i = 0;
  while (i < n) {
    const o = level(i);
    ctx.beginPath();
    let j = i;
    for (; j < n; j++) {
      if (j > i && level(j) !== o) break;
      const [x0, y0] = apply(m, pts[j * stride], pts[j * stride + 1]);
      const r0 = Math.max(pts[j * stride + 2] * z, 0.35);
      ctx.moveTo(x0 + r0, y0);
      ctx.arc(x0, y0, r0, 0, Math.PI * 2, false);
      if (j + 1 < n) {
        const [x1, y1] = apply(m, pts[(j + 1) * stride], pts[(j + 1) * stride + 1]);
        const r1 = Math.max(pts[(j + 1) * stride + 2] * z, 0.35);
        const dx = x1 - x0, dy = y1 - y0, len = Math.hypot(dx, dy);
        if (len > 1e-6) {
          const nx = -dy / len, ny = dx / len;
          let q = [[x0 + nx * r0, y0 + ny * r0], [x1 + nx * r1, y1 + ny * r1], [x1 - nx * r1, y1 - ny * r1], [x0 - nx * r0, y0 - ny * r0]];
          let area = 0;
          for (let k = 0; k < 4; k++) {
            const p = q[k], s = q[(k + 1) % 4];
            area += p[0] * s[1] - s[0] * p[1];
          }
          /* One way round, as the arcs go, so filled together they make one shape (nonzero). */
          if (area < 0) q = q.reverse();
          ctx.moveTo(q[0][0], q[0][1]);
          for (let k = 1; k < 4; k++) ctx.lineTo(q[k][0], q[k][1]);
          ctx.closePath();
        }
      }
    }
    ctx.fillStyle = rgba(color, o);
    ctx.fill('nonzero');
    /* The next run starts where this one stopped, so the line has no gap. */
    i = j === i ? i + 1 : j;
  }
}

function penHalfWidth() {
  /* The line's half width in canvas pixels, as the header has it (the tip drawn before Open Animate's line comes). */
  if (!state) return 1;
  const z = zoomOf(V);
  const px = state.settings.size_view ? state.size_px / z : state.size_px * canvasH / docHeight;
  return Math.max(px * 0.5, 0.5);
}

/* The brush engine's random numbers (gpu/brush_dabs.cc), so the tip's stamps turn, size and scatter as the brush's. */
function hash32(x) {
  x = (x ^ (x >>> 16)) >>> 0;
  x = Math.imul(x, 0x7feb352d) >>> 0;
  x = (x ^ (x >>> 15)) >>> 0;
  x = Math.imul(x, 0x846ca68b) >>> 0;
  return (x ^ (x >>> 16)) >>> 0;
}
const random01 = (seed, i) => (hash32((seed ^ hash32((i + 0x9e3779b9) >>> 0)) >>> 0) & 0xffffff) / 0x1000000;
function smoothNoise(seed, x) {
  const f = Math.floor(x), t = x - f, i = (f | 0) >>> 0;
  const a = random01(seed, i) * 2 - 1, b = random01(seed, (i + 1) >>> 0) * 2 - 1;
  return a + (b - a) * t * t * (3 - 2 * t);
}
function rgbToHsv(r, g, b) {
  const mx = Math.max(r, g, b), mn = Math.min(r, g, b), d = mx - mn;
  let h = 0;
  if (d > 0) {
    h = (mx === r ? (g - b) / d : mx === g ? 2 + (b - r) / d : 4 + (r - g) / d) / 6;
    h -= Math.floor(h);
  }
  return [h, mx > 0 ? d / mx : 0, mx];
}
function hsvToRgb(h, s, v) {
  h = (h - Math.floor(h)) * 6;
  const i = Math.floor(h) % 6, f = h - Math.floor(h);
  const p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
  return [[v, t, p], [q, v, p], [p, v, t], [p, q, v], [t, p, v], [v, p, q]][i];
}

/* The tip's width and opacity at a pressure, as the Stroke Pen's (ink_stroke.cc): the pen's pressure curve, its
 * least size and, with opacity from pressure, its least opacity. */
function tipPoint(p) {
  const st = state.settings, curve = st.pressure_curve || [0.25, 0.25, 0.75, 0.75];
  const c = curveAt(curve, Math.min(Math.max(p, 0), 1));
  const size = st.min_size + (1 - st.min_size) * (st.use_pressure ? c : 1);
  const opacity = st.opacity_pressure && state.mode === 'FREEHAND' ? st.min_opacity + (1 - st.min_opacity) * c : 1;
  return [size, opacity];
}

/* A brushed line's tip ([x, y, half width, opacity] in canvas pixels, from `along` pixels into the line) as stamps of
 * the brush, laid as brush_stroke lays them (the brush button's preview says which images and how), added to `out`
 * as a line of dabs; false for a plain line. The stamps are numbered on from the line sent back, with its seed, so
 * each gets the random turn, size and place the line will give it there. */
function stampsTip(s, tip, along, out) {
  const b = brushPreview;
  if (!state || state.mode !== 'FREEHAND' || !b || b.kind !== 'dabs' || !b.tip || !b.images.length) return false;
  const t = b.tip, br = t.brush || {}, ids = b.images.map((im) => String(im.id)), n = ids.length;
  const c = state.settings.line_color;
  const seed = s.seed !== undefined ? s.seed : hash32(Math.imul(s.id, 2654435761) >>> 0);
  const shapeDyn = br.shapeDynamics !== false, scatterOn = br.scattering !== false, colorOn = br.colorDynamics !== false;
  const drift = colorOn && (br.hueDrift || br.satDrift || br.valDrift);
  const hsv = rgbToHsv(c[0], c[1], c[2]);
  const wave = Math.max(br.sizeVariationScale || 0.3, 0.001) * canvasH;
  const fromStart = s.n === 0;
  const dabs = new Map();
  const u0 = t.flip_x ? 1 : 0, u1 = 1 - u0, v0 = t.flip_y ? 1 : 0, v1 = 1 - v0;
  /* One stamp, as brush_stroke's: its middle, size, turn on the canvas (y runs down, so the document's turns run the
   * other way) and squash, its image and premultiplied colour. */
  const stamp = (x, y, size, angle, squash, image, col) => {
    const aspect = t.aspects[image] > 0 ? t.aspects[image] : 1;
    /* Squashed across, or above 1 stretched along (as the app's stamps). */
    const hx = (aspect >= 1 ? size * 0.5 : size * 0.5 * aspect) * Math.max(squash, 1);
    const hy = (aspect >= 1 ? size * 0.5 / aspect : size * 0.5) * Math.min(squash, 1);
    const ca = Math.cos(angle), sa = Math.sin(angle);
    const ax = [ca * hx, sa * hx], ay = [sa * hy, -ca * hy];
    const v = (px, py, u, w) => [px, py, u, w, ...col];
    const tl = v(x - ax[0] + ay[0], y - ax[1] + ay[1], u0, v0), tr = v(x + ax[0] + ay[0], y + ax[1] + ay[1], u1, v0);
    const bot = v(x + ax[0] - ay[0], y + ax[1] - ay[1], u1, v1), bl = v(x - ax[0] - ay[0], y - ax[1] - ay[1], u0, v1);
    const key = ids[image], list = dabs.get(key) || [];
    list.push(...tl, ...tr, ...bot, ...tl, ...bot, ...bl);
    dabs.set(key, list);
  };
  /* A place on the line: `a` pixels along it, `dx, dy` the way it runs, `h` its half width, `o` its opacity. */
  let place = fromStart ? 0 : s.places || 0;
  const dab = (x, y, a, dx, dy, h, o) => {
    const order = place++, id = Math.imul(order, 32) >>> 0;
    const width = 2 * h;
    let size = width, angle = -t.angle;
    if (shapeDyn) {
      if (br.sizeVariationAmp > 0) size *= Math.max(0, 1 + br.sizeVariationAmp * smoothNoise((seed ^ 0xa511e9b3) >>> 0, a / wave));
      if (fromStart && br.sizeFadeIn > 0) size *= Math.min(1, (order + 1) / br.sizeFadeIn);
      if (t.align) angle += Math.atan2(dy, dx) + Math.PI / 2;
      if (br.angleDrift) angle -= br.angleDrift * smoothNoise((seed ^ 0x63d83595) >>> 0, a / Math.max(40 * h, 1e-6));
    }
    let shows = Math.min(Math.max(c[3], 0), 1) * o;
    if (fromStart && br.opacityFadeIn > 0) shows *= Math.min(1, (order + 1) / br.opacityFadeIn);
    let copies = 1;
    if (scatterOn && br.count > 1) {
      copies = br.count;
      if (br.countJitter > 0) copies = Math.max(1, Math.round(copies * (1 - br.countJitter * random01((seed ^ 0x2f8a1b7d) >>> 0, id))));
    }
    for (let copy = 0; copy < copies; copy++) {
      const cid = copy === 0 ? id : hash32((Math.imul(id, 31) + Math.imul(copy, 0x9e3779b9)) >>> 0);
      let px = x, py = y;
      if (scatterOn && br.scatter > 0) {
        /* Across the line: the document's left of the way it runs, which is the canvas's right (y runs down). */
        const off = (random01((seed ^ 0x5bd1e995) >>> 0, cid) * 2 - 1) * br.scatter * width;
        px += dy * off;
        py -= dx * off;
        if (br.scatterBoth) {
          const on = (random01((seed ^ 0x68e31da4) >>> 0, cid) * 2 - 1) * br.scatter * width;
          px += dx * on;
          py += dy * on;
        }
      }
      let sz = size, turn = angle, squash = Math.min(Math.max(t.roundness, 0.01), 4);
      if (shapeDyn) {
        if (br.sizeJitter > 0) sz *= Math.max(br.sizeMin || 0, 1 - br.sizeJitter * random01((seed ^ 0x7a2c4e11) >>> 0, cid));
        turn -= (random01(seed, (Math.imul(cid, 3) + 0) >>> 0) - 0.5) * (br.jitter || 0);
        if (br.roundnessJitter > 0) squash *= Math.max(0.01, 1 - br.roundnessJitter * random01((seed ^ 0x3c6ef372) >>> 0, cid));
      }
      const image = br.randomOrder !== false ? Math.floor(random01(seed, (Math.imul(cid, 3) + 1) >>> 0) * n) % n : order % n;
      let rgb = [c[0], c[1], c[2]];
      if (drift) {
        const r1 = random01(seed, (Math.imul(cid, 3) + 2) >>> 0), r2 = random01((seed ^ 0x1b873593) >>> 0, cid);
        const r3 = random01((seed ^ 0xcc9e2d51) >>> 0, cid);
        rgb = hsvToRgb(hsv[0] + (r1 - 0.5) * 2 * (br.hueDrift || 0),
                       Math.min(Math.max(hsv[1] + (r2 - 0.5) * 2 * (br.satDrift || 0), 0), 1),
                       Math.min(Math.max(hsv[2] + (r3 - 0.5) * 2 * (br.valDrift || 0), 0), 1));
      }
      let alpha = shows;
      /* Color Dynamics' Opacity Jitter. */
      if (colorOn && br.opacityJitter > 0) alpha *= 1 - br.opacityJitter * random01((seed ^ 0x85ebca6b) >>> 0, cid);
      if (sz <= 0 || alpha <= 0) continue;
      stamp(px, py, sz, turn, squash, image, b.own ? [alpha, alpha, alpha, alpha] : [rgb[0] * alpha, rgb[1] * alpha, rgb[2] * alpha, alpha]);
    }
  };
  /* `since`: how far the line has gone since its last stamp (the line sent back has the ones before the tip). */
  let since = Infinity, a = along;
  if (!fromStart && s.lastPlace && tip.length >= 2) since = Math.hypot(tip[0] - s.lastPlace[0], tip[1] - s.lastPlace[1]);
  for (let j = 0; j + 4 <= tip.length; j += 4) {
    const x = tip[j], y = tip[j + 1], h = tip[j + 2], o = tip[j + 3];
    const more = j + 8 <= tip.length;
    const nx = more ? tip[j + 4] : x, ny = more ? tip[j + 5] : y;
    const len = Math.hypot(nx - x, ny - y), dx = len > 0 ? (nx - x) / len : 1, dy = len > 0 ? (ny - y) / len : 0;
    const step = Math.max(t.spacing * 2 * h, 0.5);
    if (since >= step) { dab(x, y, a, dx, dy, h, o); since = 0; }
    /* Along the segment to the next sample, a stamp each step. */
    let last = -since;
    for (let d = step - since; d < len; d += step) {
      dab(x + dx * d, y + dy * d, a + d, dx, dy, h, o);
      last = d;
    }
    since = len - last;
    a += len;
  }
  out.push({ dabs, own: b.own, mirror: s.mirror });
  return true;
}

/* How far along a line its sample `n` is (canvas pixels), counted on from where the last count stopped. */
function alongAt(s, n) {
  if (!s.along || s.along.n > n) s.along = { n: 0, d: 0 };
  for (let i = s.along.n; i < n; i++) {
    const p = s.raw[i], q = s.raw[i + 1];
    s.along.d += Math.hypot(q[0] - p[0], q[1] - p[1]);
  }
  s.along.n = n;
  return s.along.d;
}

/* The drawing guides over the canvas as the viewport shows them, the Mirror X axis dashed, and the way the stroke being
 * drawn goes along. */
function guidesDraw(ctx) {
  if (!guides) return;
  const color = (strength) => rgba([...hsvToRgb(guides.hue / 360, 1, 1), strength * guides.opacity]);
  const lines = (list) => {
    ctx.beginPath();
    for (const [x0, y0, x1, y1] of list) {
      ctx.moveTo(...apply(V, x0, y0));
      ctx.lineTo(...apply(V, x1, y1));
    }
    ctx.stroke();
  };
  /* A line through a place, past every edge of the canvas. */
  const across = ([x, y, dx, dy]) => {
    const far = 4 * (canvasW + canvasH) + Math.hypot(x, y);
    return [[x - dx * far, y - dy * far, x + dx * far, y + dy * far]];
  };
  ctx.lineWidth = 1;
  if (guides.lines.length) {
    ctx.strokeStyle = color(0.47);
    lines(guides.lines);
  }
  if (guides.ants && guides.ants.length) {
    /* The raster selection's edge, dark and light. */
    ctx.strokeStyle = '#000';
    lines(guides.ants);
    ctx.strokeStyle = '#fff';
    ctx.setLineDash([4, 4]);
    lines(guides.ants);
    ctx.setLineDash([]);
  }
  if (guides.axis) {
    ctx.strokeStyle = color(0.75);
    ctx.setLineDash([6, 6]);
    lines(across(guides.axis));
    ctx.setLineDash([]);
  }
  if (live && live.way) {
    ctx.strokeStyle = color(0.5 / Math.max(guides.opacity, 0.01));
    lines(across(live.way));
  }
}

function redraw() {
  drawQueued = false;
  const dpr = devicePixelRatio || 1;
  const ctx = overlay.getContext('2d');
  ctx.setTransform(1, 0, 0, 1, 0, 0);
  ctx.clearRect(0, 0, overlay.width, overlay.height);
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  /* Onion skins, as the viewport's wires. */
  ctx.lineWidth = 1.4;
  ctx.lineJoin = 'round';
  for (const ghost of onion) {
    ctx.strokeStyle = rgba(ghost.c);
    ctx.beginPath();
    for (const line of ghost.lines) {
      for (let i = 0; i + 1 < line.length; i += 2) {
        const [x, y] = apply(V, line[i], line[i + 1]);
        if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
      }
    }
    ctx.stroke();
  }
  guidesDraw(ctx);
  /* The lines drawn, as Open Animate makes them. */
  for (const s of strokes) {
    if (s.kind !== 'line') continue;
    drawVarLine(ctx, s.pts, s.color, V);
    if (s.mirror) drawVarLine(ctx, s.pts, s.color, multiply(V, s.mirror));
  }
  /* What the pen has drawn since: the samples Open Animate hasn't answered yet, at the line's width; a brushed line's
   * stamped as the brush stamps, so it doesn't show as a plain line until the line comes back. */
  const half = penHalfWidth();
  const tipDabs = [];
  for (const s of strokes) {
    if (s.done !== null || s.raw.length === 0 || !state || s.cuts || s.gl) continue;
    const tip = [];
    const first = Math.max(0, s.n - 1), along = alongAt(s, first);
    /* Before any of the line comes back the tip is its start, narrowing to it as the start taper narrows the line. */
    /* A taper is a fraction of 20 of the brush's widths (the pen's, as the iPad's pencil sends pressure). */
    const taper = s.n === 0 ? state.settings.taper_start * 20 * 2 * half : 0;
    let a = along;
    for (let i = first; i < s.raw.length; i++) {
      const p = s.raw[i];
      if (i > first) a += Math.hypot(p[0] - s.raw[i - 1][0], p[1] - s.raw[i - 1][1]);
      const [size, opacity] = tipPoint(p[2]);
      const narrow = taper > 0 && a < taper ? (a / taper) * (2 - a / taper) : 1;
      tip.push(p[0], p[1], half * size * narrow, opacity);
    }
    if (!s.erasing && stampsTip(s, tip, along, tipDabs)) continue;
    const c = state ? (s.erasing ? [0.9, 0.3, 0.3, 0.4] : state.mode === 'FILL_PEN' ? state.settings.fill_color : state.settings.line_color) : [0, 0, 0, 1];
    drawVarLine(ctx, tip, c, V);
    if (s.mirror) drawVarLine(ctx, tip, c, multiply(V, s.mirror));
  }
  const dabs = strokes.filter((s) => s.kind === 'dabs').concat(tipDabs);
  drawDabs(dabRenderer, dabs.concat(dabs.filter((s) => s.mirror).map((s) => ({ dabs: s.dabs, own: s.own, by: s.mirror }))),
           V, innerWidth, innerHeight);
  /* The width circle round the hovering Pencil. */
  if (hover && state && state.settings.cursor_circle && !penDown) widthCircle(ctx, hover, penHalfWidth() * zoomOf(V));
  /* An eraser being drawn: no trail (the lines go as it passes, the canvas sent with them cut), only its size at the
   * Pencil. */
  for (const s of strokes) {
    if (s.done === null && s.cuts && s.raw.length) {
      const p = s.raw[s.raw.length - 1];
      widthCircle(ctx, apply(V, p[0], p[1]), (s.eraseR !== undefined ? s.eraseR : penHalfWidth()) * zoomOf(V));
    }
  }
  if (sizeLive && state) sizeLiveDraw(ctx);
}

/* The Size field being dragged: the pen's circle at its new size in the view's middle, filled faintly, with its size
 * under it on a dark tag (the PC's draw_size_live). */
function sizeLiveDraw(ctx) {
  const r = penHalfWidth() * zoomOf(V);
  const box = view.getBoundingClientRect(), under = overlay.getBoundingClientRect();
  const c = [Math.round(box.left - under.left + box.width / 2), Math.round(box.top - under.top + box.height / 2)];
  if (r >= 0.5) {
    ctx.fillStyle = 'rgba(71,114,179,0.18)';
    ctx.beginPath(); ctx.arc(c[0], c[1], r, 0, Math.PI * 2); ctx.fill();
    ctx.lineWidth = 1;
    ctx.strokeStyle = 'rgba(0,0,0,0.75)';
    ctx.beginPath(); ctx.arc(c[0], c[1], r, 0, Math.PI * 2); ctx.stroke();
    ctx.strokeStyle = 'rgba(255,255,255,0.75)';
    ctx.beginPath(); ctx.arc(c[0], c[1], r + 1, 0, Math.PI * 2); ctx.stroke();
  }
  const text = Number(state.size_px).toFixed(1) + ' px';
  ctx.font = '13px -apple-system, system-ui, sans-serif';
  const w = ctx.measureText(text).width, h = 16;
  const x = Math.round(c[0] - w / 2), y = Math.round(c[1] + Math.max(r, 0) + 5);
  ctx.fillStyle = 'rgba(0,0,0,0.59)';
  ctx.beginPath(); ctx.roundRect(x - 4, y - 1, w + 8, h + 2, 3); ctx.fill();
  ctx.fillStyle = '#fff';
  ctx.textBaseline = 'top';
  ctx.fillText(text, x, y + 1);
}

/* A circle of radius `r` round `at` (screen pixels), dark inside light, to show on any drawing. */
function widthCircle(ctx, at, r) {
  if (r < 1.5) return;
  ctx.lineWidth = 1;
  ctx.strokeStyle = 'rgba(0,0,0,0.67)';
  ctx.beginPath(); ctx.arc(at[0], at[1], r, 0, Math.PI * 2); ctx.stroke();
  ctx.strokeStyle = 'rgba(255,255,255,0.67)';
  ctx.beginPath(); ctx.arc(at[0], at[1], r + 1, 0, Math.PI * 2); ctx.stroke();
}

/* ---------------------------------------------------------------------------------------------------------------
 * A brushed line's stamps: the triangles Open Animate lays them out as, textured with the brush's pictures. */

const brushImages = new Map();   // image id -> HTMLImageElement

function addPngs(pngs) {
  for (const id in pngs) {
    if (brushImages.has(id)) continue;
    const img = new Image();
    img.onload = () => { dirty(); renderBrushButton(); };
    img.src = 'data:image/png;base64,' + pngs[id];
    brushImages.set(id, img);
  }
}

class DabRenderer {
  /* `keep`: what is drawn stays while the canvas is moved about the page (else a browser may clear it once shown). */
  constructor(canvas, keep) {
    this.canvas = canvas;
    const gl = this.gl = canvas.getContext('webgl', { premultipliedAlpha: true, alpha: true, antialias: true,
                                                      preserveDrawingBuffer: !!keep });
    if (!gl) return;
    const vs = `attribute vec2 p; attribute vec2 uv; attribute vec4 col; uniform mat3 m;
      varying vec2 v_uv; varying vec4 v_col;
      void main() { vec3 q = m * vec3(p, 1.0); gl_Position = vec4(q.xy, 0.0, 1.0); v_uv = uv; v_col = col; }`;
    const fs = `precision mediump float; uniform sampler2D tex; uniform float own; varying vec2 v_uv; varying vec4 v_col;
      void main() { vec4 t = texture2D(tex, v_uv); gl_FragColor = own > 0.5 ? t * v_col.a : t.a * v_col; }`;
    const shader = (type, src) => { const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s); return s; };
    const prog = this.prog = gl.createProgram();
    gl.attachShader(prog, shader(gl.VERTEX_SHADER, vs));
    gl.attachShader(prog, shader(gl.FRAGMENT_SHADER, fs));
    gl.linkProgram(prog);
    this.loc = { p: gl.getAttribLocation(prog, 'p'), uv: gl.getAttribLocation(prog, 'uv'), col: gl.getAttribLocation(prog, 'col'),
                 m: gl.getUniformLocation(prog, 'm'), own: gl.getUniformLocation(prog, 'own') };
    this.buffer = gl.createBuffer();
    this.textures = new Map();
  }
  texture(id) {
    const gl = this.gl;
    if (this.textures.has(id)) return this.textures.get(id);
    const img = brushImages.get(String(id));
    if (!img || !img.complete || !img.naturalWidth) return null;
    const t = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, t);
    gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, true);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, img);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    this.textures.set(id, t);
    return t;
  }
}

/* Lines' stamps ([{dabs, own}], oldest first), over each other in that order. */
function drawDabs(r, lines, m, cssW, cssH) {
  if (!r || !r.gl) return;
  const gl = r.gl;
  gl.viewport(0, 0, r.canvas.width, r.canvas.height);
  gl.clearColor(0, 0, 0, 0);
  gl.clear(gl.COLOR_BUFFER_BIT);
  if (lines.length === 0) return;
  gl.useProgram(r.prog);
  gl.enable(gl.BLEND);
  gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
  /* Canvas pixels to the screen (m), then to clip space. */
  const sx = 2 / cssW, sy = -2 / cssH;
  const place = (t) => gl.uniformMatrix3fv(r.loc.m, false, new Float32Array([
    t.a * sx, t.b * sy, 0,
    t.c * sx, t.d * sy, 0,
    t.e * sx - 1, t.f * sy + 1, 1]));
  gl.bindBuffer(gl.ARRAY_BUFFER, r.buffer);
  for (const line of lines) {
  /* (`by`: its image, Mirror X.) */
  place(line.by ? multiply(m, line.by) : m);
  gl.uniform1f(r.loc.own, line.own ? 1 : 0);
  for (const [id, verts] of line.dabs) {
    const t = r.texture(id);
    if (!t || verts.length < 48) continue;
    gl.bindTexture(gl.TEXTURE_2D, t);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(verts), gl.STREAM_DRAW);
    gl.enableVertexAttribArray(r.loc.p);
    gl.vertexAttribPointer(r.loc.p, 2, gl.FLOAT, false, 32, 0);
    gl.enableVertexAttribArray(r.loc.uv);
    gl.vertexAttribPointer(r.loc.uv, 2, gl.FLOAT, false, 32, 8);
    gl.enableVertexAttribArray(r.loc.col);
    gl.vertexAttribPointer(r.loc.col, 4, gl.FLOAT, false, 32, 16);
    gl.drawArrays(gl.TRIANGLES, 0, Math.floor(verts.length / 8));
  }
  }
}

const dabRenderer = new DabRenderer(dabsCanvas);

/* A "live" body into `into`: what's kept of what was sent, then what's added. */
function liveUpdate(into, m) {
  if (m.kind !== into.kind) {
    into.pts = [];
    into.dabs = new Map();
  }
  into.kind = m.kind;
  if (m.kind === 'line') {
    into.color = m.color;
    into.pts.length = Math.min(m.keep, into.pts.length);
    for (const v of m.add) into.pts.push(v);
  }
  else if (m.kind === 'erase') {
    into.eraseR = m.r;
  }
  else if (m.kind === 'dabs') {
    into.own = m.own;
    addPngs(m.pngs || {});
    const seen = new Set();
    for (const im of m.images) {
      const key = String(im.id);
      seen.add(key);
      let arr = into.dabs.get(key) || [];
      arr.length = Math.min(im.keep * 8, arr.length);
      for (const v of im.add) arr.push(v);
      into.dabs.set(key, arr);
    }
    for (const key of [...into.dabs.keys()]) if (!seen.has(key)) into.dabs.delete(key);
  }
}


/* A "live" message into its stroke: its line, how many samples it covers, and for a brushed line its random seed, how
 * many places it has stamped and where the last is, so the tip goes on from there with the stamps the line will
 * have. */
function liveApply(s, m) {
  liveUpdate(s, m);
  s.n = m.n || s.n;
  if (m.seed !== undefined) s.seed = m.seed >>> 0;
  if (m.places !== undefined) s.places = m.places;
  if (m.last !== undefined) s.lastPlace = m.last;
  dirty();
}

/* ---------------------------------------------------------------------------------------------------------------
 * The engine: Open Animate's own C++ built for Safari (oa_engine.js and .wasm, src/web/engine_web.cc), so a stroke's
 * line shows here at once, made as Open Animate makes it; Open Animate's line still replaces it when it comes. Without
 * the engine (not built, or no WebAssembly), Open Animate sends the line as it goes, as before. */

let engine = null;          // (message) => answer, once loaded
let engineBlob = null;      // (bytes) => given to the engine for its next message
let engineSelection = null; // the raster selection its strokes stay in
let engineContext = null;   // the last "engine" message: what a stroke's line is made from

/* (message) => answer through the engine's oa_call: the message's text put in the engine's heap, not on its stack
 * (a string argument's place), which one of megabytes (a scene, a grain) would overflow. */
function engineCaller(mod) {
  const call = mod.cwrap('oa_call', 'number', ['number']);
  const blob = mod.cwrap('oa_blob', null, ['number', 'number']);
  /* Bytes for the next message (a view's layers): copied into the engine. */
  engineBlob = (bytes) => {
    const at = mod._malloc(bytes.length || 1);
    try {
      mod.HEAPU8.set(bytes, at);
      blob(at, bytes.length);
    } finally {
      mod._free(at);
    }
  };
  return (message) => {
    let at = 0;
    try {
      const text = JSON.stringify(message);
      const size = mod.lengthBytesUTF8(text) + 1;
      at = mod._malloc(size);
      mod.stringToUTF8(text, at, size);
      return JSON.parse(mod.UTF8ToString(call(at)));
    } catch (e) {
      return { error: String(e) };
    } finally {
      if (at) mod._free(at);
    }
  };
}

function engineLoad() {
  if (typeof WebAssembly !== 'object') return;
  const tag = document.createElement('script');
  tag.src = 'oa_engine.js';
  tag.onload = () => {
    if (typeof OAEngine !== 'function') return;
    OAEngine().then((mod) => {
      engine = engineCaller(mod);
      glStart();
      if (pcEngine) engineContextApply();
      if (engineScene) engine(engineScene);
      if (engineSelection) engine(engineSelection);
    }).catch(() => { engine = null; });
  };
  document.head.appendChild(tag);
}
engineLoad();

/* What a stroke is drawn in, from Open Animate's "engine" message: the engine asks for the brushes it lacks. */
function engineContextSet(m) {
  engineContext = Object.assign({}, m, { t: 'context' });
  if (!engine) return;
  const a = engine(engineContext);
  for (const hash of (a && a.want) || []) brushWant(hash);
  grainsWant(a && a.want_grains);
  warmSoon();
}

/* ---------------------------------------------------------------------------------------------------------------
 * Settings changed here before Open Animate has them: the header's values (by item id) and the pen picked. Shown, and
 * drawn with, until its state (shown) and engine (drawn with) messages say they had them ("acked"). */

const owned = new Map();     // header item id => {value, seq}
let ownedPen = null;          // {name, mode, seq}: a pen picked here
let stateAck = 0, engineAck = 0;
let pcEngine = null;          // the last engine message, as Open Animate sent it
let pcPreset = '';            // the pen it was for
let statePreset = '';         // the pen picked as Open Animate's last state had it
const pens = {};              // pen name => {setup, brushes, grains}: what each draws with once picked (engine_pens)
/* The header's values the engine puts on Open Animate's setup itself (stroke_setup_owned). */
const OWNED_SETUP = new Set(['draw_size', 'opacity', 'stabilize_window', 'stabilize']);

/* Picks a pen (a shelf tile, or the eraser button): drawn with at once, Open Animate told. */
function presetPick(name) {
  const p = state && state.presets.find((x) => x.name === name);
  const seq = send({ t: 'preset', name });
  if (!p) return;
  ownedPen = { name, mode: p.mode, seq };
  ownedShow(state);
  eraseShow();
  buildShelf();
  engineContextApply();
}

/* Changes Open Animate has had (by both messages) forgotten; those it hasn't put on `st` (a state). */
function ownedShow(st) {
  const done = Math.min(stateAck, engineAck);
  for (const [id, o] of owned) if (o.seq <= done) owned.delete(id);
  if (ownedPen && ownedPen.seq <= done) ownedPen = null;
  if (!st) return;
  if (ownedPen && ownedPen.seq > stateAck) {
    st.preset = ownedPen.name;
    st.mode = ownedPen.mode;
  }
  for (const [id, o] of owned) {
    if (o.seq <= stateAck) continue;
    const pressure = id.endsWith('.pressure');
    const it = headerFind(pressure ? id.slice(0, -9) : id);
    if (!it) continue;
    if (pressure) { if (it.pressure) it.pressure.on = o.value; }
    else if (it.kind === 'choice') it.current = o.value;
    else if (typeof o.value === 'boolean') it.on = o.value;
    else it.value = o.value;
    if (id === 'draw_size' && typeof o.value === 'number') st.size_px = o.value;
  }
}

/* The engine's context: Open Animate's, or the pen picked here's, with the header's values changed here since. */
function engineContextApply() {
  if (!pcEngine) return;
  ownedShow(null);
  const pen = ownedPen && ownedPen.seq > engineAck ? ownedPen : null;
  let m = pcEngine;
  if (pen && pen.name !== pcPreset) {
    const p = pens[pen.name];
    /* A pen it hasn't been sent: Open Animate shows its strokes until its context comes. */
    m = p && pcEngine.setup ? Object.assign({}, pcEngine, { setup: p.setup, brushes: p.brushes, grains: p.grains }) : { acked: pcEngine.acked };
  }
  engineContextSet(m);
  const values = {};
  for (const [id, o] of owned) {
    if (OWNED_SETUP.has(id) && typeof o.value === 'number' && o.seq > engineAck && (!pen || o.seq > pen.seq)) {
      values[id] = o.value;
    }
  }
  const follow = owned.get('follow_guides'), takes = owned.get('raster_erase');
  if (engine) engine({ t: 'own', values, follow_guides: follow && follow.seq > engineAck ? String(follow.value) === 'true' : null,
                       raster_erase: takes && takes.seq > engineAck ? takes.value === 1 : null });
}

/* Brushes the engine draws with (their settings and pictures), kept on the iPad under a hash of what each is, so each
 * comes from Open Animate once (IndexedDB; without it, once a visit). A line with a brush not here yet is Open
 * Animate's to show. */
const brushAsked = new Set();
let brushDb = null;

function brushDbOpen() {
  if (!brushDb) {
    brushDb = new Promise((ok) => {
      try {
        const r = indexedDB.open('oa_brushes', 1);
        r.onupgradeneeded = () => r.result.createObjectStore('brushes');
        r.onsuccess = () => ok(r.result);
        r.onerror = () => ok(null);
      } catch (e) { ok(null); }
    });
  }
  return brushDb;
}

async function brushKept(hash) {
  const db = await brushDbOpen();
  if (!db) return null;
  return new Promise((ok) => {
    try {
      const q = db.transaction('brushes').objectStore('brushes').get(hash);
      q.onsuccess = () => ok(q.result || null);
      q.onerror = () => ok(null);
    } catch (e) { ok(null); }
  });
}

async function brushKeep(brush) {
  const db = await brushDbOpen();
  if (!db) return;
  try { db.transaction('brushes', 'readwrite').objectStore('brushes').put(brush, brush.hash); }
  catch (e) { /* full, or private browsing: asked for again next visit */ }
}

async function brushWant(hash) {
  if (brushAsked.has(hash)) return;
  brushAsked.add(hash);
  const kept = await brushKept(hash);
  if (kept && engine && engine(Object.assign({}, kept, { t: 'brush' })).ok) {
    if (engineContext) engine(engineContext);
    if (glOn) glSoon(0);
    warmSoon();
    return;
  }
  const b = engineContext && (engineContext.brushes || []).find((x) => x.hash === hash);
  const name = b ? b.name : viewBrushes.get(hash);
  if (name) send({ t: 'brush_want', name, hash });
}

function brushReceived(brush) {
  warmSoon();
  if (!brush || !brush.hash || !engine) return;
  if (engine(Object.assign({}, brush, { t: 'brush' })).ok) brushKeep(brush);
  if (glOn) glSoon(0);
}

/* What an eraser's stroke cuts (Open Animate's "engine_scene"): the engine cuts it as the Pencil goes, and the canvas
 * shows the layers it cuts cut, in copies of the canvas's elements put in their place. The canvas's own are kept, so
 * the next canvas from Open Animate (the cut it made, which wins) puts them back. */
let engineScene = null;
const cutGroups = new Map();   // a layer's id -> the group its cut is shown in
let cutFrame = 0;

/* The canvas's element `el` is in, at the top (null: in its defs). */
function cutTop(el) {
  let top = el;
  while (top.parentNode && top.parentNode !== svgRoot) top = top.parentNode;
  return top.parentNode === svgRoot && top !== defsEl ? top : null;
}

/* What is at the top in place of `top`: the canvas's own, a copy put in its place (once). */
function cutCopy(top) {
  if (!bodyNodes.includes(top)) return top;
  const copy = top.cloneNode(true);
  svgRoot.replaceChild(copy, top);
  return copy;
}

/* The group layer `id`'s cut is shown in: its own group (data-layer-group, in a copy), or one put where its elements
 * (each data-layer, a piece of the canvas's own) were. Null: it draws nothing on the canvas. */
function cutGroup(id) {
  const had = cutGroups.get(id);
  if (had && had.isConnected) return had;
  const own = `g[data-layer-group="${id}"]`, loose = `[data-layer="${id}"]`;
  const mine = (el) => !defsEl.contains(el);
  let g = [...svgRoot.querySelectorAll(own)].find(mine);
  if (g) {
    const top = cutTop(g);
    if (!top) return null;
    const copy = cutCopy(top);
    g = copy.matches(own) ? copy : copy.querySelector(own);
  } else {
    /* Those inside another's group copied first (those at the top go as they are: the next canvas puts them back). */
    for (const el of [...svgRoot.querySelectorAll(loose)].filter(mine)) {
      const top = cutTop(el);
      if (top && top !== el) cutCopy(top);
    }
    const els = [...svgRoot.querySelectorAll(loose)].filter(mine);
    if (!els.length) return null;
    g = document.createElementNS(SVG_NS, 'g');
    els[0].parentNode.insertBefore(g, els[0]);
    for (const el of els) el.remove();
  }
  if (g) cutGroups.set(id, g);
  return g;
}

function cutShow(answer) {
  if (!answer || !answer.layers || !svgRoot) return;
  for (const { id, svg } of answer.layers) {
    const g = cutGroup(id);
    const parsed = g && parsePieces([`<g>${svg}</g>`])[0];
    if (parsed) g.replaceChildren(...[...parsed.childNodes]);
  }
}

/* The canvas's own elements back (a stroke that cut nothing, or ended without Open Animate's cut). */
function cutRestore() {
  cutGroups.clear();
  if (svgRoot) syncChildren(svgRoot, bodyNodes, 1);
}

/* The cut shown again at the next frame (once a frame however many samples came). */
function cutAsk() {
  if (cutFrame) return;
  cutFrame = requestAnimationFrame(() => {
    cutFrame = 0;
    if (live && live.local && live.cuts && engine) cutShow(engine({ t: 'cut', w: canvasW, h: canvasH }));
  });
}

/* Samples `s` for the engine's stroke: drawn by its renderer at the next frame, or shown from its answer. */
/* Follow Guides: the way stroke `s` goes along, once it is picked. */
function wayTake(s, m) {
  if (!m || !m.way || s.way) return;
  s.way = m.way;
  dirty();
}

function engineMove(s) {
  if (!live || !live.local) return;
  if (live.gl) {
    wayTake(live, engine({ t: 'move', s, quiet: true }));
    glLiveSoon();
    return;
  }
  const m = engine({ t: 'move', s });
  wayTake(live, m);
  engineApply(live, m);
  if (live.cuts) cutAsk();
}

/* The engine's answer for stroke `s`: its pictures' ids kept apart from Open Animate's (each counts its own). */
function engineApply(s, m) {
  if (!s || !m || m.t !== 'live') return;
  if (m.images) for (const im of m.images) im.id = 'e' + im.id;
  if (m.pngs) {
    const pngs = {};
    for (const id in m.pngs) pngs['e' + id] = m.pngs[id];
    m.pngs = pngs;
  }
  liveApply(s, m);
  /* Every sample is in the line: nothing for the tip to draw past it. */
  s.n = s.raw.length;
}

/* ---------------------------------------------------------------------------------------------------------------
 * The Pencil: it draws, and only it. This iPad's own pressure curve (Options > Pencil) goes first. */

let penDown = false, penId = -1, penErasing = false, penRefused = false;
/* Open Animate's views and scenes wait while the Pencil draws: each puts layers into the engine and draws the whole
 * picture again (tens of milliseconds on a big file), which would stall the line. They go in, in order, once it lifts. */
let penUpWaiters = [];
function whenPenUp() {
  return penDown ? new Promise((resolve) => penUpWaiters.push(resolve)) : Promise.resolve();
}
function penUpRelease() {
  const waiting = penUpWaiters;
  penUpWaiters = [];
  for (const resolve of waiting) resolve();
}
/* The Pencil held still: its last sample sent again now and then, so a stabilized line creeps up to it. */
let penLast = null, penLastAt = 0;
setInterval(() => {
  if (!penDown || !penLast || performance.now() - penLastAt < 24) return;
  const s = penLast.slice();
  penTime = s[5] = Math.max(performance.now() / 1000, penTime + 0.0001);
  const at = penLastAt;
  penTake([s]);
  penLastAt = at;
}, 16);

function pencilCurve() {
  try {
    const c = JSON.parse(localStorage.getItem('oa-pencil-curve'));
    if (Array.isArray(c) && c.length === 4) return c;
  } catch (e) { /* none kept */ }
  return [0.25, 0.25, 0.75, 0.75];
}
let pencil = pencilCurve();

/* y at x on the curve from (0, 0) to (1, 1) through handles (ax, ay) and (bx, by). */
function curveAt(c, x) {
  const bez = (t, p1, p2) => 3 * (1 - t) * (1 - t) * t * p1 + 3 * (1 - t) * t * t * p2 + t * t * t;
  let lo = 0, hi = 1;
  for (let i = 0; i < 24; i++) {
    const mid = (lo + hi) / 2;
    if (bez(mid, c[0], c[2]) < x) lo = mid; else hi = mid;
  }
  return Math.min(Math.max(bez((lo + hi) / 2, c[1], c[3]), 0), 1);
}

/* What event `e` brought of the Pencil: each sample once, in order, [x, y, pressure, tilt across, tilt up, seconds].
 * Safari's lists of the samples gathered into an event repeat ones already sent, and older ones (half of all of them, on
 * an iPad): fed again they pull the line back and forth. A sample's time tells: only those newer than the last are
 * taken, the event's own (the newest) with them where the list lacks it. */
let penNewest = -Infinity, penPressure = 0, penTime = -Infinity;

function samplesOf(e) {
  const list = e.getCoalescedEvents ? e.getCoalescedEvents() : [];
  if (!list.length || list[list.length - 1].timeStamp < e.timeStamp) list.push(e);
  const inv = invert(V), box = view.getBoundingClientRect(), out = [];
  for (const c of list) {
    if (!(c.timeStamp > penNewest)) continue;
    penNewest = c.timeStamp;
    const [x, y] = apply(inv, c.clientX - box.left, c.clientY - box.top);
    let p = c.pointerType === 'mouse' ? 1 : c.pressure;
    /* A Pencil that is down and moving says 0 now and then: as hard as it pressed just before, or the line pinches
     * there. (Touching down, before it has pressed: hardly at all.) */
    if (!(p > 0)) p = penPressure > 0 ? penPressure : 0.01;
    penPressure = p;
    p = curveAt(pencil, Math.min(Math.max(p, 0), 1));
    /* (Later than a held sample made since it, penHeld's, whatever its own time.) */
    penTime = Math.max(c.timeStamp / 1000, penTime + 0.0001);
    out.push([round2(x), round2(y), Math.round(p * 1000) / 1000, c.tiltX || 0, -(c.tiltY || 0), penTime]);
  }
  return out;
}
const round2 = (v) => Math.round(v * 100) / 100;

/* The samples since the last frame, given to the engine and to Open Animate together as a frame is drawn: an iPad sends
 * two events a frame, and a message to each for every one of them was the page's time, not the line's. */
let penWaiting = [], penFrame = 0;

function penFlush() {
  if (penFrame) { cancelAnimationFrame(penFrame); penFrame = 0; }
  if (!penWaiting.length) return;
  const s = penWaiting;
  penWaiting = [];
  send({ t: 'move', s });
  engineMove(s);
}

function penTake(s) {
  if (!s.length) return;
  penLast = s[s.length - 1];
  penLastAt = performance.now();
  if (live) live.raw.push(...s);
  penWaiting.push(...s);
  if (!penFrame) penFrame = requestAnimationFrame(() => {
    penFrame = 0;
    if (!penDown) return;
    if (live && live.gl) glRender(); else penFlush();
  });
  /* (A line the engine's renderer draws is in the picture: nothing for the page to draw over it, but an eraser's
   * circle.) */
  if (!live || !live.gl || live.cuts) dirty();
}

function penStart(e) {
  if (penDown) return;
  closePopovers();
  if (!state || state.refused) {
    flashBanner(state ? state.refused : 'Not connected');
    penRefused = true;
    return;
  }
  penDown = true;
  penRefused = false;
  penId = e.pointerId;
  penErasing = e.button === 5 || (e.buttons & 32) !== 0;
  live = newStroke(penErasing);
  /* The Pencil's eraser end, or an eraser or the Trimmer picked: it cuts, shown by the canvas as it goes. */
  /* On a raster layer the brush paints, or takes paint away, and nothing is cut. */
  const raster = !!(engineContext && engineContext.raster);
  live.cuts = !raster && (penErasing || CUTS.includes(state.mode));
  /* Mirror X: what the page draws of it itself has its image too (canvas pixels to the image's). */
  const image = !live.cuts && engineContext && engineContext.mirror;
  live.mirror = image ? { a: image[0], b: image[1], c: image[2], d: image[3], e: image[4], f: image[5] } : null;
  strokes.push(live);
  penNewest = penTime = -Infinity;
  penPressure = 0;
  penWaiting = [];
  const s = samplesOf(e);
  timingStart();
  timingSamples(e, s.length);
  live.raw.push(...s);
  penLast = s[s.length - 1];
  penLastAt = performance.now();
  /* The engine shows the line when it can (it has the brush), and Open Animate then sends none; with the renderer on,
   * its renderer draws it in the picture ("render"). */
  const down = engine && engineContext && engineContext.setup &&
               engine({ t: 'down', eraser: penErasing, zoom: zoomOf(V) });
  live.local = !!(down && down.local);
  live.gl = !!(glOn && down && down.render);
  if (down && down.r !== undefined) live.eraseR = down.r;
  send({ t: 'down', id: live.id, eraser: penErasing, zoom: zoomOf(V), s, local: live.local });
  engineMove(s);
  dirty();
}

function penMove(e) {
  if (!penDown || e.pointerId !== penId) return;
  const s = samplesOf(e);
  timingSamples(e, s.length);
  penTake(s);
}

function penEnd(e) {
  if (!penDown || e.pointerId !== penId) return;
  penFlush();
  penDown = false;
  const lifted = performance.now();
  /* Lifting isn't a sample (its pressure is 0): the line ends where the last one was, as the viewport's does. Its
   * end tapered as it will be, until Open Animate's line replaces it. */
  if (live && live.gl) {
    /* The engine shows it finished in the picture until Open Animate's layers come. */
    if (glLiveFrame) { cancelAnimationFrame(glLiveFrame); glLiveFrame = 0; }
    /* Kept on Open Animate's layers, by its id, until they have it (the views' "pending"). */
    engine({ t: 'up', s: [], quiet: true, id: String(live.id) });
    undoEvents.push({ id: String(live.id), count: null, kept: true });
    live = null;
    send({ t: 'up', s: [] });
    glRender();
    timingLift(lifted);
    dirty();
    penUpRelease();
    return;
  }
  if (live && live.local && live.cuts) {
    /* The whole stroke's cut, shown until Open Animate's canvas comes. */
    if (cutFrame) { cancelAnimationFrame(cutFrame); cutFrame = 0; }
    cutShow(engine({ t: 'cut', w: canvasW, h: canvasH }));
  }
  if (live && live.local) engineApply(live, engine({ t: 'up', s: [] }));
  if (live) undoEvents.push({ id: String(live.id), count: null, kept: false });
  live = null;
  send({ t: 'up', s: [] });
  dirty();
  penUpRelease();
}

function penCancel(tell = true) {
  if (!penDown) return;
  penDown = false;
  penWaiting = [];
  if (tell) send({ t: 'cancel' });
  if (live && live.local) engine({ t: 'cancel' });
  if (live && live.gl) glRender();
  cutRestore();
  if (live) strokeDrop(live);
  penUpRelease();
}

/* ---------------------------------------------------------------------------------------------------------------
 * Erasing. The button at the right edge swaps the pen for its eraser (the Stroke Pen's and the Bezier Pen's Stroke
 * Eraser, the Fill Pen's Fill Eraser) and, tapped again, back to the pen it was. (No finger held to erase, as Ctrl
 * does on the PC: Safari sends nothing from the Pencil while a finger is down, nor from a finger while it draws.) */

const eraseButton = $('erase-button');
let eraseBack = null;                // the pen the button swapped from: {preset, mode}

/* The shelf's first pen of a mode. */
const presetOf = (mode) => state.presets.find((p) => p.mode === mode);

function eraserFor(mode) {
  return presetOf(mode === 'FILL_PEN' ? 'FILL_ERASER' : 'STROKE_ERASER');
}

function eraseShow() {
  if (!state) return;
  const cut = CUTS.includes(state.mode);
  eraseButton.hidden = state.tool !== 'DRAW' || (!cut && !eraserFor(state.mode));
  eraseButton.classList.toggle('on', cut);
  eraseButton.title = cut ? 'Back to the pen' : state.mode === 'FILL_PEN' ? 'Swap to the Fill Eraser' : 'Swap to the Stroke Eraser';
}

function eraseSwap() {
  if (!state) return;
  if (CUTS.includes(state.mode)) {
    /* Back to the pen swapped from, or (an eraser picked on the shelf) the shelf's pen of its kind. */
    const back = eraseBack && (state.presets.find((p) => p.name === eraseBack.preset && p.mode === eraseBack.mode)
                               || presetOf(eraseBack.mode));
    const pen = back || presetOf(state.mode === 'FILL_ERASER' ? 'FILL_PEN' : 'FREEHAND');
    eraseBack = null;
    if (pen) presetPick(pen.name);
    return;
  }
  const eraser = eraserFor(state.mode);
  if (!eraser) return;
  eraseBack = { preset: state.preset, mode: state.mode };
  presetPick(eraser.name);
}

eraseButton.addEventListener('pointerdown', (e) => {
  e.stopPropagation();
  e.preventDefault();
  closePopovers();
  eraseSwap();
});

/* ---------------------------------------------------------------------------------------------------------------
 * The input log: the canvas's last pointer and touch events and what was made of them, sent to the PC (Options > Send
 * Input Log) for finding out what this iPad's Safari sends. */

const inputLog = [];
const LOG_MAX = 1500;
let logTimer = 0;
function logInput(...entry) {
  inputLog.push([Math.round(performance.now()), ...entry]);
  if (inputLog.length > LOG_MAX) inputLog.splice(0, inputLog.length - LOG_MAX);
}
const r1 = (v) => (typeof v === 'number' ? Math.round(v * 10) / 10 : v);
for (const type of ['pointerdown', 'pointermove', 'pointerup', 'pointercancel']) {
  view.addEventListener(type, (e) => logInput(type, e.pointerType, e.pointerId, r1(e.clientX), r1(e.clientY), r1(e.width),
                                              r1(e.pressure), e.buttons), { capture: true });
}
for (const type of ['touchstart', 'touchmove', 'touchend', 'touchcancel']) {
  view.addEventListener(type, (e) => {
    for (const t of e.changedTouches) {
      logInput(type, t.touchType || '', t.identifier, r1(t.clientX), r1(t.clientY), r1(t.radiusX), r1(t.force),
               e.touches.length);
    }
  }, { capture: true });
}

/* ---------------------------------------------------------------------------------------------------------------
 * Fingers: one pans, two pan, zoom and turn; a quick tap of two undoes, of three redoes. */

const touches = new Map();
let anchor = null, tap = null;

function reanchor() {
  const pts = [...touches.values()];
  anchor = { V: { ...V }, pts: pts.slice(0, 2).map((t) => [t.x, t.y]) };
}

function touchDown(e) {
  if (penDown) return;
  closePopovers();
  touches.set(e.pointerId, { x: e.clientX, y: e.clientY, x0: e.clientX, y0: e.clientY });
  if (touches.size === 1) tap = { t0: performance.now(), most: 1, moved: false };
  else if (tap) tap.most = Math.max(tap.most, touches.size);
  art.classList.add('moving');
  reanchor();
}

function touchMove(e) {
  const t = touches.get(e.pointerId);
  if (!t) return;
  t.x = e.clientX;
  t.y = e.clientY;
  if (Math.hypot(t.x - t.x0, t.y - t.y0) > 10 && tap) tap.moved = true;
  if (!anchor || penDown) return;
  const pts = [...touches.values()].slice(0, 2).map((p) => [p.x, p.y]);
  if (pts.length === 1 || anchor.pts.length === 1) {
    const dx = pts[0][0] - anchor.pts[0][0], dy = pts[0][1] - anchor.pts[0][1];
    V = { ...anchor.V, e: anchor.V.e + dx, f: anchor.V.f + dy };
  }
  else {
    /* The similarity taking the two fingers where they were to where they are. */
    const [a0, b0] = anchor.pts, [a1, b1] = pts;
    const v0 = [b0[0] - a0[0], b0[1] - a0[1]], v1 = [b1[0] - a1[0], b1[1] - a1[1]];
    const l0 = Math.hypot(...v0) || 1, l1 = Math.hypot(...v1);
    let s = l1 / l0;
    const z = zoomOf(anchor.V);
    s = Math.min(Math.max(s, 0.02 / z), 64 / z);
    const ang = Math.atan2(v1[1], v1[0]) - Math.atan2(v0[1], v0[0]);
    const cos = Math.cos(ang) * s, sin = Math.sin(ang) * s;
    const g = { a: cos, b: sin, c: -sin, d: cos, e: 0, f: 0 };
    g.e = a1[0] - (g.a * a0[0] + g.c * a0[1]);
    g.f = a1[1] - (g.b * a0[0] + g.d * a0[1]);
    V = multiply(g, anchor.V);
  }
  applyView();
}

function touchUp(e) {
  if (!touches.has(e.pointerId)) return;
  touches.delete(e.pointerId);
  if (touches.size > 0) {
    reanchor();
    return;
  }
  anchor = null;
  art.classList.remove('moving');
  if (tap && !tap.moved && performance.now() - tap.t0 < 350 && !penDown) {
    if (tap.most === 2) undoTap(false);
    else if (tap.most === 3) undoTap(true);
  }
  tap = null;
}

view.addEventListener('pointerdown', (e) => {
  try { view.setPointerCapture(e.pointerId); } catch (err) { /* a pointer the browser doesn't know */ }
  if (e.pointerType === 'touch') touchDown(e);
  else if (e.button === 0 || e.button === 5) penStart(e);
});
view.addEventListener('pointermove', (e) => {
  if (e.pointerType === 'touch') { touchMove(e); return; }
  if (penDown) penMove(e);
  else if (e.pointerType === 'pen' || e.pointerType === 'mouse') {
    const r = view.getBoundingClientRect();
    hover = [e.clientX - r.left, e.clientY - r.top];
    if (state && state.settings.cursor_circle) dirty();
  }
});
const lift = (e) => {
  if (e.pointerType === 'touch') touchUp(e);
  else { if (penRefused) penRefused = false; penEnd(e); }
};
view.addEventListener('pointerup', lift);
view.addEventListener('pointercancel', (e) => {
  if (e.pointerType === 'touch') touchUp(e);
  else penCancel();
});
view.addEventListener('pointerleave', (e) => { if (e.pointerType !== 'touch' && !penDown) { hover = null; dirty(); } });
/* A mouse (testing on a computer): the wheel zooms about the pointer. */
view.addEventListener('wheel', (e) => {
  e.preventDefault();
  const r = view.getBoundingClientRect();
  const x = e.clientX - r.left, y = e.clientY - r.top;
  const s = Math.exp(-e.deltaY * 0.0015);
  V = multiply({ a: s, b: 0, c: 0, d: s, e: x - s * x, f: y - s * y }, V);
  applyView();
}, { passive: false });
document.addEventListener('gesturestart', (e) => e.preventDefault());
document.addEventListener('touchmove', (e) => { if (e.target.closest && !e.target.closest('#shelf-tiles, .popover')) e.preventDefault(); }, { passive: false });

/* ---------------------------------------------------------------------------------------------------------------
 * The canvas's SVG, kept as elements: a canvas sends the pieces the last one didn't have and the places of those it
 * did, and only what differs is put in, taken out or moved, so an undo doesn't lay out the whole drawing again. */

const SVG_NS = 'http://www.w3.org/2000/svg';
let canvasSeq = 0, canvasHead = '', svgRoot = null, defsEl = null, defsNodes = [], bodyNodes = [];

function parsePieces(texts) {
  if (texts.length === 0) return [];
  const doc = new DOMParser().parseFromString(canvasHead + texts.join('') + '</svg>', 'image/svg+xml');
  return [...doc.documentElement.children].map((n) => document.importNode(n, true));
}

/* `parent`'s children from `start` on made `nodes`, in order, touching only those out of place. */
function syncChildren(parent, nodes, start) {
  for (let i = 0; i < nodes.length; i++) {
    const at = parent.childNodes[start + i];
    if (at !== nodes[i]) parent.insertBefore(nodes[i], at || null);
  }
  while (parent.childNodes.length > start + nodes.length) parent.removeChild(parent.lastChild);
}

/* Where a canvas's new pictures (a brushed line comes back as one) load before they go in: an <image> shows nothing
 * until its picture has loaded and decoded (Safari decodes a big one only once it's drawn, a frame or more later), so
 * swapped straight in, the line just drawn blinked out between the line drawn here going and its picture showing.
 * Under the canvas, placed as it is: drawn (so decoded) but out of sight behind the canvas's white (made at the
 * top, with the art). */

/* Resolves when `img` has loaded and decoded (or failed, or two seconds have gone: the canvas never waits for ever). */
function pictureReady(img) {
  return new Promise((resolve) => {
    let finished = false;
    const finish = () => { if (!finished) { finished = true; clearTimeout(timer); resolve(); } };
    const timer = setTimeout(finish, 2000);
    const decode = () => {
      if (typeof img.decode === 'function') img.decode().then(finish, finish);
      else finish();
    };
    img.addEventListener('load', decode, { once: true });
    img.addEventListener('error', finish, { once: true });
  });
}

/* Canvases go in one at a time, in the order sent (each is sent against the one before). */
let canvasQueue = Promise.resolve();
function canvasReceive(m) {
  canvasQueue = canvasQueue.then(() => canvasApply(m)).then((ok) => { if (ok) canvasShown(m); }, () => {});
  return canvasQueue;
}

/* False when it was sent against a canvas this page doesn't have (the whole one is asked for). Waits for the
 * pictures it brings (see staging) before anything of it goes in, so the canvas shown stays whole until then. */
async function canvasApply(m) {
  if (m.base !== 0 && m.base !== canvasSeq) {
    send({ t: 'canvas_full' });
    return false;
  }
  const whole = m.base === 0 || !svgRoot;
  if (whole) canvasHead = m.head;
  const build = (list, before) => {
    const fresh = parsePieces(list.filter((v) => typeof v === 'string'));
    const used = new Set();
    let k = 0;
    return list.map((v) => {
      if (typeof v === 'string') return fresh[k++];
      const n = before[v];
      if (used.has(n)) return n.cloneNode(true);
      used.add(n);
      return n;
    });
  };
  const defsNew = build(m.defs, whole ? [] : defsNodes);
  const bodyNew = build(m.body, whole ? [] : bodyNodes);
  /* The elements not on the canvas already, and the pictures in them. */
  const kept = new Set(whole ? [] : defsNodes.concat(bodyNodes));
  const added = defsNew.concat(bodyNew).filter((n) => !kept.has(n));
  const pictures = [];
  for (const n of added) {
    if (n.localName === 'image') pictures.push(n);
    if (n.querySelectorAll) pictures.push(...n.querySelectorAll('image'));
  }
  if (pictures.length) {
    /* The canvas's white sized first, so it hides them. */
    art.style.width = staging.style.width = m.w + 'px';
    art.style.height = staging.style.height = m.h + 'px';
    staging.innerHTML = canvasHead.replace(/^<\?xml[^>]*>\s*/, '') + '</svg>';
    for (const n of added) staging.firstElementChild.appendChild(n);
    await Promise.all(pictures.map(pictureReady));
    /* Drawn there once. */
    await new Promise((resolve) => requestAnimationFrame(() => setTimeout(resolve, 0)));
  }
  if (whole) {
    art.innerHTML = m.head.replace(/^<\?xml[^>]*>\s*/, '') + '</svg>';
    svgRoot = art.firstElementChild;
    defsEl = document.createElementNS(SVG_NS, 'defs');
    svgRoot.appendChild(defsEl);
  }
  /* Copies an eraser's cut was shown in go: this canvas's elements take their places. */
  cutGroups.clear();
  defsNodes = defsNew;
  bodyNodes = bodyNew;
  syncChildren(defsEl, defsNodes, 0);
  if (svgRoot.firstChild !== defsEl) svgRoot.insertBefore(defsEl, svgRoot.firstChild);
  syncChildren(svgRoot, bodyNodes, 1);
  canvasSeq = m.seq;
  return true;
}

/* The strokes the engine shows finished that Open Animate's layers, made when it had `count` strokes, don't have yet,
 * and the undos and redos done here it hadn't done (`undos`, each page's last it handled): their ids. */
function strokesPending(count, undos) {
  const handled = (undos && undos[PAGE_ID]) || 0;
  return strokes.filter((s) => s.gl && s !== live && (count === undefined || s.done === null || s.done > count))
    .map((s) => String(s.id))
    .concat(undoEvents.filter((ev) => ev.op && !ev.refused && ev.op > handled).map((ev) => ev.id));
}

/* ---------------------------------------------------------------------------------------------------------------
 * Undo and Redo of strokes, here at once. Open Animate keeps the history: its last report (history), and since it
 * what was done here it hadn't had (undoEvents: strokes lifted, undos and redos, in order) give what its history is
 * now. When the step Undo (Redo) takes is a stroke lifted here, the engine puts its layers back at once and Open
 * Animate is told to undo the same step; when it isn't a stroke, nothing is undone and the steps are named. */

let pcHistory = null;
const undoEvents = [];
let undoOp = 0;
/* Open Animate's steps strokes lifted here made, by number: the stroke's id, and whether the engine kept it. */
const strokeSteps = new Map();

function historyReceive(m) {
  pcHistory = m;
  const handled = (m.undos && m.undos[PAGE_ID]) || 0;
  /* What the report has in it already goes. */
  for (let i = undoEvents.length - 1; i >= 0; i--) {
    const ev = undoEvents[i];
    const had = ev.op ? ev.refused || ev.op <= handled : ev.made === false || (ev.count !== null && ev.count <= m.strokes);
    if (had) undoEvents.splice(i, 1);
  }
  for (const serial of strokeSteps.keys()) {
    if (strokeSteps.size <= 256) break;
    strokeSteps.delete(serial);
  }
}

/* Open Animate's history as it is now: the steps undo takes, newest first, and redo's, each {serial, name} or {id}
 * (a stroke lifted here it hasn't said it made yet). */
function historyNow() {
  const h = pcHistory;
  if (!h) return null;
  let top = h.top.map(([serial, name]) => ({ serial, name }));
  let redo = h.redo.map(([serial, name]) => ({ serial, name }));
  const handled = (h.undos && h.undos[PAGE_ID]) || 0;
  for (const ev of undoEvents) {
    if (ev.op) {
      if (ev.refused || ev.op <= handled) continue;
      if (ev.kind === 'undo') { const s = top.shift(); if (s) redo.unshift(s); }
      else { const s = redo.shift(); if (s) top.unshift(s); }
    }
    else if (ev.made !== false && (ev.count === null || ev.count > h.strokes)) {
      top.unshift({ id: ev.id, serial: ev.serial || 0, name: 'Stroke' });
      redo = [];
    }
  }
  return { top, redo };
}

/* Two fingers tapped (undo) or three (redo). */
function undoTap(redo) {
  const kind = redo ? 'redo' : 'undo';
  const word = redo ? 'Redo' : 'Undo';
  const now = glOn && engine ? historyNow() : null;
  if (!now) {
    /* No engine showing the layers (or no history yet): Open Animate's undo, as it comes. */
    send({ t: kind });
    toast(word);
    return;
  }
  const list = redo ? now.redo : now.top;
  const next = list[0];
  if (!next) { toast(redo ? 'Nothing to redo' : 'Nothing to undo'); return; }
  const mine = next.id !== undefined ? { id: next.id, kept: true } : strokeSteps.get(next.serial);
  if (mine && mine.kept) {
    const op = ++undoOp;
    const id = 'u' + op;
    const a = engine({ t: kind, stroke: mine.id, id });
    if (a && a.ok) {
      undoEvents.push({ op, id, kind });
      send({ t: kind, page: PAGE_ID, op, id: mine.id, step: next.serial || 0 });
      glRender();
      toast(word);
      return;
    }
  }
  if (mine) {
    /* A stroke lifted here the engine didn't keep: Open Animate's undo. */
    send({ t: kind });
    toast(word);
    return;
  }
  const names = [];
  for (const s of list) {
    if (s.id !== undefined || strokeSteps.has(s.serial) || names.length === 3) break;
    names.push(s.name);
  }
  flashBanner("Can't " + kind + " here: the PC's " + (redo ? 'next steps' : 'newest steps') + " aren't strokes (" +
              names.join(', ') + '). ' + word + ' them on the PC.');
}

/* A canvas just put in: its size, onion skins, and the lines drawn here that it shows now. */
function canvasShown(m) {
  const changed = m.w !== canvasW || m.h !== canvasH;
  canvasW = m.w;
  canvasH = m.h;
  art.style.width = m.w + 'px';
  art.style.height = m.h + 'px';
  onion = m.onion || [];
  if (changed || !fitted) { fitted = true; fitView(); }
  if (m.strokes !== undefined) strokes = strokes.filter((s) => s.done === null || s.done > m.strokes);
  dirty();
}

/* ---------------------------------------------------------------------------------------------------------------
 * Messages from Open Animate. */

function receive(m) {
  switch (m.t) {
    case 'state':
      state = m;
      statePreset = m.preset;
      stateAck = (m.acked && m.acked[PAGE_ID]) || 0;
      ownedShow(state);
      $('connect-screen').hidden = true;
      docHeight = m.doc_height || docHeight;
      showState();
      break;
    case 'tiles':
      tileSize = m.size;
      tiles = {};
      for (const t of m.tiles) tiles[t.name] = t;
      buildShelf();
      break;
    case 'brush':
      brushPreview = m.preview;
      if (m.preview.kind === 'dabs') addPngs(m.preview.pngs || {});
      renderBrushButton();
      break;
    case 'canvas':
      if (!glOn) canvasReceive(m);
      break;
    case 'view':
      viewReceive(m);
      break;
    case 'standin':
      standinReceive(m);
      break;
    case 'engine_grain':
      if (engine && m.grain && m.grain.name) {
        engine(Object.assign({}, m.grain, { t: 'grain' }));
        /* (Changed later in the library, it is asked for again.) */
        grainAsked.delete(m.grain.name);
        glSoon(0);
      }
      break;
    case 'engine_media':
      if (engine) engine(Object.assign({}, m, { t: 'media' }));
      break;
    case 'live': {
      const s = strokeById(m.id);
      if (s && !s.local) liveApply(s, m);
      break;
    }
    case 'engine':
      engineAck = (m.acked && m.acked[PAGE_ID]) || 0;
      pcEngine = m;
      pcPreset = statePreset;
      /* Open Animate's pen, kept for picking it again here before its pens say what it draws with. */
      if (m.setup && pcPreset) pens[pcPreset] = { setup: m.setup, brushes: m.brushes, grains: m.grains };
      engineContextApply();
      break;
    case 'engine_selection':
      engineSelection = m;
      if (engine) engine(m);
      break;
    case 'guides':
      guides = m;
      dirty();
      break;
    case 'engine_pens':
      Object.assign(pens, m.pens || {});
      engineContextApply();
      break;
    case 'engine_brush':
      brushReceived(m.brush);
      break;
    case 'engine_scene':
      /* After the views before it, and not while the Pencil draws (as they). */
      viewQueue = viewQueue.then(whenPenUp).then(() => {
        engineScene = Object.assign({}, m, { t: 'scene', pending: strokesPending(m.strokes, m.undos) });
        if (engine) engine(engineScene);
      }).catch(() => {});
      break;
    case 'history':
      historyReceive(m);
      break;
    case 'undo_refused': {
      /* Put back: Open Animate's history wasn't as this side had it. */
      const ev = undoEvents.find((x) => x.op === m.op);
      if (ev) {
        ev.refused = true;
        if (engine) engine({ t: 'unpredict', id: ev.id });
        if (glOn) glSoon(0);
      }
      flashBanner(m.why || "Open Animate didn't take it");
      break;
    }
    case 'done': {
      const ev = undoEvents.find((x) => !x.op && x.id === String(m.id));
      if (ev) {
        ev.count = m.count;
        ev.made = !!m.undo;
        ev.serial = m.step || 0;
        if (m.step) strokeSteps.set(m.step, { id: ev.id, kept: ev.kept });
      }
      const s = strokeById(m.id);
      if (!s) break;
      if (m.undo) { s.done = m.count; dirty(); }
      else {
        /* It made nothing there: nothing of it shown here either. */
        if (s.gl && engine) { engine({ t: 'unpredict', id: String(s.id) }); glSoon(0); }
        if (s.cuts) cutRestore();
        strokeDrop(s);
      }
      break;
    }
    case 'input_log_saved': {
      clearTimeout(logTimer);
      flashBanner('Input log saved on the PC (' + m.rows + ' events)');
      break;
    }
    case 'refused': {
      /* What the engine showed finished before the answer goes. */
      if (engine) engine({ t: 'unpredict', id: String(m.id) });
      if (glOn) glSoon(0);
      const s = strokeById(m.id);
      if (s && s === live) penCancel(false);
      else if (s) { if (s.cuts) cutRestore(); strokeDrop(s); }
      flashBanner(m.why);
      break;
    }
  }
}

/* ---------------------------------------------------------------------------------------------------------------
 * Banners and toasts. */

let bannerTimer = 0;
function flashBanner(text) {
  const b = $('banner');
  b.textContent = text;
  b.hidden = false;
  clearTimeout(bannerTimer);
  bannerTimer = setTimeout(() => showState(), 2200);
}
let toastTimer = 0;
function toast(text) {
  const t = $('toast');
  t.textContent = text;
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { t.hidden = true; }, 700);
}

/* ---------------------------------------------------------------------------------------------------------------
 * Widgets: number fields (drag across, tap to type), toggles, dropdowns with popovers. */

let interacting = 0;     // a field being dragged or typed in: the header waits to be rebuilt
let stateWaiting = false;

const el = (tag, cls, text) => {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
};

/* A number in an ImGui format, as the PC's header writes it: %.1f, %d and %%. */
function fmt(format, v) {
  return format.replace(/%\.(\d)f|%d|%%/g, (m, d) =>
    m === '%%' ? '%' : m === '%d' ? String(Math.round(v)) : Number(v).toFixed(Number(d)));
}

/* A number field. `slider`: the fill shows where the value is in min..max. */
function numberField({ format, value, min, max, speed, slider = false, integer = false, disabled = false, width = 0,
                       onChange, onEnd = null }) {
  const f = el('div', 'field' + (disabled ? ' disabled' : ''));
  if (width) f.style.width = width + 'px';
  const fill = el('div', 'fill');
  const label = el('div', 'label');
  f.append(fill, label);
  let v = value;
  const show = () => {
    label.textContent = fmt(format, v);
    fill.style.width = slider ? `${Math.min(Math.max((v - min) / (max - min), 0), 1) * 100}%` : '0';
  };
  show();
  if (disabled) return f;
  let start = null;
  f.addEventListener('pointerdown', (e) => {
    e.stopPropagation();
    f.setPointerCapture(e.pointerId);
    start = { x: e.clientX, v, moved: false, id: e.pointerId };
    interacting++;
  });
  f.addEventListener('pointermove', (e) => {
    if (!start || e.pointerId !== start.id) return;
    const dx = e.clientX - start.x;
    if (!start.moved && Math.abs(dx) < 6) return;
    start.moved = true;
    const step = slider ? (max - min) / Math.max(f.clientWidth, 1) : speed;
    v = Math.min(Math.max(start.v + dx * step, min), max);
    if (integer) v = Math.round(v);
    show();
    onChange(v);
  });
  const end = (e) => {
    if (!start || e.pointerId !== start.id) return;
    const moved = start.moved;
    start = null;
    interacting--;
    if (!moved) typeIn();
    else {
      if (onEnd) onEnd();
      flushState();
    }
  };
  f.addEventListener('pointerup', end);
  f.addEventListener('pointercancel', end);
  const typeIn = () => {
    interacting++;
    const input = el('input');
    input.type = 'text';
    input.inputMode = 'decimal';
    input.value = String(Math.round(v * 1000) / 1000);
    f.append(input);
    input.focus();
    input.select();
    let done = false;
    const finish = (keep) => {
      if (done) return;
      done = true;
      const n = parseFloat(input.value);
      input.remove();
      if (keep && Number.isFinite(n)) {
        v = Math.min(Math.max(n, min), max);
        if (integer) v = Math.round(v);
        show();
        onChange(v);
        if (onEnd) onEnd();
      }
      interacting--;
      flushState();
    };
    input.addEventListener('keydown', (e) => {
      if (e.key === 'Enter') finish(true);
      if (e.key === 'Escape') finish(false);
    });
    input.addEventListener('blur', () => finish(true));
  };
  return f;
}

function toggle(label, on, onClick, tip, enabled = true) {
  const b = el('button', on ? 'on' : '', label);
  if (tip) b.title = tip;
  b.disabled = !enabled;
  b.addEventListener('click', (e) => { e.stopPropagation(); onClick(); });
  return b;
}

function check(label, on, onClick, enabled = true) {
  const c = el('div', 'check' + (on ? ' on' : '') + (enabled ? '' : ' disabled'));
  c.append(el('div', 'box'), el('span', '', label));
  if (enabled) c.addEventListener('click', (e) => { e.stopPropagation(); onClick(!on); });
  return c;
}

function joined(...items) {
  const j = el('div', 'joined');
  j.append(...items);
  return j;
}

let openPopover = null;
function closePopovers() {
  if (openPopover) {
    openPopover.el.remove();
    openPopover = null;
    flushState();
  }
}

/* A popover below `anchor`, its content made by `build` (made again as the settings change while it's open). */
function popover(anchor, id, build) {
  const wasOpen = openPopover && openPopover.id === id;
  closePopovers();
  if (wasOpen) return;
  const p = el('div', 'popover');
  build(p);
  popoverLayer.append(p);
  const r = anchor.getBoundingClientRect();
  let left = r.left;
  const width = p.offsetWidth;
  if (left + width > innerWidth - 8) left = Math.max(8, r.right - width);
  p.style.left = left + 'px';
  p.style.top = r.bottom + 4 + 'px';
  p.addEventListener('pointerdown', (e) => e.stopPropagation());
  openPopover = { el: p, id, anchor, build };
}
function popoverRefresh() {
  if (!openPopover) return;
  const p = openPopover.el;
  const scroll = p.scrollTop;
  p.replaceChildren();
  openPopover.build(p);
  p.scrollTop = scroll;
}
document.addEventListener('pointerdown', (e) => {
  if (openPopover && !openPopover.el.contains(e.target) && !openPopover.anchor.contains(e.target)) closePopovers();
});

function dropdown(label, id, tip, build) {
  const b = el('button', 'dropdown', label);
  if (tip) b.title = tip;
  b.addEventListener('click', (e) => { e.stopPropagation(); popover(b, id, build); });
  return b;
}

function withPressure(field, on, onClick, tip) {
  const w = el('div', 'with-pressure');
  const b = el('button', on ? 'on' : '');
  b.title = tip;
  b.append(el('div', 'pen-icon'));
  b.addEventListener('click', (e) => { e.stopPropagation(); onClick(); });
  w.append(field, b);
  return w;
}

function panel(name, build) {
  const p = el('div', 'panel' + (panelsOpen.has(name) ? ' open' : ''));
  const head = el('div', 'panel-head', name);
  const body = el('div', 'panel-body');
  head.addEventListener('click', () => {
    if (panelsOpen.has(name)) panelsOpen.delete(name); else panelsOpen.add(name);
    p.classList.toggle('open');
  });
  build(body);
  p.append(head, body);
  return p;
}
const panelsOpen = new Set();

/* A curve from (0, 0) to (1, 1) through two handles, dragged about (the pressure curves). */
function curveEditor(curve, onChange) {
  const c = el('canvas', 'curve');
  let handles = curve.slice();
  const paint = () => {
    const dpr = devicePixelRatio || 1;
    const w = c.clientWidth || 230, h = c.clientHeight || 160;
    c.width = w * dpr;
    c.height = h * dpr;
    const ctx = c.getContext('2d');
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    const pad = 10, at = (x, y) => [pad + x * (w - 2 * pad), h - pad - y * (h - 2 * pad)];
    ctx.strokeStyle = '#333';
    ctx.lineWidth = 1;
    for (let i = 0; i <= 4; i++) {
      const [x0, y0] = at(i / 4, 0), [x1, y1] = at(i / 4, 1);
      ctx.beginPath(); ctx.moveTo(x0, y0); ctx.lineTo(x1, y1); ctx.stroke();
      const [a0, b0] = at(0, i / 4), [a1, b1] = at(1, i / 4);
      ctx.beginPath(); ctx.moveTo(a0, b0); ctx.lineTo(a1, b1); ctx.stroke();
    }
    const p0 = at(0, 0), p1 = at(handles[0], handles[1]), p2 = at(handles[2], handles[3]), p3 = at(1, 1);
    ctx.strokeStyle = '#777';
    ctx.beginPath(); ctx.moveTo(...p0); ctx.lineTo(...p1); ctx.moveTo(...p3); ctx.lineTo(...p2); ctx.stroke();
    ctx.strokeStyle = '#e6e6e6';
    ctx.lineWidth = 2;
    ctx.beginPath(); ctx.moveTo(...p0); ctx.bezierCurveTo(...p1, ...p2, ...p3); ctx.stroke();
    ctx.fillStyle = '#4772b3';
    for (const p of [p1, p2]) { ctx.beginPath(); ctx.arc(p[0], p[1], 7, 0, Math.PI * 2); ctx.fill(); }
  };
  requestAnimationFrame(paint);
  let dragging = -1;
  const toCurve = (e) => {
    const r = c.getBoundingClientRect(), pad = 10;
    return [Math.min(Math.max((e.clientX - r.left - pad) / (r.width - 2 * pad), 0), 1),
            Math.min(Math.max(1 - (e.clientY - r.top - pad) / (r.height - 2 * pad), 0), 1)];
  };
  c.addEventListener('pointerdown', (e) => {
    e.stopPropagation();
    c.setPointerCapture(e.pointerId);
    const [x, y] = toCurve(e);
    dragging = Math.hypot(x - handles[0], y - handles[1]) <= Math.hypot(x - handles[2], y - handles[3]) ? 0 : 1;
    interacting++;
  });
  c.addEventListener('pointermove', (e) => {
    if (dragging < 0) return;
    const [x, y] = toCurve(e);
    handles[dragging * 2] = x;
    handles[dragging * 2 + 1] = y;
    paint();
    onChange(handles.slice());
  });
  const up = () => {
    if (dragging < 0) return;
    dragging = -1;
    interacting--;
    flushState();
  };
  c.addEventListener('pointerup', up);
  c.addEventListener('pointercancel', up);
  return c;
}

function swatch(color, tip, onChange) {
  const s = el('div', 'swatch');
  s.title = tip;
  const chip = el('div', 'chip');
  chip.style.background = rgba([color[0], color[1], color[2], 1]);
  const input = el('input');
  input.type = 'color';
  const hex = (v) => Math.round(Math.min(Math.max(v, 0), 1) * 255).toString(16).padStart(2, '0');
  input.value = '#' + hex(color[0]) + hex(color[1]) + hex(color[2]);
  input.addEventListener('focus', () => interacting++);
  input.addEventListener('input', () => {
    const v = input.value;
    const rgb = [1, 3, 5].map((i) => parseInt(v.substr(i, 2), 16) / 255);
    chip.style.background = v;
    onChange([...rgb, color[3]]);
  });
  input.addEventListener('blur', () => { interacting = Math.max(0, interacting - 1); flushState(); });
  s.append(chip, input);
  return s;
}

/* ---------------------------------------------------------------------------------------------------------------
 * The header: the PC's Draw header, drawn from the description the viewport draws it from (state.header, from
 * editors/draw_header_items.hh): the same items, labels, ranges and tooltips. A change goes back as the item's id and
 * its new value, made on the PC as a click on its own header would make it. */

const CUTS = ['FILL_ERASER', 'STROKE_ERASER', 'TRIMMER'];
/* The PC's frame height in this page's pixels: the items' widths are in frame heights. */
const FRAME = 28;
/* The brush button's picture: of stamps, drawn on one canvas moved from each header into the next. The header is made
 * again after every change, and a canvas of its own each time took 20 ms (and Safari drops the oldest of a page's WebGL
 * contexts, the drawing's own, once there are too many). A plain line's goes on another. */
let brushPreview = null, brushSlot = null, brushRenderer = null, brushLine = null;
let brushPainted = null;   // the preview the stamps' canvas shows
/* While the Size field is dragged: the pen's circle at the new size in the view's middle, as the PC's viewport
 * shows it (draw_size_live). */
let sizeLive = false;

function showState() {
  if (!state) return;
  $('switch-screen').hidden = state.tool === 'DRAW';
  const b = $('banner');
  if (state.tool === 'DRAW' && state.refused) {
    b.textContent = state.refused;
    b.hidden = false;
  }
  else if (!bannerTimer || b.hidden) b.hidden = true;
  bannerTimer = 0;
  eraseShow();
  if (interacting > 0) {
    stateWaiting = true;
    return;
  }
  buildHeader();
  buildShelf();
  popoverRefresh();
}

function flushState() {
  if (interacting === 0 && stateWaiting) {
    stateWaiting = false;
    buildHeader();
    buildShelf();
    popoverRefresh();
  }
}

function headerSend(it, value) {
  owned.set(it.id, { value, seq: send({ t: 'header', id: it.id, value }) });
  ownedShow(state);
  engineContextApply();
}

/* The item of `id` in the header as it is now (a popover made again finds its items afresh). */
function headerFind(id, items = null) {
  if (!state || !state.header) return null;
  for (const it of items || [...state.header.left, ...state.header.right]) {
    if (it.id === id) return it;
    if (it.children) {
      const found = headerFind(id, it.children);
      if (found) return found;
    }
  }
  return null;
}

/* An icon from scripts/icons (white draws), as the PC's choice buttons show it. */
function headerIcon(name) {
  const svg = state.header.icons && state.header.icons[name];
  const img = el('img', 'icon');
  if (svg) img.src = 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(svg);
  img.alt = name;
  return img;
}

function headerItem(it) {
  switch (it.kind) {
    case 'brush':
      return brushButton(it);
    case 'size':
    case 'number':
    case 'bar': {
      const size = it.kind === 'size';
      const f = numberField({
        format: it.label, value: it.value, min: it.min, max: it.max, speed: it.speed, slider: it.slider,
        integer: it.integer, disabled: it.enabled === false,
        width: it.kind === 'bar' ? 0 : Math.round(it.width * FRAME),
        onChange: (v) => {
          if (size) {
            /* The circle shows the size being set before the PC's state comes back. */
            state.size_px = v;
            sizeLive = true;
            dirty();
          }
          headerSend(it, it.integer ? Math.round(v) : v);
        },
        onEnd: () => {
          if (size) { sizeLive = false; dirty(); }
          if (it.keep) send({ t: 'keep', keep: it.keep });
        },
      });
      f.title = it.tip || '';
      if (it.children) {
        /* An arrow joined to it opens the rest (Stabilization's Wobble Filter). */
        const arrow = el('button', 'dropdown pressure-arrow' + (it.lit ? ' on' : ''));
        arrow.title = 'Stabilization options';
        arrow.addEventListener('click', (e) => {
          e.stopPropagation();
          popover(arrow, it.id, (p) => headerStack(p, (headerFind(it.id) || it).children || []));
        });
        return joined(f, arrow);
      }
      if (!it.pressure) return f;
      return withPressure(f, it.pressure.on, () => headerSend({ id: it.id + '.pressure' }, !it.pressure.on),
                          it.pressure.tip);
    }
    case 'choice':
      return joined(...it.options.map((o, i) => {
        const b = toggle(o.icon ? '' : o.label, i === it.current, () => headerSend(it, i), o.tip);
        if (o.icon) { b.classList.add('icon-button'); b.append(headerIcon(o.icon)); }
        return b;
      }));
    case 'toggle': {
      const b = toggle(it.label, it.on, () => headerSend(it, !it.on), it.tip);
      b.disabled = it.enabled === false;
      return b;
    }
    case 'check': {
      const c = check(it.label, it.on, (v) => headerSend(it, v), it.enabled !== false);
      c.title = it.tip || '';
      return c;
    }
    case 'label':
      return el('span', 'header-label', it.label);
    case 'note': {
      const n = el('div', 'note', it.label);
      if (it.width) n.style.maxWidth = Math.round(it.width * FRAME) + 'px';
      return n;
    }
    case 'section':
      return el('div', 'section', it.label);
    case 'space':
      return el('div', 'space');
    case 'folder':
      return panel(it.label, (b) => headerStack(b, it.children || []));
    case 'dropdown':
      return dropdown(it.label, it.id, it.tip, (p) => {
        const now = headerFind(it.id) || it;
        headerStack(p, now.children || []);
        /* This iPad's own, after the PC's Options. */
        if (it.id === 'draw_options') { renderOptions(p); pencilOptions(p); }
      });
    case 'curve': {
      const c = curveEditor(it.value, (v) => headerSend(it, v));
      c.title = it.tip || '';
      if (!it.linear) return c;
      const row = el('div', 'curve-row');
      const reset = el('button', '', 'Linear');
      reset.addEventListener('click', (e) => { e.stopPropagation(); headerSend(it, it.linear); });
      row.append(c, reset);
      return row;
    }
    case 'swatch':
      return swatch(it.value, it.tip || '', (c) => headerSend(it, c));
    case 'pressure': {
      const b = el('button', it.on ? 'on' : '');
      b.title = it.tip || '';
      b.append(el('div', 'pen-icon'));
      b.addEventListener('click', (e) => { e.stopPropagation(); headerSend(it, !it.on); });
      const arrow = el('button', 'dropdown pressure-arrow');
      arrow.title = 'Pressure options';
      arrow.addEventListener('click', (e) => {
        e.stopPropagation();
        popover(arrow, it.id, (p) => headerStack(p, (headerFind(it.id) || it).children || []));
      });
      return joined(b, arrow);
    }
  }
  return el('span');
}

/* A dropdown's items: one under the other, but those on the row before (`same_line`). */
function headerStack(parent, items) {
  let row = null;
  for (const it of items) {
    const e = headerItem(it);
    if (it.same_line && row) { row.append(e); continue; }
    row = el('div', 'row');
    row.append(e);
    parent.append(row);
  }
}

function buildHeader() {
  if (!state.header) return;
  toolStrip.replaceChildren(...state.header.left.map(headerItem));
  sharedStrip.replaceChildren(...state.header.right.map(headerItem));
  renderBrushButton();
}

function brushButton(it) {
  const b = el('button', 'brush-button dropdown');
  b.title = it.tip || 'The line brush: ' + state.brush;
  brushSlot = b;
  b.addEventListener('click', (e) => { e.stopPropagation(); popover(b, 'brush', brushPopover); });
  return b;
}

function renderBrushButton() {
  if (!brushSlot || !brushPreview || !brushSlot.isConnected) return;
  const dpr = devicePixelRatio || 1;
  const w = 96, h = 24;
  const shown = (canvas) => {
    if (canvas.parentNode !== brushSlot) brushSlot.replaceChildren(canvas);
    if (canvas.width === w * dpr && canvas.height === h * dpr) return false;
    canvas.width = w * dpr;
    canvas.height = h * dpr;
    return true;
  };
  if (brushPreview.kind === 'dabs') {
    if (!brushRenderer) brushRenderer = new DabRenderer(el('canvas'), true);
    if (!shown(brushRenderer.canvas) && brushPainted === brushPreview) return;
    const sets = new Map();
    for (const im of brushPreview.images) sets.set(String(im.id), im.add);
    drawDabs(brushRenderer, [{ dabs: sets, own: brushPreview.own }], { a: 1, b: 0, c: 0, d: 1, e: 0, f: 0 }, w, h);
    /* (Painted again when its pictures have loaded.) */
    const loaded = (im) => { const i = brushImages.get(String(im.id)); return i && i.complete && i.naturalWidth > 0; };
    brushPainted = brushPreview.images.every(loaded) ? brushPreview : null;
  }
  else {
    if (!brushLine) brushLine = el('canvas');
    shown(brushLine);
    const ctx = brushLine.getContext('2d');
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);
    drawVarLine(ctx, brushPreview.add, brushPreview.color, { a: 1, b: 0, c: 0, d: 1, e: 0, f: 0 });
  }
}

function brushPopover(p) {
  if (state.brush_recent.length) {
    p.append(el('div', 'section', 'Recently Used'));
    state.brush_recent.forEach((name, i) => {
      const item = el('div', 'list-item', name || 'Plain');
      item.addEventListener('click', () => { send({ t: 'brush_recent', index: i }); closePopovers(); });
      p.append(item);
    });
  }
  p.append(el('div', 'section', 'Brush Tip Shape'));
  for (const name of state.brush_shapes) {
    const item = el('div', 'list-item' + (state.brush === name ? ' on' : ''), name);
    item.addEventListener('click', () => { send({ t: 'brush', name }); });
    p.append(item);
  }
}

/* The Render section, this iPad's own Viewport Shading, with the PC's tooltips. */
function renderOptions(p) {
  p.append(el('div', 'section', 'Render'));
  const off = glOn ? '' : " (this iPad's page draws without the PC's renderer, so it has no effect)";
  const rendered = render.shading === 'rendered';
  p.append(joined(
    toggle('Solid', !rendered, () => renderSet({ shading: 'solid' }),
           'Everything drawn on the GPU, as sharp as the zoom shows it: lines that mix, water edges and dual tips are ' +
           'drawn plain' + off, glOn),
    toggle('Rendered', rendered, () => renderSet({ shading: 'rendered' }),
           "At the camera's pixels, every line painted as it renders" + off, glOn)));
  if (!rendered) {
    const c = check('Clip Line Art Lines', render.lineArt, (v) => renderSet({ lineArt: v }), glOn);
    c.title = 'Lines that stay inside the line art are kept inside it in Solid too, painted plain on the CPU. Off: ' +
              'drawn as plain stamps like the rest, spilling past the line art.';
    p.append(c);
    return;
  }
  p.append(el('div', 'note', 'Quality'));
  const choices = [
    ['fast', 'Fast', 'Zoomed in, each camera pixel a hard square, some a screen pixel wider than others at a zoom ' +
                     'between whole steps; zoomed out, read smoothly from the nearest.'],
    ['default', 'Default', 'Each screen pixel shows the average of the camera pixels under it: zoomed in, every pixel ' +
                           'as wide as the next, its edge blended into one screen pixel; zoomed out, none skipped.'],
    ['high', 'High Quality', 'Zoomed in, smooth between the camera pixels; zoomed out, averaged down from pixels ' +
                             'twice as fine again, for the smoothest edges (a bigger picture to draw).'],
  ];
  p.append(joined(...choices.map(([id, label, tip]) =>
    toggle(label, render.quality === id, () => renderSet({ quality: id }), tip, glOn))));
}

/* This iPad's own, under the PC's Options: the Pencil's pressure before the pen's curve, and the input log. */
function pencilOptions(p) {
  p.append(el('div', 'section', 'Pencil'));
  p.append(curveEditor(pencil, (c) => {
    pencil = c;
    try { localStorage.setItem('oa-pencil-curve', JSON.stringify(c)); } catch (e) { /* not kept */ }
  }));
  const sendLog = el('button', '', 'Send Input Log');
  sendLog.title = "The canvas's last touches and Pencil strokes, saved on the PC for finding out what this iPad sends";
  sendLog.addEventListener('click', (e) => {
    e.stopPropagation();
    closePopovers();
    if (!ws || ws.readyState !== 1) { flashBanner("Not connected: the input log wasn't sent"); return; }
    /* With what the page made of the touches: its mode and whether the Pencil is drawing. */
    const page = { mode: state && state.mode, tool: state && state.tool, touches: touches.size, penDown,
                   secure: isSecureContext, timing: timed && timingRows() };
    send({ t: 'input_log', agent: navigator.userAgent, page, events: inputLog });
    /* The PC answers when it has saved it. */
    clearTimeout(logTimer);
    logTimer = setTimeout(() => flashBanner("The input log didn't reach Open Animate: try again"), 5000);
    toast('Sending the input log');
  });
  p.append(sendLog);
  const timing = check('Show Timing', timingOn, timingSet);
  timing.title = 'How fast the last stroke was drawn on this iPad, in the corner';
  p.append(timing);
}

/* ---------------------------------------------------------------------------------------------------------------
 * The shelf: the PC's Draw shelf (draw_shelf.cc), one tile for each kind of pen, with its pictures. */

let longPress = 0;

function buildShelf() {
  if (!state) return;
  shelfTabs.replaceChildren();
  const items = (state.shelf || []).filter((s) => s.pen).map((s) => {
    const t = el('div', 'tile' + (s.mode === state.mode ? ' on' : ''));
    const c = el('canvas');
    t.append(c, el('div', 'name', s.name));
    paintTile(c, tiles[s.pen]);
    let timer = 0, held = false;
    t.addEventListener('pointerdown', () => {
      held = false;
      timer = setTimeout(() => { held = true; tileMenu(t, s.pen); }, 550);
    });
    const clear = () => clearTimeout(timer);
    t.addEventListener('pointerup', clear);
    t.addEventListener('pointercancel', clear);
    t.addEventListener('pointerleave', clear);
    t.addEventListener('click', (e) => {
      e.stopPropagation();
      if (!held) presetPick(s.pen);
    });
    return t;
  });
  shelfTiles.replaceChildren(...items);
}

function tileMenu(anchor, pen) {
  popover(anchor, 'tile:' + pen, (box) => {
    const back = el('div', 'list-item', 'Put Back');
    back.addEventListener('click', () => { send({ t: 'preset_reset', name: pen }); closePopovers(); });
    box.append(back);
  });
}

function paintTile(c, pic) {
  const dpr = devicePixelRatio || 1;
  c.width = tileSize * dpr;
  c.height = tileSize * dpr;
  if (!pic) return;
  const ctx = c.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  const I = { a: 1, b: 0, c: 0, d: 1, e: 0, f: 0 };
  for (const r of pic.rects) {
    ctx.fillStyle = rgba(r.c);
    ctx.beginPath();
    if (ctx.roundRect) ctx.roundRect(r.a[0], r.a[1], r.b[0] - r.a[0], r.b[1] - r.a[1], r.r);
    else ctx.rect(r.a[0], r.a[1], r.b[0] - r.a[0], r.b[1] - r.a[1]);
    ctx.fill();
  }
  for (const s of pic.strokes) {
    if (s.plain) {
      ctx.strokeStyle = rgba(s.c);
      ctx.lineWidth = s.p[2] * 2;
      ctx.lineCap = 'butt';
      ctx.lineJoin = 'round';
      ctx.beginPath();
      for (let i = 0; i < s.p.length; i += 4) {
        if (i === 0) ctx.moveTo(s.p[i], s.p[i + 1]); else ctx.lineTo(s.p[i], s.p[i + 1]);
      }
      ctx.stroke();
    }
    else drawVarLine(ctx, s.p, s.c, I);
  }
  for (const d of pic.dots) {
    ctx.fillStyle = rgba(d.c);
    ctx.beginPath();
    if (d.square) ctx.rect(d.x - d.r, d.y - d.r, d.r * 2, d.r * 2);
    else ctx.arc(d.x, d.y, d.r, 0, Math.PI * 2);
    ctx.fill();
  }
}

/* ---------------------------------------------------------------------------------------------------------------
 * Start. */

addEventListener('resize', () => { sizeCanvases(); if (canvasW) fitView(); if (glOn) glSoon(0); });
sizeCanvases();
connect();
