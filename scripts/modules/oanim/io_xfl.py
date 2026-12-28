"""XFL documents (the newer .fla files): a zip of XML (DOMDocument.xml, LIBRARY/<symbol>.xml,
bin/Media N.dat), or the same unzipped as a folder with its .xfl file. Read into the objects the binary .fla
reader makes (io_fla), so the one converter turns either into Open Animate layers.

Shapes are fills and strokes with edges, as in the binary format: each Edge has a fill on its left
(fillStyle0) and right (fillStyle1) and a stroke; its `edges` text is "!x y" (move), "|x y" or "/x y" (line),
"[cx cy x y" or "]cx cy x y" (quadratic), in twips, a number "#HHHHHH.HH" being 24.8 fixed point in hex
(fla-viewer's notes on XFL). Bitmaps in bin/ are the binary format's media streams as they are.
"""

import math
import os
import re
import struct
import xml.etree.ElementTree as ET
import zipfile
import zlib

from . import io_fla
from .io_fla import Obj

NS = '{http://ns.adobe.com/xfl/2008/}'
TWIPS = 20.0


def is_xfl(path):
    """Whether `path` is an XFL document: a zip (a newer .fla) or an .xfl project file."""
    if path.lower().endswith('.xfl'):
        return True
    with open(path, 'rb') as f:
        return f.read(4) == b'PK\x03\x04'


def _zip_entries(path):
    """Every file in a zip, by name. When its central directory is wrong (Animate leaves some so), the
    entries are read one by one from their own headers instead."""
    try:
        with zipfile.ZipFile(path) as z:
            return {i.filename: z.read(i) for i in z.infolist() if not i.is_dir()}
    except (zipfile.BadZipFile, OSError, EOFError, zlib.error):
        pass
    data = open(path, 'rb').read()
    out = {}
    p = 0
    while True:
        p = data.find(b'PK\x03\x04', p)
        if p < 0 or p + 30 > len(data):
            break
        _ver, flags, method, _t, _d, _crc, csize, _usize, nlen, xlen = struct.unpack_from('<HHHHHIIIHH', data, p + 4)
        name = data[p + 30:p + 30 + nlen].decode('utf-8' if flags & 0x800 else 'cp437', 'replace')
        start = p + 30 + nlen + xlen
        try:
            if method == 8:
                d = zlib.decompressobj(-15)
                body = d.decompress(data[start:] if flags & 8 else data[start:start + csize])
                used = len(data) - start - len(d.unused_data) if flags & 8 else csize
            elif method == 0:
                body, used = data[start:start + csize], csize
            else:
                p = start
                continue
        except zlib.error:
            p = start
            continue
        if not name.endswith('/'):
            out[name] = body
        p = start + max(used, 0)
    return out


class Files:
    """The document's files by path inside it ('DOMDocument.xml', 'LIBRARY/x.xml', 'bin/Media 1.dat')."""

    def __init__(self, path):
        if path.lower().endswith('.xfl'):
            root = os.path.dirname(os.path.abspath(path))
            self.entries = None
            self.root = root
        else:
            self.entries = {k.replace('\\', '/'): v for k, v in _zip_entries(path).items()}
            self.root = None

    def read(self, name):
        if self.entries is not None:
            if name in self.entries:
                return self.entries[name]
            # Names differ in case on some saves.
            low = name.lower()
            for k, v in self.entries.items():
                if k.lower() == low:
                    return v
            return None
        full = os.path.join(self.root, *name.split('/'))
        return open(full, 'rb').read() if os.path.isfile(full) else None


def _local(tag):
    return tag[len(NS):] if tag.startswith(NS) else tag


def _kids(el, name):
    """The children of `el` called `name` (the XFL namespace or none)."""
    return [c for c in el if _local(c.tag) == name]


def _kid(el, name):
    for c in el:
        if _local(c.tag) == name:
            return c
    return None


def _number(text):
    """An edge coordinate: decimal, or "#HHHHHH.HH" (24.8 fixed point in hex, two's complement)."""
    if text.startswith('#'):
        whole, _, frac = text[1:].partition('.')
        v = (int(whole, 16) << 8) | (int(frac[:2].ljust(2, '0'), 16) if frac else 0)
        # Negative numbers are written whole, as 32 bits (FFFE99.0D); short ones are positive.
        if len(whole) >= 6 and v & 0x80000000:
            v -= 1 << 32
        return v / 256.0
    return float(text)


def _color(hex_text, alpha=1.0):
    """'#RRGGBB' and an alpha (0-1) as the binary format's colour word (R, G, B, A from the low byte)."""
    h = (hex_text or '#000000').lstrip('#')
    if len(h) == 3:
        h = ''.join(c * 2 for c in h)
    r, g, b = int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)
    a = max(0, min(255, round(float(alpha) * 255)))
    return r | g << 8 | b << 16 | a << 24


def _matrix(el):
    """An element's matrix (a b c d tx ty, pixels), identity without one."""
    holder = _kid(el, 'matrix')
    m = _kid(holder, 'Matrix') if holder is not None else None
    if m is None:
        return (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
    g = lambda k, d: float(m.get(k, d))
    return (g('a', 1), g('b', 0), g('c', 0), g('d', 1), g('tx', 0), g('ty', 0))


def _fill(style_el, notes):
    """A FillStyle's (or a stroke's fill) as the binary reader's fill."""
    for c in style_el:
        kind = _local(c.tag)
        if kind == 'SolidColor':
            return {'color': _color(c.get('color'), c.get('alpha', 1)), 'kind': 'solid'}
        if kind in ('LinearGradient', 'RadialGradient'):
            stops = [(round(float(e.get('ratio', 0)) * 255), _color(e.get('color'), e.get('alpha', 1)))
                     for e in _kids(c, 'GradientEntry')]
            ends = {'reflect': 4, 'repeat': 8}.get(c.get('spreadMethod', ''), 0)
            return {'kind': 'gradient', 'stops': stops, 'color': stops[0][1] if stops else 0, 'matrix': _matrix(c),
                    'radial': kind == 'RadialGradient', 'flags': ends,
                    'focal': float(c.get('focalPointRatio', 0)) * 255}
        if kind == 'BitmapFill':
            return {'kind': 'bitmap', 'color': 0, 'path': c.get('bitmapPath', ''), 'matrix': _matrix(c),
                    'clipped': c.get('bitmapIsClipped') == 'true'}
    return {'color': _color('#000000'), 'kind': 'solid'}


_TOKENS = re.compile(r'[!|/\[\]]|S\d+|[^\s!|/\[\]S]+')


def _edges(text):
    """An Edge's `edges` text as segments ((x0, y0), ctrl or None, (x1, y1)), in twips."""
    out = []
    at = None
    tokens = _TOKENS.findall(text)
    i = 0

    def take(n):
        nonlocal i
        vals = []
        while len(vals) < n and i < len(tokens):
            t = tokens[i]
            if t in '!|/[]' or t.startswith('S'):
                break
            vals.append(_number(t))
            i += 1
        return vals if len(vals) == n else None

    while i < len(tokens):
        t = tokens[i]
        i += 1
        if t == '!':
            p = take(2)
            if p:
                at = (p[0], p[1])
        elif t in '|/':
            p = take(2)
            if p and at is not None:
                out.append((at, None, (p[0], p[1])))
                at = (p[0], p[1])
        elif t in '[]':
            p = take(4)
            if p and at is not None:
                out.append((at, (p[0], p[1]), (p[2], p[3])))
                at = (p[2], p[3])
    return out


def _line(stroke, notes):
    """A SolidStroke (or a dashed one, or the like) as the binary reader's line."""
    fill_el = _kid(stroke, 'fill')
    paint = _fill(fill_el, notes) if fill_el is not None else {'color': _color('#000000'), 'kind': 'solid'}
    if _local(stroke.tag) != 'SolidStroke':
        notes.append('stroke style (dashed, dotted, ...) drawn solid')
    return {'color': paint['color'], 'paint': paint, 'width': round(float(stroke.get('weight', 1)) * TWIPS),
            'cap': {'none': 0, 'square': 2}.get(stroke.get('caps'), 1),
            'join': {'miter': 0, 'bevel': 2}.get(stroke.get('joints'), 1)}


def _morph(el, start, end):
    """A shape tween's MorphShape as the binary reader's: runs of curves, each as it starts and as it ends. Its fills and
    lines are numbered in the shapes it goes from and to (`start`, `end`: shape data), so both's are listed. None where
    it is not as expected."""
    def point(text):
        x, y = (text or '0,0').split(',')[:2]
        return _number(x.strip()), _number(y.strip())

    try:
        segments = []
        holder = _kid(el, 'morphSegments')
        for s in _kids(holder, 'MorphSegment') if holder is not None else []:
            curves = [((point(c.get('controlPointA')), point(c.get('anchorPointA'))),
                       (point(c.get('controlPointB')), point(c.get('anchorPointB'))), c.get('isLine') == 'true')
                      for c in _kids(s, 'MorphCurves')]
            pairs = []
            for name, styles in (('strokeIndex', 'lines'), ('fillIndex', 'fills')):
                a, b = int(s.get(name + '1', -1)), int(s.get(name + '2', -1))
                if a >= len(start[styles]) or b >= len(end[styles]):
                    return None
                pairs.append((a, b + len(start[styles]) if b >= 0 else -1))
            segments.append({'lines': pairs[0], 'fills': pairs[1], 'curves': curves,
                             'start': (point(s.get('startPointA')), point(s.get('startPointB')))})
    except ValueError:
        return None
    return {'segments': segments, 'fills': start['fills'] + end['fills'], 'lines': start['lines'] + end['lines']} \
        if segments else None


def _shape(el, notes):
    """A DOMShape as the binary reader's shape data."""
    fills, lines = [], []
    fills_el = _kid(el, 'fills')
    by_index = {}
    if fills_el is not None:
        for f in _kids(fills_el, 'FillStyle'):
            by_index[int(f.get('index', len(by_index) + 1))] = _fill(f, notes)
    fills = [by_index.get(i + 1, {'color': 0, 'kind': 'solid'}) for i in range(max(by_index, default=0))]
    strokes_el = _kid(el, 'strokes')
    by_index = {}
    if strokes_el is not None:
        for s in _kids(strokes_el, 'StrokeStyle'):
            stroke = next(iter(s), None)
            if stroke is None:
                continue
            by_index[int(s.get('index', len(by_index) + 1))] = _line(stroke, notes)
    lines = [by_index.get(i + 1, {'color': 0, 'width': 0}) for i in range(max(by_index, default=0))]
    edges = []
    edges_el = _kid(el, 'edges')
    if edges_el is not None:
        for e in _kids(edges_el, 'Edge'):
            f0, f1 = int(e.get('fillStyle0', 0)), int(e.get('fillStyle1', 0))
            ln = int(e.get('strokeStyle', 0))
            for (p0, ctrl, p1) in _edges(e.get('edges', '')):
                edges.append((p0, ctrl, p1, f0, f1, ln))
    return {'fills': fills, 'lines': lines, 'edges': edges, 'units': TWIPS}


def _round(x, y, w, h, corners):
    """The way round a box, clockwise on the page, as segments: `corners` its corners' radii from the top left on."""
    out = []
    most = min(w, h) / 2
    places = ((x, y, 1, 1), (x + w, y, -1, 1), (x + w, y + h, -1, -1), (x, y + h, 1, -1))
    for i, (cx, cy, sx, sy) in enumerate(places):
        r = max(-most, min(most, corners[i]))
        # In along the side before, out along the one after. (Under 0 the corner is cut inwards.)
        a, b = (cx, cy + sy * abs(r)), (cx + sx * abs(r), cy)
        if i % 2:
            a, b = b, a
        if r:
            middle = (cx + sx * abs(r), cy + sy * abs(r)) if r > 0 else (cx, cy)
            out += _arc(middle, a, b)
        else:
            out.append((a, None, a))
    ends = [out[-1][2]] + [s[2] for s in out[:-1]]
    joined = []
    for before, s in zip(ends, out):
        if math.dist(before, s[0]) > 1e-9:
            joined.append((before, None, s[0]))
        if s[0] != s[2]:
            joined.append(s)
    return joined


def _arc(middle, a, b):
    """A quarter of a circle about `middle` from `a` to `b`, the shorter way, as two quadratics."""
    r = math.dist(middle, a)
    start = math.atan2(a[1] - middle[1], a[0] - middle[0])
    turn = math.remainder(math.atan2(b[1] - middle[1], b[0] - middle[0]) - start, math.tau)
    return _turned(middle, r, r, start, turn, 2, a, b)


def _turned(middle, rx, ry, start, turn, count, first=None, last=None):
    """An ellipse's edge from the angle `start` on by `turn`, as `count` quadratics."""
    def at(angle, more=1.0):
        return middle[0] + rx * more * math.cos(angle), middle[1] + ry * more * math.sin(angle)

    out, step = [], turn / count
    for i in range(count):
        a, b = at(start + step * i), at(start + step * (i + 1))
        out.append((first if first and not i else a, at(start + step * (i + 0.5), 1 / math.cos(step / 2)),
                    last if last and i + 1 == count else b))
    return out


def _primitive(el, notes):
    """A rectangle or oval primitive as the binary reader's shape data: its outline worked out from its numbers."""
    def number(name, other=0.0):
        return float(el.get(name) or other)

    x, y, w, h = (number(k) for k in ('x', 'y', 'objectWidth', 'objectHeight'))
    loops = []
    if _local(el.tag) == 'DOMRectangleObject':
        first = number('topLeftRadius')
        lock = el.get('lockFlag') == 'true'
        loops.append(_round(x, y, w, h, [first] + [first if lock else number(k) for k in (
            'topRightRadius', 'bottomRightRadius', 'bottomLeftRadius')]))
    else:
        middle, start, end = (x + w / 2, y + h / 2), number('startAngle') % 360, number('endAngle') % 360
        turn = (end - start) % 360 or 360.0
        inner = max(0.0, min(99.0, number('innerRadius'))) / 100
        count = max(1, math.ceil(turn / 45))
        rim = _turned(middle, w / 2, h / 2, math.radians(start), math.radians(turn), count)
        hole = _turned(middle, w / 2 * inner, h / 2 * inner, math.radians(end), -math.radians(turn), count) if inner else []
        if turn == 360:
            loops += [loop for loop in (rim, hole) if loop]
        elif el.get('closePath') == 'false':
            loops.append(rim)
        else:
            inside = hole or [(middle, None, middle)]
            loops.append(rim + [(rim[-1][2], None, inside[0][0])] + hole + [(inside[-1][2], None, rim[0][0])])
    fill, stroke = _kid(el, 'fill'), _kid(el, 'stroke')
    fills = [_fill(fill, notes)] if fill is not None and len(fill) else []
    lines = [_line(stroke[0], notes)] if stroke is not None and len(stroke) else []
    edges = []
    for loop in loops:
        shut = math.dist(loop[0][0], loop[-1][2]) < 1e-6
        edges += [(tuple(v * TWIPS for v in a), c and tuple(v * TWIPS for v in c), tuple(v * TWIPS for v in b),
                   0, 1 if fills and shut else 0, 1 if lines else 0) for a, c, b in loop]
    return {'fills': fills, 'lines': lines, 'edges': edges, 'units': TWIPS}


# Blend modes, numbered as the binary format's.
_BLENDS = {name: n for n, name in enumerate(('normal', 'normal', 'layer', 'multiply', 'screen', 'lighten', 'darken',
                                             'difference', 'add', 'subtract', 'invert', 'alpha', 'erase', 'overlay',
                                             'hardlight'))}
_EMPTY = {'fills': [], 'lines': [], 'edges': [], 'units': TWIPS}
_IDENTITY = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
_LOOPS = {'loop': 0, 'play once': 1, 'single frame': 2}


class XflConverter(io_fla.Converter):
    """io_fla's converter on an XFL document: its symbols and media come from XML and bin/ instead of
    the binary file's streams."""

    def __init__(self, path):
        self.files = Files(path)
        doc_xml = self.files.read('DOMDocument.xml')
        if doc_xml is None:
            raise io_fla.Fail('no DOMDocument.xml (not an XFL document)')
        self.doc = ET.fromstring(doc_xml)
        stem = os.path.splitext(os.path.basename(path))[0]
        if path.lower().endswith('.xfl'):
            stem = os.path.basename(os.path.dirname(os.path.abspath(path))) or stem
        self.name = stem
        self.notes = []
        self.next_id = 1
        self.symbols, self.drawn, self.texts = {}, {}, []
        self.media = {}
        self.packed = {}
        d = self.doc
        bg = _color(d.get('backgroundColor', '#FFFFFF'))
        self.info = {'width': round(float(d.get('width', 550))), 'height': round(float(d.get('height', 400))),
                     'fps': float(d.get('frameRate', 24)),
                     'background': (bg & 0xFF, bg >> 8 & 0xFF, bg >> 16 & 0xFF, 255), 'names': {}}
        self.k = 2.0 / self.info['height']
        # The library: each symbol a number (as the binary file's "Symbol N"), bitmaps by name.
        self.symbol_numbers, self.symbol_files = {}, {}
        symbols_el = _kid(d, 'symbols')
        for inc in (_kids(symbols_el, 'Include') if symbols_el is not None else []):
            href = inc.get('href', '')
            number = len(self.symbol_files) + 1
            self.symbol_files[number] = href
            name = href[:-4] if href.lower().endswith('.xml') else href
            self.symbol_numbers[name] = number
            self.info['names']['Symbol %d' % number] = name
        self.bitmaps, self.sound_items = {}, {}
        media_el = _kid(d, 'media')
        for item in (media_el if media_el is not None else []):
            if _local(item.tag) == 'DOMBitmapItem':
                self.bitmaps[item.get('name', '')] = item.get('bitmapDataHRef') or item.get('href', '')
            elif _local(item.tag) == 'DOMSoundItem':
                self.sound_items[item.get('name', '')] = item
        self.sounds, self.sound_packs = {}, {}
        self.media_numbers = {}
        # Streams the base class reads by name: the bitmaps, as "Media N".
        self.cf = self

    # --- What io_fla.Converter reads from the binary file -------------------------------------------

    @property
    def streams(self):
        return {'Media %d' % n: None for n in self.media_numbers.values()}

    def read(self, stream):
        for href, n in self.media_numbers.items():
            if stream == 'Media %d' % n:
                # The copy it was saved with, or the picture as it was imported.
                return self.files.read('bin/' + href) or self.files.read('LIBRARY/' + href) or b''
        return b''

    def symbol(self, number):
        if number not in self.symbols:
            page = None
            href = self.symbol_files.get(number)
            raw = self.files.read('LIBRARY/' + href) if href else None
            if raw is not None:
                try:
                    item = ET.fromstring(raw)
                    timeline = _kid(item, 'timeline')
                    tl = _kid(timeline, 'DOMTimeline') if timeline is not None else None
                    if tl is not None:
                        page = self.xml_page(tl)
                except Exception as e:
                    self.notes.append('unreadable symbol: %s (%s)' % (href, e))
            self.symbols[number] = page
        return self.symbols[number]

    # --- XML into the binary reader's objects -----------------------------------------------------

    def xml_page(self, timeline):
        """A DOMTimeline as a CPicPage: its layers stored bottom first, as the binary format keeps them."""
        page = Obj('CPicPage')
        layers_el = _kid(timeline, 'layers')
        xml_layers = _kids(layers_el, 'DOMLayer') if layers_el is not None else []
        made = []
        for el in xml_layers:
            layer = Obj('CPicLayer')
            layer.name = el.get('name', 'Layer')
            layer.mode = {'folder': 3, 'mask': 4, 'guide': 1}.get(el.get('layerType', 'normal'), 0)
            layer.hidden = 1 if el.get('visible') == 'false' else 0
            layer.locked = 1 if el.get('locked') == 'true' else 0
            layer.current = 1 if el.get('current') == 'true' else 0
            layer.parent = None
            frames_el = _kid(el, 'frames')
            at = 0
            for f in (_kids(frames_el, 'DOMFrame') if frames_el is not None else []):
                index = int(f.get('index', at))
                if index > at:
                    layer.children.append(self.xml_frame(None, index - at))
                    at = index
                frame = self.xml_frame(f, int(f.get('duration', 1)))
                layer.children.append(frame)
                at += frame.duration
            self.xml_morphs(layer.children)
            made.append((el, layer))
        for el, layer in made:
            parent = el.get('parentLayerIndex')
            if parent is not None and 0 <= int(parent) < len(made):
                layer.parent = made[int(parent)][1]
        page.children = [layer for _, layer in reversed(made)]
        return page

    @staticmethod
    def xml_morphs(frames):
        """The shape tweens among a layer's keyframes, each with the fills and lines of its shape and the next one's."""
        shapes = [[o for o in f.children if o.kind == 'CPicShape' and o.data['edges']] for f in frames]
        for i, f in enumerate(frames[:-1]):
            if f.morph is not None and shapes[i] and shapes[i + 1]:
                f.morph = _morph(f.morph, shapes[i][0].data, shapes[i + 1][0].data)
            else:
                f.morph = None
            if f.morph:
                # The drawing it takes the place of is the keyframe's own.
                own = shapes[i][0]
                f.data, f.matrix = own.data, own.matrix
                f.children = [o for o in f.children if o is not own]
        for f in frames[-1:]:
            f.morph = None

    def xml_frame(self, el, duration):
        frame = Obj('CPicFrame')
        frame.duration = max(1, duration)
        frame.data = _EMPTY
        frame.matrix = _IDENTITY
        frame.tween, frame.ease, frame.label, frame.custom_ease = 0, 0, '', {}
        frame.spin, frame.turns = 0, 0
        frame.sound, frame.morph, frame.motion = None, None, None
        if el is None:
            return frame
        kind = el.get('tweenType', '')
        frame.tween = {'motion': 1, 'shape': 2}.get(kind, 0)
        holder = _kid(el, 'motionObjectXML')
        if kind == 'motion object' and holder is not None and len(holder):
            frame.tween, frame.motion = 3, ET.tostring(holder[0], encoding='unicode')
        elif kind == 'motion object':
            self.notes.append('motion tween (Animate style) shown at its keyframes')
        elif kind == 'shape':
            frame.morph = _kid(el, 'MorphShape')
        frame.ease = float(el.get('acceleration', 0))
        if frame.tween == 1:
            frame.spin = {'clockwise': 1, 'counter-clockwise': -1}.get(el.get('motionTweenRotate'), 0)
            frame.turns = max(0, int(float(el.get('motionTweenRotateTimes', 0))))
            self.read_eases(el, frame)
        frame.label = el.get('name', '')
        script = _kid(_kid(el, 'Actionscript'), 'script') if _kid(el, 'Actionscript') is not None else None
        frame.script = script.text or '' if script is not None else ''
        if el.get('soundName'):
            envelope = _kid(el, 'SoundEnvelope')
            levels = [tuple(int(float(p.get(k, 0))) for k in ('mark44', 'level0', 'level1'))
                      for p in (_kids(envelope, 'SoundEnvelopePoint') if envelope is not None else [])]
            loops = 0 if el.get('soundLoopMode') == 'loop' else max(1, int(float(el.get('soundLoop', 1))))
            frame.sound = io_fla.Sound(el.get('soundName'), el.get('soundSync', 'event'), loops,
                                       int(float(el.get('inPoint44', 0))), int(float(el.get('outPoint44', 0))), levels)
        elements = _kid(el, 'elements')
        frame.children = self.xml_elements(elements) if elements is not None else []
        return frame

    def read_eases(self, el, frame):
        """A frame's eases kept beside its acceleration, by the property each is for ("all" of them, unless each has its
        own): a strength, or a custom curve, its points one after another with each one's handles beside it."""
        tweens = _kid(el, 'tweens')
        each = el.get('useSingleEaseCurve') == 'false'
        for ease in tweens if tweens is not None else []:
            target = ease.get('target', 'all')
            if each and target == 'all':
                continue
            if _local(ease.tag) == 'Ease' and ease.get('intensity') is not None:
                frame.custom_ease[target] = float(ease.get('intensity'))
            elif _local(ease.tag) == 'Ease' and ease.get('method', 'none') != 'none':
                self.ease_note(frame)
            elif _local(ease.tag) == 'CustomEase':
                pts = [(float(p.get('x', 0)), float(p.get('y', 0))) for p in _kids(ease, 'Point')]
                if len(pts) < 4 or len(pts) % 3 != 1:
                    self.ease_note(frame)
                    continue
                pts = pts[:1] + pts + pts[-1:]
                frame.custom_ease[target] = [pts[i] + pts[i + 1] + pts[i + 2] for i in range(0, len(pts), 3)]

    def media_number(self, href):
        return self.media_numbers.setdefault(href, len(self.media_numbers) + 1)

    def sound(self, name):
        item = self.sound_items.get(name)
        data = b''
        if item is not None:
            href = item.get('soundDataHRef')
            data = href and self.files.read('bin/' + href) or self.files.read('LIBRARY/' + item.get('href', '')) or b''
        if not data:
            self.notes.append('missing sound')
            return None
        # "44kHz 16bit Stereo", and as many samples as it says there are.
        said = re.match(r'(\d+)\s*kHz\s+(\d+)\s*bit\s+(Stereo|Mono)', item.get('format', ''), re.I)
        if said:
            rate = {5: 5512, 11: 11025, 22: 22050, 44: 44100}.get(int(said[1]), int(said[1]) * 1000)
            bits, channels = int(said[2]), 2 if said[3].lower() == 'stereo' else 1
            if bits in (8, 16) and int(item.get('sampleCount', 0)) * bits // 8 * channels == len(data):
                return name, data, (rate, bits, channels)
        if data[:4] == b'RIFF' and data[8:16] == b'WAVEfmt ':
            size, kind, channels, rate, _, _, bits = struct.unpack_from('<IHHIIHH', data, 16)
            at = data.find(b'data', 20 + size)
            if kind == 1 and bits in (8, 16) and at > 0:
                return name, data[at + 8:at + 8 + struct.unpack_from('<I', data, at + 4)[0]], (rate, bits, channels)
        if io_fla._mp3_seconds(data):
            return name, data, None
        self.notes.append('unknown sound format')
        return None

    def xml_elements(self, holder):
        out = []
        for el in holder:
            kind = _local(el.tag)
            if kind == 'DOMShape':
                o = Obj('CPicShape')
                o.matrix = _matrix(el)
                o.data = _shape(el, self.notes)
                for f in o.data['fills']:
                    if f.get('path') in self.bitmaps:
                        f['media'] = self.media_number(self.bitmaps[f['path']])
                out.append(o)
            elif kind == 'DOMGroup':
                o = Obj('CPicShape')
                o.matrix = _matrix(el)
                o.data = _EMPTY
                members = _kid(el, 'members')
                o.children = self.xml_elements(members) if members is not None else []
                out.append(o)
            elif kind == 'DOMSymbolInstance':
                out.append(self.instance_of(el))
            elif kind == 'DOMBitmapInstance':
                href = self.bitmaps.get(el.get('libraryItemName', ''))
                if not href:
                    self.notes.append('missing bitmap')
                    continue
                o = Obj('CPicBitmap')
                o.matrix = _matrix(el)
                o.media = self.media_number(href)
                out.append(o)
            elif kind in ('DOMStaticText', 'DOMDynamicText', 'DOMInputText'):
                out.append(self.text_of(el, kind))
            elif kind in ('DOMRectangleObject', 'DOMOvalObject'):
                o = Obj('CPicShape')
                o.matrix = _matrix(el)
                o.data = _primitive(el, self.notes)
                for f in o.data['fills']:
                    if f.get('path') in self.bitmaps:
                        f['media'] = self.media_number(self.bitmaps[f['path']])
                out.append(o)
        return out

    def text_of(self, el, kind):
        """A text field: its runs (text, face, size in pixels, colour (r, g, b, a), bold, italic), alignment,
        letter and line spacing (pixels) and box: `left` and `width` across from its origin, wrapping when
        it is a fixed-width box (Static text that doesn't auto-expand, or multiline Dynamic and Input)."""
        o = Obj('CPicText')
        o.matrix = _matrix(el)
        o.runs = []
        o.align, o.letter_spacing, o.line_spacing = 'left', 0.0, 0.0
        holder = _kid(el, 'textRuns')
        for run in _kids(holder, 'DOMTextRun') if holder is not None else []:
            chars = _kid(run, 'characters')
            text = (chars.text or '') if chars is not None else ''
            text = text.replace('\r\n', '\n').replace('\r', '\n')
            attrs_holder = _kid(run, 'textAttrs')
            a = _kid(attrs_holder, 'DOMTextAttrs') if attrs_holder is not None else None
            a = a.attrib if a is not None else {}
            if not o.runs:
                o.align = a.get('alignment', 'left')
                o.letter_spacing = float(a.get('letterSpacing', 0))
                o.line_spacing = float(a.get('lineSpacing', 0))
            u = _color(a.get('fillColor', '#000000'), a.get('alpha', 1))
            o.runs.append({'text': text, 'face': a.get('face', 'Arial'), 'size': float(a.get('size', 12)),
                           'color': [(u >> s & 0xFF) / 255.0 for s in (0, 8, 16, 24)],
                           'bold': a.get('bold') == 'true', 'italic': a.get('italic') == 'true'})
        o.left = float(el.get('left', 0))
        o.width = float(el.get('width', 0))
        if kind == 'DOMStaticText':
            o.wraps = el.get('autoExpand') != 'true' and o.width > 0
        else:
            o.wraps = el.get('lineType', 'single line') == 'multiline' and o.width > 0
        return o

    def instance_of(self, el):
        o = Obj('CPicSymbol')
        o.matrix = _matrix(el)
        # The transformation point (the symbol's pivot), in its own pixels.
        holder = _kid(el, 'transformationPoint')
        point = _kid(holder, 'Point') if holder is not None else None
        o.pivot = (float(point.get('x', 0)), float(point.get('y', 0))) if point is not None else (0.0, 0.0)
        o.name = el.get('name', '')
        o.symbol = self.symbol_numbers.get(el.get('libraryItemName', ''), 0)
        if el.get('symbolType', 'graphic') == 'graphic':
            o.first = int(el.get('firstFrame', 0))
            o.loop = _LOOPS.get(el.get('loop', 'loop'), 0)
        else:
            # A movie clip plays on its own, a button shows its first frame.
            o.first, o.loop, o.clip = 0, 2, el.get('symbolType') == 'movie clip'
        # Colour: alpha, red, green, blue as (multiplier x 256, offset), from the multipliers and offsets, or
        # a tint or brightness.
        color = [(256, 0)] * 4
        o.effect = 0
        holder = _kid(el, 'color')
        c = _kid(holder, 'Color') if holder is not None else None
        if c is not None:
            o.effect = 1
            mul = {k: float(c.get(k + 'Multiplier', 1)) for k in ('alpha', 'red', 'green', 'blue')}
            add = {k: float(c.get(k + 'Offset', 0)) for k in ('alpha', 'red', 'green', 'blue')}
            if c.get('tintMultiplier') is not None:
                t = float(c.get('tintMultiplier', 0))
                tint = _color(c.get('tintColor', '#000000'))
                for k, shift in (('red', 0), ('green', 8), ('blue', 16)):
                    mul[k], add[k] = 1 - t, (tint >> shift & 0xFF) * t
            if c.get('brightness') is not None:
                b = float(c.get('brightness', 0))
                for k in ('red', 'green', 'blue'):
                    mul[k], add[k] = (1 - b, 255 * b) if b > 0 else (1 + b, 0)
            color = [(round(mul[k] * 256), round(add[k])) for k in ('alpha', 'red', 'green', 'blue')]
        o.color = color
        o.blend = _BLENDS.get(el.get('blendMode', ''), 0)
        filters = _kid(el, 'filters')
        if filters is not None and len(filters):
            self.notes.append('filters')
        return o

    def convert(self):
        timelines = _kid(self.doc, 'timelines')
        scenes = _kids(timelines, 'DOMTimeline') if timelines is not None else []
        if not scenes:
            raise io_fla.Fail('no scene in the file')
        return self.scenes([self.xml_page(s) for s in scenes], [s.get('name') for s in scenes])
