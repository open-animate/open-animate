"""Opening binary .fla files: the older .fla format, versions 5 to CS6 (not the zipped XFL of CS5 on).

A .fla is a compound file (Microsoft's OLE2): a Contents stream with the document's settings and library,
a Page stream per scene, a Symbol stream per library item and Media streams with bitmaps. Pages and symbols
are MFC archives of CPic* objects: a page holds layers, a layer its keyframes, a keyframe its drawing and
the objects on it (drawing groups, symbol instances, bitmaps, text).

The format notes are fla-decoder's (github.com/eddiemoore/fla-decoder, MIT licence), reverse-engineered
from version 8 files, and fla-viewer's (github.com/lifeart/fla-viewer, ISC licence: layers stored bottom first, edge
units, the layer record's current/locked/hidden), with what CS3/CS4 files add worked out here: object
back-references, gradient extras, motion tween ease curves, shape tween records, mask layers and the graphic
symbol instance's fields (First Frame, loop, colour transform). Movie clips, buttons, text, picture fills, filters and
colour effects are read by the layouts jpexs-fla-convert's writer documents (github.com/jindrapetrik/flacomdoc).

convert(fla, oanim) writes an .oanim document: each .fla layer a layer (folders groups, guides guides,
masks Open Animate masks), drawings as vector layers whose fills are rebuilt from the .fla's edges, symbol
instances as groups with the instance's transform, bitmaps as Media layers packed into the file. An instance
that goes on over several keyframes is one layer, its places and motion tweens transform and opacity keys, eased and
turned as they are; other keyframes switch by visibility. A symbol that swaps drawings (mouths, hands) is a switch
layer holding them all, picked by keys as its instances' First Frame and looping have it; one whose frames move is a
group with keys of its own, as often as it loops. Scenes come one after another. What has no
equivalent is listed in the returned report (filters, for instance). Gradient and picture fills are a gradient layer or
Media layers masked by the area they fill; an instance's tint or brightness goes into the colours inside it.
"""

import bisect
import collections
import gc
import hashlib
import json
import math
import os
import re
import struct
import time
import zipfile
import zlib
from xml.etree import ElementTree

# --- The compound file ([MS-CFB]) -----------------------------------------------------------------

_FREE, _END = 0xFFFFFFFF, 0xFFFFFFFE


class CompoundFile:
    def __init__(self, path):
        with open(path, 'rb') as f:
            self.data = d = f.read()
        if d[:8] != bytes.fromhex('D0CF11E0A1B11AE1'):
            raise ValueError('not a binary .fla (a compound file); a CS5+ XFL .fla is a zip')
        self.ssize = 1 << struct.unpack_from('<H', d, 0x1E)[0]
        self.msize = 1 << struct.unpack_from('<H', d, 0x20)[0]
        n_fat = struct.unpack_from('<I', d, 0x2C)[0]
        dir_start = struct.unpack_from('<I', d, 0x30)[0]
        self.mini_cutoff = struct.unpack_from('<I', d, 0x38)[0]
        minifat_start = struct.unpack_from('<I', d, 0x3C)[0]
        n_minifat = struct.unpack_from('<I', d, 0x40)[0]
        difat_sector = struct.unpack_from('<I', d, 0x44)[0]
        n_difat = struct.unpack_from('<I', d, 0x48)[0]
        difat = list(struct.unpack_from('<109I', d, 0x4C))
        per = self.ssize // 4
        for _ in range(n_difat):
            vals = struct.unpack_from('<%dI' % per, d, self._off(difat_sector))
            difat.extend(vals[:-1])
            difat_sector = vals[-1]
        self.fat = []
        for s in [x for x in difat if x not in (_FREE, _END)][:n_fat]:
            self.fat.extend(struct.unpack_from('<%dI' % per, d, self._off(s)))
        mf = self._chain(minifat_start) if n_minifat else b''
        self.minifat = list(struct.unpack('<%dI' % (len(mf) // 4), mf))
        entries = self._chain(dir_start)
        self.streams = {}
        root = None
        for i in range(len(entries) // 128):
            e = entries[i * 128:(i + 1) * 128]
            nlen = struct.unpack_from('<H', e, 64)[0]
            name = e[:max(0, nlen - 2)].decode('utf-16le', 'replace')
            start, size = struct.unpack_from('<I', e, 116)[0], struct.unpack_from('<Q', e, 120)[0]
            if e[66] == 5:
                root = (start, size)
            elif e[66] == 2:
                self.streams[name] = (start, size)
        self.ministream = self._chain(root[0])[:root[1]] if root and root[0] != _END else b''

    def _off(self, sector):
        return (sector + 1) * self.ssize

    def _chain(self, start):
        out = bytearray()
        s, guard = start, 0
        while s not in (_END, _FREE) and s < len(self.fat) and guard <= len(self.fat):
            off = self._off(s)
            out += self.data[off:off + self.ssize]
            s = self.fat[s]
            guard += 1
        return bytes(out)

    def read(self, name):
        start, size = self.streams[name]
        if size < self.mini_cutoff:
            out = bytearray()
            s = start
            while s not in (_END, _FREE) and len(out) < size and s < len(self.minifat):
                out += self.ministream[s * self.msize:(s + 1) * self.msize]
                s = self.minifat[s]
            return bytes(out[:size])
        return self._chain(start)[:size]


# --- The MFC archive -------------------------------------------------------------------------------

class Fail(Exception):
    pass


INT_MIN = -2 ** 31


class Archive:
    """CArchive's tagged objects: 0 null, FFFF a new class (schema, name), 8000|i a new object of class
    entry i, a plain i (or 7FFF + u32) an object read already. Classes and objects share one table."""

    def __init__(self, data):
        self.b, self.p = data, 0
        self.table = []

    def need(self, n):
        if n < 0 or self.p + n > len(self.b):
            raise Fail('stream ends at %x' % self.p)

    def u8(self):
        self.need(1)
        v = self.b[self.p]
        self.p += 1
        return v

    def u16(self):
        self.need(2)
        v = struct.unpack_from('<H', self.b, self.p)[0]
        self.p += 2
        return v

    def s16(self):
        self.need(2)
        v = struct.unpack_from('<h', self.b, self.p)[0]
        self.p += 2
        return v

    def u32(self):
        self.need(4)
        v = struct.unpack_from('<I', self.b, self.p)[0]
        self.p += 4
        return v

    def s32(self):
        self.need(4)
        v = struct.unpack_from('<i', self.b, self.p)[0]
        self.p += 4
        return v

    def f32(self):
        return struct.unpack('<f', self.raw(4))[0]

    def count(self, size=1):
        """A u32 count of things of at least `size` bytes each: more than the stream still holds is a misread."""
        n = self.u32()
        if n * size > len(self.b) - self.p:
            raise Fail('%d things at %x' % (n, self.p))
        return n

    def raw(self, n):
        self.need(n)
        v = self.b[self.p:self.p + n]
        self.p += n
        return v

    def matrix(self):
        """a b c d in 16.16, tx ty in twips: as (a, b, c, d, tx, ty) in pixels."""
        a, b, c, d, tx, ty = struct.unpack('<iiiiii', self.raw(24))
        return (a / 65536, b / 65536, c / 65536, d / 65536, tx / 20, ty / 20)

    def cstring(self):
        n = self.u8()
        if n < 0xFF:
            return self.raw(n).decode('cp1252', 'replace')
        w = self.u16()
        if w == 0xFFFE:
            n = self.u8()
            if n == 0xFF:
                n = self.u16()
            return self.raw(n * 2).decode('utf-16le', 'replace')
        if w == 0xFFFF:
            return self.raw(self.u32()).decode('cp1252', 'replace')
        return self.raw(w).decode('cp1252', 'replace')

    def tag(self):
        """('new', class name, table index) | ('ref', object) | None."""
        at = self.p
        t = self.u16()
        if t == 0:
            return None
        if t == 0xFFFF:
            self.u16()
            name = self.raw(self.u16()).decode('ascii', 'replace')
            self.table.append(('class', name))
            self.table.append(None)
            return ('new', name, len(self.table) - 1)
        if t == 0x7FFF:
            v = self.u32()
            if not v & 0x80000000:
                return self._ref(v, at)
            idx = v & 0x7FFFFFFF
        elif t & 0x8000:
            idx = t & 0x7FFF
        else:
            return self._ref(t, at)
        if not 0 < idx <= len(self.table) or not isinstance(self.table[idx - 1], tuple):
            raise Fail('bad class reference %x at %x' % (idx, at))
        self.table.append(None)
        return ('new', self.table[idx - 1][1], len(self.table) - 1)

    def _ref(self, idx, at):
        if not 0 < idx <= len(self.table):
            raise Fail('bad object reference %x at %x' % (idx, at))
        return ('ref', self.table[idx - 1])


# --- The .fla's objects -----------------------------------------------------------------------------

# A keyframe's sound: which one, how it plays (event, start, stop, stream), how many times (0: over and over), the part of
# it played (in 44.1 kHz samples, `last` 0 or far off for its end) and its volume along it.
Sound = collections.namedtuple('Sound', 'media sync loops first last levels')
_SYNCS = ('event', 'start', 'stop', 'stream')


class Obj:
    def __init__(self, kind):
        self.kind = kind
        self.children = []


def _read_object(ar, tag, notes):
    _, name, slot = tag
    reader = _READERS.get(name)
    if not reader:
        raise Fail('%s is not known (at %x)' % (name, ar.p))
    o = Obj(name)
    ar.table[slot] = o
    reader(ar, o, notes)
    return o


def _base(ar, o, notes):
    """CPicObj: schema, flags, the child objects, then (by schema) its transformation point (the pivot,
    in twips, where it is in its parent; both INT_MIN when unset) and two flags."""
    schema = ar.u8()
    ar.u8()
    while True:
        t = ar.tag()
        if t is None:
            break
        if t[0] == 'ref':
            continue
        o.children.append(_read_object(ar, t, notes))
    if schema > 0:
        x, y = ar.s32(), ar.s32()
        if x != -0x80000000 and y != -0x80000000:
            o.point = (x / 20, y / 20)
    if schema > 2:
        ar.u8()
    if schema > 3:
        ar.u8()


def _fill(ar, caps):
    """A fill: its colour and kind, then a gradient's matrix and stops, or a bitmap's matrix and media number."""
    color = ar.u32()
    sub = ar.u8()
    ar.u8()
    f = {'color': color, 'kind': 'solid'}
    if sub & 0x10:
        f['kind'] = 'gradient'
        f['radial'] = bool(sub & 2)
        f['matrix'] = ar.matrix()
        f['focal'] = f['flags'] = 0
        n = ar.u8()
        if caps:
            # The focal point (of 255), then flags: 1 linear RGB, 4 reflected, 8 repeated.
            f['focal'], f['flags'] = ar.s32(), ar.u32()
        f['stops'] = [(ar.u8(), ar.u32()) for _ in range(n)]
    elif sub & 0x20:
        f['kind'] = 'bitmap'
        ar.raw(24 + 4 + 8)
    elif sub & 0x40:
        f['kind'] = 'bitmap'
        f['matrix'] = ar.matrix()
        f['clipped'] = bool(sub & 1)
        f['media'] = ar.u16()
    return f


def _delta(ar, kind):
    if kind == 0:
        return (0, 0)
    if kind == 1:
        return (ar.s16(), ar.s16())
    if kind == 2:
        return (ar.s32(), ar.s32())
    return (ar.s16() << 7, ar.s16() << 7)


def _shape_data(ar, mode):
    """The geometry: fill and line styles, then edges, each a quadratic Bezier (or straight) with the fill
    on its left and right and its line style (1-based; 0 none). Coordinates in 1/2560 px."""
    caps = mode >= 1
    schema = ar.u8()
    ar.u32()
    fills = []
    for _ in range(ar.u16()):
        if schema < 3:
            fills.append({'color': ar.u32(), 'kind': 'solid'})
            ar.u16()
        else:
            fills.append(_fill(ar, caps))
    lines = []
    for _ in range(ar.u16()):
        color = ar.u32()
        width = ar.u16()
        # Dashes: the dash's length and the gap's; other kinds are in the second word's low bits, 0 solid.
        dash, kind = ar.u16(), ar.u16()
        line = {'color': color, 'width': width, 'plain': not dash and not kind & 7}
        if caps:
            # Pixel hinting, scaling, cap (0 none, 1 round, 2 square), join (0 miter, 1 round, 2 bevel), miter limit.
            ar.raw(2)
            line['cap'], line['join'] = ar.u8(), ar.u8()
            ar.u16()
            line['paint'] = _fill(ar, caps)
        lines.append(line)
    edges = []
    if schema >= 2:
        x = y = 0
        f0 = f1 = ln = 0
        while True:
            flags = ar.u8()
            if flags == 0:
                break
            # A style change: the line style, then the fills either side.
            if flags & 0x40:
                if flags & 0x80:
                    ln, f0, f1 = ar.u8(), ar.u8(), ar.u8()
                else:
                    ln, f0, f1 = ar.u16() & 0x7FFF, ar.u16() & 0x7FFF, ar.u16() & 0x7FFF
            d1 = _delta(ar, flags & 3)
            d2 = _delta(ar, (flags >> 2) & 3)
            d3 = _delta(ar, (flags >> 4) & 3)
            if mode >= 2 and not flags & 0x0C:
                ar.u8()
            fx, fy = x + d1[0], y + d1[1]
            to = (fx + d3[0], fy + d3[1])
            ctrl = None if (flags >> 2) & 3 == 0 else (fx + d2[0], fy + d2[1])
            edges.append(((fx, fy), ctrl, to, f0, f1, ln))
            x, y = to
    if schema > 4:
        # The curves as they were drawn (cubic), four points each.
        for _ in range(ar.count(32)):
            ar.raw(32)
            if mode >= 3:
                ar.raw(10 * ar.u8())
            if mode >= 4:
                more = ar.u8()
                ar.raw(8 * (more & 1) + 8 * (more >> 1 & 1))
    # Edge units: 1/5120 px for shapes of schema 3 on (fla-viewer's finding), 1/2560 before.
    return {'fills': fills, 'lines': lines, 'edges': edges, 'units': 5120.0 if caps else 2560.0}


def _shape(ar, o, notes):
    _base(ar, o, notes)
    schema = ar.u8()
    o.matrix = ar.matrix()
    o.data = _shape_data(ar, max(schema - 2, 0))


def _frame(ar, o, notes):
    """A keyframe: its drawing (CPicFrame is a CPicShape), then its duration, tween and the rest."""
    _shape(ar, o, notes)
    fs = ar.u8()
    o.duration = max(1, ar.u16())
    o.flags = ar.u16() if fs > 2 else ar.u8()
    o.tween = o.flags & 0xFF  # 0 none, 1 motion, 2 shape
    o.morph = None
    o.ease = ar.s16() if fs > 1 else 0
    o.label = ''
    o.custom_ease = {}
    # The way round its tween turns (+1 clockwise, -1 the other, 0 the shorter), and how many whole turns more.
    o.spin, o.turns = 0, 0
    o.sound = None
    media = ar.u16() if fs > 4 else 0
    # Its volume along it: (place in 44.1 kHz samples, left, right).
    levels = [struct.unpack('<IHH', ar.raw(8)) for _ in range(ar.u16())] if fs > 5 else []
    loops, sync, first, last = struct.unpack('<HBII', ar.raw(11)) if fs > 6 else (1, 0, 0, 0)
    if media:
        o.sound = Sound(media, _SYNCS[sync] if sync < len(_SYNCS) else 'event', 0 if loops == 0x7FFF else max(1, loops),
                        first, last, levels)
    if fs > 7:
        ar.u16()
    if fs > 8:
        o.label = ar.cstring()
    if fs > 18:
        def rest():
            # No turns to speak of, no shape tween, no names.
            way, turns, kind, morph, blend, hints, name = struct.unpack('<IIIHIHB', ar.raw(21))
            more = [ar.u32() for _ in range(fs - 19)]
            return (way < 4 and turns < 1000 and kind < 4 and blend < 2 and not morph and not hints and not name
                    and all(v < 16 for v in more))

        o.script = _script(ar, rest if fs < 23 else None)
    elif fs > 9:
        o.script = _commands(ar)
    elif fs > 3:
        o.script = _command(ar)
    if fs > 10:
        way, turns = ar.u32(), ar.u32()
        if way in (1, 2):
            o.spin, o.turns = 1 if way == 1 else -1, turns
    if fs > 11:
        ar.u32()
    if fs > 12:
        t = ar.tag()
        if t and t[0] == 'new':
            o.morph = _morph(ar)
    if fs > 13:
        ar.u32()
    if fs > 14:
        t = ar.tag()
        if t and t[0] == 'new':
            _hint_list(ar)
    if fs > 15:
        ar.cstring()
    if fs > 19:
        ar.u32()
    if fs > 20:
        ar.u32()
    if fs >= 22:
        ar.u32()
    if fs >= 24:
        ar.u32()
        if ar.u32():
            # Custom ease: six curves (all properties, then position, rotation, scale, colour, filters),
            # each a point count and per point (x, y) of the handle before, the anchor, the handle after.
            for prop in ('all', 'position', 'rotation', 'scale', 'color', 'filters'):
                n = ar.u32()
                if n > 1000:
                    raise Fail('ease curve of %d points at %x' % (n, ar.p))
                points = [struct.unpack('<6d', ar.raw(48)) for _ in range(n)]
                if n > 1 and 'all' not in o.custom_ease:
                    o.custom_ease[prop] = points
    o.motion = None
    if fs >= 27 and o.tween == 3:
        o.motion = ar.cstring()
        ar.u32()
        if fs >= 28:
            ar.cstring()
    if fs >= 29 and o.tween == 4:
        # An armature's pose on each frame: a matrix for each thing on it.
        o.poses = []
        for _ in range(ar.count(4)):
            o.poses.append(ar.matrix())


def _morph(ar):
    """CPicMorphShape (a shape tween): schema, two matrices, 8 bytes, its segments, then its fills and lines.
    A segment is a run of curves, each as it starts and as it ends: which line and which fill it has at either
    end, where it starts, and per curve its control and its end (in twips), and whether it is straight."""
    ar.u8()
    ar.raw(48 + 8)
    segments = []
    for _ in range(ar.u16()):
        t = ar.tag()
        if not t or t[1] != 'CMorphSegment':
            raise Fail('shape tween segment expected at %x' % ar.p)
        line, line2, fill, fill2, *at = struct.unpack('<8i', ar.raw(32))
        curves = []
        for _ in range(ar.u16()):
            t = ar.tag()
            if not t or t[1] != 'CMorphCurve':
                raise Fail('shape tween curve expected at %x' % ar.p)
            curves.append(struct.unpack('<9i', ar.raw(36)))
        segments.append({'lines': (line, line2), 'fills': (fill, fill2), 'start': (tuple(at[:2]), tuple(at[2:])),
                         'curves': [((c[0:2], c[2:4]), (c[4:6], c[6:8]), bool(c[8])) for c in curves]})
    ar.u16()
    fills = [_fill(ar, False) for _ in range(ar.u16())]
    lines = []
    for _ in range(ar.u16()):
        color, width = ar.u32(), ar.u16()
        ar.raw(4)
        lines.append({'color': color, 'width': width})
    return {'segments': segments, 'fills': fills, 'lines': lines}


def _hint_list(ar):
    """A CObList of shape hints (two points and a u32 each)."""
    n = ar.u16()
    if n == 0xFFFF:
        n = ar.u32()
    for _ in range(n):
        t = ar.tag()
        if not t or t[1] != 'CMorphHintItem':
            raise Fail('shape hint expected at %x' % ar.p)
        ar.raw(20)


def _layer(ar, o, notes):
    _base(ar, o, notes)
    ls = ar.u8()
    o.name = ar.cstring()
    o.current, o.locked, o.hidden = 0, 0, 0
    if ls <= 3:
        ar.u8()
    else:
        o.current, o.locked, o.hidden = ar.u8(), ar.u8(), ar.u8()
    if ls >= 5:
        ar.u32()
    if ls >= 6:
        ar.raw(8)
    if ls >= 8:
        ar.u32()
    o.mode = ar.u8()  # 0 normal, 1 guide, 3 folder, 4 mask
    o.parent = None
    t = ar.tag()
    if t:
        o.parent = t[1] if t[0] == 'ref' else _read_object(ar, t, notes)
    if 7 <= ls < 9:
        # The mask it is in, which may be a layer not read yet.
        t = ar.tag()
        if t:
            o.mask = t[1] if t[0] == 'ref' else _read_object(ar, t, notes)
    if 2 <= ls < 6:
        ar.u8()
    if 3 <= ls < 9:
        ar.u8()
    if ls >= 9:
        ar.u8()
    if ls >= 10:
        ar.u8()
    # What animates it: 1 a motion tween's own layer, 2 an armature, with a value for each thing on it.
    animated = ar.u8() if ls >= 13 else {5: 1, 6: 2}.get(o.mode, 0) if ls == 12 else 0
    if animated == 2:
        ar.raw(4 * ar.count(4))


def _page(ar, o, notes):
    _base(ar, o, notes)
    ps = ar.u8()
    if ps != 4:
        ar.u16()
    if ps >= 5:
        ar.u16()
    if ps >= 7:
        ar.u32()
    if ps >= 3:
        ar.raw(8 * ar.u32())


def _command(ar):
    """A script's command as versions 1 to 4 keep it, as text: only what stops or moves the timeline is told apart."""
    schema, kind = ar.u8(), ar.u8()
    for _ in range(3):
        ar.cstring()
    ar.u16()
    if schema >= 1:
        ar.u16()
    if schema >= 2:
        ar.cstring()
    if schema >= 3:
        for _ in range(3):
            ar.cstring()
        ar.u32()
    if schema >= 4:
        ar.raw(28)
    if schema >= 5:
        ar.u32()
        for _ in range(4):
            ar.cstring()
    if schema >= 6:
        ar.cstring()
        ar.u32()
    if schema >= 7:
        ar.cstring()
        ar.cstring()
        ar.raw(48)
    if schema >= 8:
        ar.raw(8)
    if schema >= 9:
        ar.raw(ar.u32())
    return {_STOP: 'stop();'}.get(kind, '')


# The number of the command that stops the timeline.
_STOP = 2


def _commands(ar):
    return '\n'.join(filter(None, [_command(ar) for _ in range(ar.count())]))


def _follows(ar):
    """Whether an object's next sibling, or the end of the list it is in, could be here."""
    b, p = ar.b, ar.p
    t = int.from_bytes(b[p:p + 2], 'little')
    if t == 0:
        # The end: the transformation point of what holds the list, nearly always unset.
        return b[p + 2:p + 10] == b'\0\0\0\x80' * 2
    if t == 0xFFFF:
        n = int.from_bytes(b[p + 4:p + 6], 'little')
        return 4 < n < 24 and b[p + 6:p + 6 + n].isalnum() and b[p + 6:p + 7] == b'C'
    return bool(t & 0x8000) and 0 < t & 0x7FFF <= len(ar.table) and isinstance(ar.table[(t & 0x7FFF) - 1], tuple)


def _past_actions(ar, start, rest):
    """Goes past a list of actions with a kind among them that isn't known: to the first place where what comes after
    the script (`rest` reads it and says whether it makes sense) is followed by what may follow the object."""
    for at in range(start, min(len(ar.b), start + 200000)):
        ar.p = at
        try:
            if rest() and _follows(ar):
                ar.p = at
                return
        except Fail:
            pass
    raise Fail('actions at %x' % start)


def _script(ar, rest=None):
    """A keyframe's or instance's script; of one kept as a list of actions, only where it stops. `rest` reads what
    comes after it in the object."""
    schema, mode = ar.u32(), ar.u32()
    if schema >= 1:
        ar.u32()
        ar.raw(4 * ar.count(4))  # breakpoints
    if schema >= 5:
        ar.raw(4 * ar.count(4))  # folded lines
    if mode == 1:
        return ar.cstring()
    if mode == 0:
        # As a list of actions, each what the script editor's Normal mode had a row for.
        ar.u32()
        out = []
        for _ in range(ar.count(4)):
            kind = ar.u32()
            if kind == 0:  # going to a frame
                ar.raw(8)
                ar.cstring()
                ar.cstring()
                ar.u32()
            elif kind == 5:  # opening a page
                ar.u32()
                ar.cstring()
                ar.cstring()
                ar.raw(12)
            elif kind == 11:  # on (release) and the like
                ar.raw(12)
            elif kind == _STOP:
                out.append('stop();')
            elif kind not in (1, 3, 4, 12):
                if not rest:
                    raise Fail('action %d at %x' % (kind, ar.p))
                _past_actions(ar, ar.p, rest)
                break
        return '\n'.join(out) or None
    elif mode == 2:
        return None
    raise Fail('script %d/%d at %x' % (schema, mode, ar.p))


def _properties(ar):
    """A component's settings: named values. Read past."""
    schema = ar.u8()
    for _ in range(ar.count()):
        if schema == 0:
            ar.u32()
            ar.cstring()
            ar.cstring()
            continue
        ps = ar.u8()
        ar.cstring()
        vs = ar.u8()
        kind = ar.u16()
        if vs >= 8 and kind == 17:
            ar.u16()
        n = ar.count()
        ar.u32()
        named = ar.u32() if vs >= 1 else 0
        for _ in range(n):
            if named:
                ar.cstring()
            ar.cstring()
            if vs >= 6:
                ar.u16()
        if kind == 13 and vs >= 4:
            raise Fail('table of component settings at %x' % ar.p)
        if vs >= 8:
            ar.raw(ar.u32())
        if ps >= 1:
            ar.cstring()
            ar.raw(17)
        if ps >= 3:
            ar.cstring()
            ar.u32()
    if schema >= 2:
        ar.u32()


def _persistent(ar):
    """Named data that extensions keep on things. Read past."""
    ar.u32()
    for _ in range(max(ar.s32(), 0)):
        kind = ar.u8()
        ar.cstring()
        if kind == 0:
            ar.u32()
        elif kind == 3:
            ar.raw(8)
        elif kind == 5:
            ar.cstring()
        elif kind in (1, 4, 7):
            ar.raw({1: 4, 4: 8, 7: 1}[kind] * ar.u32())
        else:
            raise Fail('kept data of kind %d at %x' % (kind, ar.p))


def _accessible(ar):
    schema = ar.u32()
    if schema:
        ar.u32()
        for _ in range(3 if schema < 2 else 5):
            ar.cstring()
        ar.u32()
        ar.u32()


def _filters(ar):
    """An instance's filters: read past, how many of them returned."""
    def on():
        if ar.u8():
            ar.u32()

    def shadow():
        schema = ar.u8()
        if schema in (1, 2):
            ar.raw(4 * 6)
            if schema == 2:
                on()
                ar.u32()
        elif schema:
            on()
            ar.raw(4 * 9)
            if schema >= 4:
                ar.u32()

    def gradient():
        if ar.u8():
            shadow()
            n = ar.u32()
            ar.raw(8)
            ar.raw(8 * n)

    n = ar.count(2)
    for _ in range(n):
        kind = ar.u8()
        if kind == 0:
            shadow()
        elif kind in (1, 2, 3):
            schema = ar.u8()
            if schema >= 3:
                shadow()
                ar.raw(8 if kind == 3 else 0)
            elif kind == 1:
                ar.raw(12 if schema == 1 else 8)
                if schema == 2:
                    on()
                    ar.u32()
            elif kind == 2:
                ar.raw(16)
                if schema == 2:
                    on()
                    ar.u32()
            elif schema == 2:
                ar.raw(24)
                on()
                ar.raw(4 + 1 + 12)
        elif kind == 4:
            gradient()
        elif kind == 6:
            if ar.u8():
                on()
                ar.raw(16)
        elif kind == 7:
            if ar.u8():
                gradient()
        else:
            raise Fail('filter %d is not known (at %x)' % (kind, ar.p))
    return n


def _symbol(ar, o, notes):
    """A symbol instance: its matrix, First Frame and loop (0 loop, 1 play once, 2 single frame), colour
    transform (alpha, red, green, blue: multiplier /256 and offset), name and library symbol, then its filters
    and blend mode."""
    _base(ar, o, notes)
    schema = ar.u8()
    o.matrix = ar.matrix()
    o.first = ar.u16()
    o.loop = ar.u16() if schema >= 2 else 0
    o.color, o.effect, o.tint = [(256, 0)] * 4, 0, None
    if schema >= 7:
        ar.u8()
    if schema >= 5:
        o.color = [(ar.s16(), ar.s16()) for _ in range(4)]
    elif schema >= 3:
        o.color[1:] = [(ar.s16(), ar.s16()) for _ in range(3)]
    if schema >= 4:
        # 1 brightness, 2 tint, 3 advanced, 4 alpha; the percent and the colour a tint has.
        o.effect = ar.u16()
        o.tint = (ar.s16(), ar.u32())
    elif any(c != (256, 0) for c in o.color):
        o.effect = 3
    o.name = ar.cstring() if schema >= 6 else ''
    o.symbol = ar.u32()
    if schema in (8, 9):
        # A component's names and settings.
        ar.cstring()
        ar.cstring()
        _properties(ar)
        ar.u32()
        if schema == 9:
            ar.cstring()
    if schema >= 11 and ar.u8():
        raise Fail('timeline effects are not known (at %x)' % ar.p)
    if schema >= 12 and ar.u8():
        _persistent(ar)
    if schema >= 14:
        ar.u8()
    if schema >= 15 and ar.u8() and _filters(ar):
        notes.append('filters')
    if schema >= 16:
        o.blend = ar.u8()
    if schema >= 17:
        ar.u16()
    if schema >= 20:
        ar.raw(16 * 4 + 3 * 8)
    if schema >= 21:
        ar.raw(12)
    if schema >= 22:
        ar.raw(4 * ar.u16())
    if schema >= 23:
        ar.raw(14)
    # The pivot in the symbol's own pixels, as XFL keeps it.
    point = getattr(o, 'point', None)
    o.pivot = _apply(_inverse(o.matrix), point) if point else (0.0, 0.0)


def _sprite(ar, o, notes):
    """A movie clip instance: a symbol instance with a script, an instance name and a component's settings. It plays on
    its own, as published."""
    _symbol(ar, o, notes)
    o.first, o.loop, o.clip = 0, 2, True
    schema = ar.u8()

    def rest():
        name = ar.cstring()
        if schema >= 3:
            _properties(ar)
        if schema >= 6:
            _accessible(ar)
        if schema >= 5:
            ar.u32()
        o.name = name or o.name
        return name.isprintable()

    if schema >= 2:
        _script(ar, rest)
    rest()
    if schema >= 8:
        ar.u8()
        ar.u32()
        ar.cstring()


def _button(ar, o, notes):
    """A button instance, showing its Up frame."""
    _symbol(ar, o, notes)
    o.first, o.loop = 0, 2
    schema = ar.u8()
    if schema >= 5:
        def rest():
            menu = ar.u8()
            name = ar.cstring() if schema >= 6 else ''
            if schema >= 8:
                _accessible(ar)
            return menu < 2 and name.isprintable()

        _script(ar, rest)
    elif schema >= 3:
        _commands(ar)
    elif schema == 2:
        _command(ar)
    if schema >= 4:
        ar.u8()
    if schema in (9, 10):
        o.name = _wide(ar.raw(ar.u32())) or o.name
    elif schema >= 6:
        o.name = ar.cstring() or o.name
    if schema >= 8:
        _accessible(ar)


def _bitmap(ar, o, notes):
    _base(ar, o, notes)
    schema = ar.u8()
    o.matrix = ar.matrix()
    o.media = ar.u16()
    if schema >= 2 and ar.u8():
        _persistent(ar)


def _text_style(ar):
    """A run's style; the font's names, size (pixels), colour, bold and italic, alignment and spacings."""
    schema = ar.u8()
    if schema < 2:
        raise Fail('text style schema %d is not known (at %x)' % (schema, ar.p))
    s = {'schema': schema, 'size': ar.u16() / 20}

    def text():
        # The count is of letters from schema 10 on, two bytes each.
        if schema >= 15:
            return ar.cstring()
        n = ar.u8()
        return ar.raw(n).decode('cp1252', 'replace') if schema < 10 else _wide(ar.raw(2 * n))

    s['face'] = text()
    if schema >= 14:
        s['full'] = text()
        ar.u32()
    s['color'] = _rgba(ar.u32())
    ar.raw(2)
    s['bold'] = bool(ar.u8())
    if schema == 2:
        s['italic'] = bool(ar.u8() & 1)
    else:
        s['italic'] = bool(ar.u8())
        ar.raw(3)
    s['align'] = {1: 'right', 2: 'center', 3: 'justify'}.get(ar.u8(), 'left')
    s['line_spacing'] = ar.s16() / 20
    ar.raw(6)  # indent and margins
    s['letter_spacing'] = ar.s16() / 20
    if schema >= 5:
        text()  # a link
    if schema >= 6:
        ar.raw(3)
    if schema >= 8:
        ar.u8()
    if schema >= 7:
        text()
    if schema >= 11:
        sub = ar.u8()
        ar.u8()
        if sub == 1:
            ar.raw(12)
        if sub:
            ar.raw(8)
    if schema >= 12:
        text()
    if schema == 13:
        text()
        ar.u32()
    return s


def _text(ar, o, notes):
    """A text field: its matrix, box and flags, then runs of letters, each with its style."""
    _base(ar, o, notes)
    schema = ar.u8()
    o.matrix = ar.matrix()
    left, right, top, bottom = (ar.s32() / 20 for _ in range(4))
    o.left, o.top, o.width, o.height = left, top, right - left, bottom - top
    expands = ar.u8()
    if schema > 2:
        ar.u8()
    flags = 0
    if schema >= 4:
        flags = ar.u16() if schema == 4 else ar.u32()
        ar.u16()
        ar.cstring()
        if flags & 0x2000:
            ar.cstring()
    if schema >= 14:
        ar.u8()
    if flags & 0x4000:
        _text_style(ar)
    o.runs = []
    while True:
        n = ar.u16()
        if not n:
            break
        s = _text_style(ar)
        s['text'] = _wide(ar.raw(2 * n)) if s['schema'] >= 10 else ar.raw(n).decode('cp1252', 'replace')
        s['text'] = s['text'].replace('\r\n', '\n').replace('\r', '\n')
        o.runs.append(s)
    # A plain label, or a field that changes as it plays (which wraps only if it is a Multiline one).
    o.wraps = not expands if not flags & 1 else bool(flags & 0x10 and flags & 8)
    first = o.runs[0] if o.runs else {}
    o.align = first.get('align', 'left')
    o.letter_spacing, o.line_spacing = first.get('letter_spacing', 0.0), first.get('line_spacing', 0.0)
    if schema >= 6:
        ar.cstring()
    if schema >= 9:
        _accessible(ar)
    if schema >= 8:
        ar.u32()
    if schema >= 11:
        ar.cstring()
    if schema >= 12:
        ar.cstring()
    if schema >= 13:
        if ar.u8() and _filters(ar):
            notes.append('filters')
        ar.u16()


def _video(ar, o, notes):
    """A video on the stage: read past."""
    _base(ar, o, notes)
    schema = ar.u8()
    ar.raw(24 + 16 + 1)
    ar.cstring()
    ar.cstring()
    if schema >= 3 and ar.u32():
        ar.u16()
    notes.append('video')


def _old_video(ar, o, notes):
    _base(ar, o, notes)
    ar.u8()
    ar.raw(24 + 2)
    notes.append('video')


def _compiled(ar, o, notes):
    """A compiled clip or component: only its working parts are in the file, read past."""
    _base(ar, o, notes)
    schema = ar.u8()
    ar.raw(24)
    if ar.u32():
        ar.u16()
    if schema >= 2:
        _script(ar)
    if schema >= 3:
        ar.cstring()
    if schema >= 4:
        _properties(ar)
    if schema >= 5:
        _accessible(ar)
    if schema >= 6:
        ar.u8()
        ar.u32()
        ar.cstring()
    if schema >= 7:
        ar.u8()
    notes.append('compiled clip')


def _command_object(ar, o, notes):
    """A generator's field: read past."""
    _base(ar, o, notes)
    schema = ar.u8()
    ar.raw(24 + 16)
    ar.cstring()
    if schema >= 1:
        ar.cstring()


def _group(ar, o, notes):
    """A plain group: only what is in it."""
    _base(ar, o, notes)
    o.kind = 'CPicShape'
    o.matrix = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
    o.data = {'fills': [], 'lines': [], 'edges': [], 'units': 2560.0}


def _rectangle(ar, o, notes):
    """A rectangle primitive: a drawing, and how round its corners are."""
    _shape(ar, o, notes)
    ar.raw(2 + 16)
    o.kind = 'CPicShape'


def _oval(ar, o, notes):
    _shape(ar, o, notes)
    ar.raw(2 + 16 + 12)
    o.kind = 'CPicShape'


def _wide(b):
    return b.decode('utf-16le', 'replace')


# What shows a library symbol: a graphic, a movie clip, a button.
_INSTANCES = ('CPicSymbol', 'CPicSprite', 'CPicButton')
_READERS = {'CPicObj': _group, 'CPicPage': _page, 'CPicLayer': _layer, 'CPicFrame': _frame, 'CPicShape': _shape,
            'CPicSymbol': _symbol, 'CPicSprite': _sprite, 'CPicButton': _button, 'CPicBitmap': _bitmap, 'CPicText': _text,
            'CPicVideoStream': _video, 'CPicVideo': _old_video, 'CPicSwf': _compiled, 'CCommandObj': _command_object,
            'CPicShapeObj': _symbol, 'CPicRect': _rectangle, 'CPicOval': _oval}


def read_timeline(data, notes):
    """A Page or Symbol stream: its CPicPage."""
    ar = Archive(data)
    if ar.u8() != 1:
        raise Fail('not a timeline stream')
    t = ar.tag()
    if not t or t[1] != 'CPicPage':
        raise Fail('a timeline starts with CPicPage')
    try:
        return _read_object(ar, t, notes)
    except Exception as e:
        # The layers read before what can't be read still come in.
        page = ar.table[t[2]]
        if not isinstance(page, Obj) or not page.children:
            raise
        notes.append('part unreadable (%s)' % e)
        return page


# --- The document: Contents ------------------------------------------------------------------------

# The start of an item's stream name, in either way of writing.
_ITEM = re.compile(rb'(?:Symbol|Page|[SP]) \d|(?:S\0y\0m\0b\0o\0l\0|P\0a\0g\0e\0|[SP]\0) \0\d\0')


def read_contents(data):
    """The stage size, frame rate and background, and the library's names ("Symbol N" -> name)."""
    out = {'width': 550, 'height': 400, 'fps': 24.0, 'background': (255, 255, 255, 255), 'names': {}}
    # The stage: a rect (0, right, 0, bottom) in twips just after "?? 00 05 00 00", the first byte
    # differing from file to file (04 to 20 seen); the rect's own check keeps out other matches.
    i = data.find(b'\x00\x05\x00\x00\x00\x00\x00', 1)
    while 0 < i and i + 20 <= len(data):
        l, r, t, b = struct.unpack_from('<iiii', data, i + 4)
        if l == 0 and t == 0 and 0 < r < 200000 and 0 < b < 200000:
            out['width'], out['height'] = round(r / 20), round(b / 20)
            break
        i = data.find(b'\x00\x05\x00\x00\x00\x00\x00', i + 1)
    # Background and grid colours (RGBA), a zero byte, then the frame rate (8.8 fixed): a set way after the
    # stage's rect, or found by the grid's usual grey.
    def rate(at):
        if at < 0 or at + 11 > len(data) or data[at + 3] != 0xFF or data[at + 7] != 0xFF or data[at + 8] != 0:
            return False
        fps = struct.unpack_from('<H', data, at + 9)[0] / 256
        if not 1 <= fps <= 120:
            return False
        out['background'], out['fps'] = tuple(data[at:at + 4]), fps
        return True

    if i <= 0 or not rate(i + 57):
        i = data.find(b'\xc0\xc0\xc0\xff\x00')
        while i >= 0 and not rate(i - 4):
            i = data.find(b'\xc0\xc0\xc0\xff\x00', i + 1)
    # Library items and scenes: the stream each is in ("Symbol N", "Page N"; a u8 count, then UTF-16 or, in the oldest
    # files, one byte a letter), then its name the same way (UTF-16 marked FF FE FF).
    at = 0
    for found in _ITEM.finditer(data):
        i = found.start()
        wide = data[i + 1:i + 2] == b'\x00'
        n = data[i - 1] * (2 if wide else 1) if i else 0
        if i < at or n < found.end() - i:
            # (The word in something else's text, not an item's stream.)
            continue
        code = 'utf-16le' if wide else 'cp1252'
        j = i + n
        if wide:
            if data[j:j + 3] != b'\xff\xfe\xff':
                continue
            j += 3
        m = data[j] if j < len(data) else 0
        j += 1
        if m == 0xFF:
            m = struct.unpack_from('<H', data, j)[0] if j + 2 <= len(data) else 0
            j += 2
        at = j + m * (2 if wide else 1)
        name = data[j:at].decode(code, 'replace')
        if name and name.isprintable():
            out['names'].setdefault(data[i:i + n].decode(code, 'replace'), name)
    return out


# --- Bitmaps -------------------------------------------------------------------------------------------

def _png(width, height, rgba):
    rows = b''.join(b'\x00' + rgba[y * width * 4:(y + 1) * width * 4] for y in range(height))

    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xFFFFFFFF)

    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b''))


# A lossless bitmap's alpha is stored one more than it is (but 0 and 255 as they are).
_ALPHA_STORED = bytes(v - 1 if 0 < v < 255 else v for v in range(256))


def read_media(data, tone=None):
    """(extension, bytes, (width, height) or None) of a Media stream, or None for what isn't a picture. A lossless
    one's colours go through `tone` (_toned)."""
    if data[:3] == b'\xff\xd8\xff':
        return ('jpg', data, None)
    if data[:8] == b'\x89PNG\r\n\x1a\n':
        return ('png', data, None)
    if data[:2] in (b'\x03\x05', b'\x02\x05'):
        # Lossless: row size, width, height, frame (4 x u32 twips), flags (1: alpha), variant, then zlib
        # data in chunks; pixels A R G B, alpha premultiplied and stored +1. The older kind has no flags: never clear.
        _, w, h = struct.unpack_from('<HHH', data, 2)
        new = data[0] == 3
        alpha = new and data[24] & 1
        p, packed = 26 if new else 25, bytearray()
        while p + 2 <= len(data):
            n = struct.unpack_from('<H', data, p)[0]
            p += 2
            if n == 0:
                break
            packed += data[p:p + n]
            p += n
        px = zlib.decompress(bytes(packed))[:w * h * 4]
        # A R G B into R G B A all at once; alpha one less where it was stored +1. Only the pixels left
        # partly clear (edges, mostly) are un-premultiplied one by one.
        n = len(px) // 4
        a = px[0::4]
        a = b'\xff' * n if not alpha else a.translate(_ALPHA_STORED)
        rgba = bytearray(n * 4)
        rgba[0::4], rgba[1::4], rgba[2::4], rgba[3::4] = px[1::4], px[2::4], px[3::4], a
        if alpha:
            for found in re.finditer(rb'[\x01-\xfd]', a):
                i = found.start()
                k = a[i]
                for c in range(i * 4, i * 4 + 3):
                    rgba[c] = min(255, rgba[c] * 255 // k)
        if tone is not None:
            for c, (mul, add) in enumerate(tone):
                rgba[c::4] = rgba[c::4].translate(bytes(min(255, max(0, round(v * mul + add * 255)))
                                                        for v in range(256)))
        return ('png', _png(w, h, bytes(rgba)), (w, h))
    return None


def _jpeg_size(data):
    p = 2
    while p + 9 < len(data):
        if data[p] != 0xFF:
            p += 1
            continue
        marker = data[p + 1]
        length = struct.unpack_from('>H', data, p + 2)[0]
        if marker in (0xC0, 0xC1, 0xC2):
            h, w = struct.unpack_from('>HH', data, p + 5)
            return (w, h)
        p += 2 + length
    return None


def _png_size(data):
    return struct.unpack_from('>II', data, 16)


# --- Sounds --------------------------------------------------------------------------------------------

def _mp3_seconds(data):
    """How long an MP3 plays, from its frames' headers; None for what isn't one."""
    p = 0
    if data[:3] == b'ID3' and len(data) > 10:
        size = 0
        for b in data[6:10]:
            size = size << 7 | b & 0x7F
        p = 10 + size
    else:
        # The first frame, past a count or two that may stand before it.
        while p < 16 and not (data[p:p + 1] == b'\xff' and len(data) > p + 1 and data[p + 1] & 0xE0 == 0xE0):
            p += 1
    seconds, frames = 0.0, 0
    while p + 4 <= len(data):
        head = struct.unpack_from('>I', data, p)[0]
        version, layer = head >> 19 & 3, head >> 17 & 3
        bits, rate = head >> 12 & 15, head >> 10 & 3
        if head >> 21 != 0x7FF or version == 1 or layer != 1 or bits in (0, 15) or rate == 3:
            break
        hertz = (44100, 48000, 32000)[rate] >> {3: 0, 2: 1, 0: 2}[version]
        kilobits = ((0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320) if version == 3 else
                    (0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160))[bits]
        samples = 1152 if version == 3 else 576
        p += samples // 8 * kilobits * 1000 // hertz + (head >> 9 & 1)
        seconds += samples / hertz
        frames += 1
    return seconds if frames > 1 else None


def _wav(data, rate, bits, channels):
    block = channels * bits // 8
    return (b'RIFF' + struct.pack('<I', 36 + len(data)) + b'WAVEfmt ' +
            struct.pack('<IHHIIHH', 16, 1, channels, rate, rate * block, block, bits) +
            b'data' + struct.pack('<I', len(data)) + data)


# --- Geometry: .fla edges into Open Animate fills and lines ----------------------------------------

UNITS = 2560.0  # edge coordinates per pixel, in shapes before schema 3 (5120 after)


def _rgba(u32):
    return [((u32 >> s) & 0xFF) / 255.0 for s in (0, 8, 16, 24)]


def _toned(color, tone):
    """`color` (RGBA, 0-1) through a colour effect: (multiplier, offset) for each of red, green, blue and alpha."""
    if tone is None:
        return color
    if isinstance(tone, Tones):
        return Fade([(f, _toned(color, t), how) for f, t, how, _ in tone.keys])
    return [min(1.0, max(0.0, v * mul + add)) for v, (mul, add) in zip(color, tone)]


class Fade:
    """A colour that changes: `keys`, [(frame, colour, how it gets there)], on the document's frames."""

    def __init__(self, keys):
        self.keys = keys


class Tones:
    """A colour effect that changes: `keys`, [(frame, effect, how it gets there, its ease)], on the document's
    frames, as _tone_of gives them (never None)."""

    def __init__(self, keys):
        self.keys = keys

    def at(self, frame):
        i = bisect.bisect_right([k[0] for k in self.keys], frame) - 1
        if i < 0:
            return self.keys[0][1]
        if i + 1 == len(self.keys) or self.keys[i + 1][2]['interp'] == 'STEP':
            return self.keys[i][1]
        (a, one, _, _), (b, two, _, ease) = self.keys[i], self.keys[i + 1]
        u = Converter.eased(ease, (frame - a) / (b - a))
        return tuple((m0 + (m1 - m0) * u, a0 + (a1 - a0) * u) for (m0, a0), (m1, a1) in zip(one, two))

    def under(self, inner):
        """An effect on something inside, `inner` (one that changes or not), with this one over it."""
        if not isinstance(inner, Tones):
            return Tones([(f, _over(inner, tone), how, ease) for f, tone, how, ease in self.keys])
        frames = [k[0] for k in self.keys + inner.keys]
        step = {'interp': 'STEP'}
        return Tones([(f, _over(inner.at(f), self.at(f)), step, 0) for f in range(min(frames), max(frames) + 1)])

    def on(self, inner):
        """This one on something with the effect `outer` around it that doesn't change."""
        return Tones([(f, _over(tone, inner), how, ease) for f, tone, how, ease in self.keys])


_PLAIN = ((1.0, 0.0),) * 4


def _over(inner, outer):
    """Two colour effects as one, `outer` after `inner` (None: none)."""
    return tuple((mo * mi, mo * ai + ao) for (mi, ai), (mo, ao) in zip(inner or _PLAIN, outer or _PLAIN))


def _tone_of(el, outer):
    """An instance's colour effect over what is inside it, then the ones around it (`outer`); None for none. Its
    alpha is the layer's opacity (opacity_of), but for an alpha something is added to, which each colour takes."""
    if el.effect == 0:
        return outer
    alpha, *rgb = el.color
    own = [(mul / 256.0, add / 255.0) for mul, add in rgb]
    own.append((alpha[0] / 256.0, alpha[1] / 255.0) if alpha[1] else (1.0, 0.0))
    if outer is not None:
        own = [(mo * mi, mo * ai + ao) for (mi, ai), (mo, ao) in zip(own, outer)]
    return None if all(t == (1.0, 0.0) for t in own) else tuple(own)


def _fill_color(fill, notes):
    """A fill as one colour: a gradient's average, and grey for a picture's (each said in the notes)."""
    if fill['kind'] == 'gradient' and fill['stops']:
        # Its average colour across the gradient: each stop's colour over the stretch it covers.
        stops = sorted(fill['stops'])
        total, acc = 0.0, [0.0] * 4
        for i, (pos, color) in enumerate(stops):
            lo = 0 if i == 0 else (pos + stops[i - 1][0]) / 2
            hi = 255 if i == len(stops) - 1 else (pos + stops[i + 1][0]) / 2
            wgt = max(hi - lo, 1e-3)
            for k, v in enumerate(_rgba(color)):
                acc[k] += v * wgt
            total += wgt
        notes.append('gradient')
        return [v / total for v in acc]
    if fill['kind'] == 'bitmap':
        notes.append('bitmap fill')
        return [0.6, 0.6, 0.6, 1.0]
    return _rgba(fill['color'])


def _apply(m, p):
    a, b, c, d, tx, ty = m
    return (a * p[0] + c * p[1] + tx, b * p[0] + d * p[1] + ty)


def _mul(m, n):
    """m after n."""
    a, b, c, d, tx, ty = m
    e, f, g, h, ux, uy = n
    return (a * e + c * f, b * e + d * f, a * g + c * h, b * g + d * h, a * ux + c * uy + tx, b * ux + d * uy + ty)


def _inverse(m):
    a, b, c, d, tx, ty = m
    det = a * d - b * c
    if abs(det) < 1e-12:
        return (1, 0, 0, 1, -tx, -ty)
    ia, ib, ic, id_ = d / det, -b / det, -c / det, a / det
    return (ia, ib, ic, id_, -(ia * tx + ic * ty), -(ib * tx + id_ * ty))


def _area(poly):
    s = 0.0
    for i in range(len(poly)):
        x0, y0 = poly[i - 1]
        x1, y1 = poly[i]
        s += x0 * y1 - x1 * y0
    return s / 2


def _inside(pt, poly):
    x, y = pt
    inside = False
    for i in range(len(poly)):
        x0, y0 = poly[i - 1]
        x1, y1 = poly[i]
        if (y0 > y) != (y1 > y) and x < x0 + (y - y0) * (x1 - x0) / (y1 - y0):
            inside = not inside
    return inside


def _loops(edges):
    """Directed edges (from, ctrl, to) linked end to start into closed loops."""
    starts = {}
    for i, e in enumerate(edges):
        starts.setdefault(e[0], []).append(i)
    used = [False] * len(edges)
    loops = []
    for i in range(len(edges)):
        if used[i]:
            continue
        loop, j = [], i
        while j is not None and not used[j]:
            used[j] = True
            loop.append(edges[j])
            nxt = None
            for k in starts.get(edges[j][2], ()):
                if not used[k]:
                    nxt = k
                    break
            j = nxt
        if loop:
            loops.append(loop)
    return loops


def _flatten(loop, parts=2):
    """The places along quadratics and lines, without the last one's end: each curve in `parts` pieces."""
    pts = []
    if parts == 2:
        for (p0, ctrl, p2) in loop:
            pts.append(p0)
            if ctrl is not None:
                pts.append(((p0[0] + 2 * ctrl[0] + p2[0]) / 4, (p0[1] + 2 * ctrl[1] + p2[1]) / 4))
        return pts
    for (p0, ctrl, p2) in loop:
        pts.append(p0)
        if ctrl is not None:
            for i in range(1, parts):
                u = i / parts
                v = 1 - u
                pts.append(tuple(v * v * a + 2 * u * v * c + u * u * b for a, c, b in zip(p0, ctrl, p2)))
    return pts


def _how(how):
    """A key's interpolation as the file keeps it, without its ease as a number."""
    return {k: v for k, v in how.items() if k != '_'} if '_' in how else how


class Drawing:
    """An Open Animate drawing being built: points, curves (cubic, handles stored) and shapes."""

    def __init__(self, course=None):
        self.points, self.curves, self.shapes = [], [], []
        # A shape tween: a drawing with the same parts as they end up, and how far along it is as
        # [(frame, 0-1, how it gets there)].
        self.course, self.end = course, Drawing() if course else None

    def empty(self):
        return not self.shapes

    def _tweened(self):
        """Puts the way to `end` in as keys."""
        course = self.course
        u0 = course[0][1]

        def between(a, b, u):
            return [x + (y - x) * u for x, y in zip(a, b)]

        def moves(a, b):
            return len(course) > 1 and max(abs(x - y) for x, y in zip(a, b)) > 2e-6

        # A point's keys hold how far it has gone from its setup (its place on frame 0), a handle's how far it has turned
        # and how much longer it is.
        for p, q in zip(self.points, self.end.points):
            a, b = p['pos'], q['pos']
            if moves(a, b):
                p['pos_keys'] = [{'frame': f, 'value': [round((y - x) * (u - u0), 6) for x, y in zip(a, b)], **_how(how)}
                                 for f, u, how in course]
            p['pos'] = [round(v, 6) for v in between(a, b, u0)]
        each = None
        for c, d in zip(self.curves, self.end.curves):
            for p, q in zip(c['points'], d['points']):
                for side in ('handle_in', 'handle_out'):
                    a, b = p[side], q[side]
                    first = p[side] = [round(v, 6) for v in between(a, b, u0)]
                    if not moves(a, b):
                        continue
                    # It goes round and in or out between keys, not straight across: where that shows, a key a frame.
                    way = [a, between(a, b, 0.5), b]
                    long = [math.hypot(*v) for v in way]
                    track = course
                    if min(long) > 1e-6:
                        turn = math.remainder(math.atan2(b[1], b[0]) - math.atan2(a[1], a[0]), math.tau)
                        angle, half = math.atan2(a[1], a[0]) + turn / 2, (long[0] + long[2]) / 2
                        if math.dist(way[1], (half * math.cos(angle), half * math.sin(angle))) > 5e-4:
                            track = each = each or self.each
                    start, size = math.atan2(first[1], first[0]) if math.hypot(*first) > 1e-9 else 0.0, math.hypot(*first)
                    keys, turned = [], 0.0
                    for f, u, how in track:
                        v = between(a, b, u)
                        length = math.hypot(*v)
                        if length > 1e-9:
                            turned += math.remainder(math.atan2(v[1], v[0]) - start - turned, math.tau)
                        keys.append({'frame': f, 'value': [round(turned, 6), round(length - size, 6)], **_how(how)})
                    p[side + '_keys'] = keys
        for s, t in zip(self.shapes, self.end.shapes):
            for part in ('fill', 'line'):
                a, b = s['style'][part], t['style'][part]
                if a != b:
                    s['style'][part] = Fade([(f, [x + (y - x) * u for x, y in zip(a, b)], how) for f, u, how in course])
            wide, then = s['style']['line_width'], t['style']['line_width']
            if s['outline'] and wide != then:
                most = max(wide, then)
                s['style']['line_width'] = most
                keys = [{'frame': f, 'value': round((wide + (then - wide) * u) / most, 5), **_how(how)}
                        for f, u, how in course]
                for ci in {e[0] for e in s['edges']}:
                    for cp in self.curves[ci]['points']:
                        point = self.points[cp['point']]
                        point['radius'] = keys[0]['value']
                        if len(keys) > 1:
                            point['radius_keys'] = [dict(k) for k in keys]

    @property
    def each(self):
        """The course a key a frame."""
        out = []
        for (f, u, how), after in zip(self.course, self.course[1:] + [None]):
            out.append((f, u, how))
            if after and after[2]['interp'] != 'STEP':
                for g in range(f + 1, after[0]):
                    out.append((g, u + (after[1] - u) * self.eased((f, after), g), {'interp': 'LINEAR'}))
        return out

    @staticmethod
    def eased(stretch, frame):
        f, after = stretch
        return Converter.eased(after[2].get('_', 0), (frame - f) / (after[0] - f))

    def _curve(self, segments, closed, hidden=()):
        """segments: (p0, ctrl or None, p2) in document space, joined end to start. Weights (1) and offsets (0)
        are left to the reader's defaults: a big file has hundreds of thousands of curve points."""
        points = self.points
        first = len(points)
        n = len(segments)
        ends = [s[0] for s in segments] + ([] if closed else [segments[-1][2]])
        m = len(ends)
        points.extend([{'pos': [round(x, 6), round(y, 6)]} for x, y in ends])
        h_in = [None] * m
        h_out = [None] * m
        for i, ((x0, y0), ctrl, (x2, y2)) in enumerate(segments):
            if ctrl is None:
                x, y = round((x2 - x0) / 3, 6), round((y2 - y0) / 3, 6)
                h_out[i] = [x, y]
                h_in[(i + 1) % m] = [-x, -y]
            else:
                cx, cy = ctrl
                h_out[i] = [round((cx - x0) / 1.5, 6), round((cy - y0) / 1.5, 6)]
                h_in[(i + 1) % m] = [round((cx - x2) / 1.5, 6), round((cy - y2) / 1.5, 6)]
        cps = []
        for k in range(m):
            cp = {'point': first + k, 'curvature': 0.0, 'handle_in': h_in[k] or [0.0, 0.0],
                  'handle_out': h_out[k] or [0.0, 0.0]}
            if k in hidden:
                cp['edge_hidden'] = True
            cps.append(cp)
        self.curves.append({'closed': closed, 'points': cps})
        return len(self.curves) - 1, n

    def add_fill(self, outer, holes, color, name):
        """A filled area: its outline and holes (segment loops in document space), a curve each, in one
        shape filling Even-Odd so the holes are holes."""
        edges = []
        for loop in [outer] + list(holes):
            ci, n = self._curve(loop, True)
            edges += [[ci, k] for k in range(n)]
        shape = {'name': name, 'fill': True, 'outline': False,
                 'style': {'fill': color, 'line': color, 'line_width': 0.0}, 'edges': edges}
        if holes:
            shape['fill_rule'] = 'EVEN_ODD'
        self.shapes.append(shape)

    def add_line(self, segments, closed, color, width, name):
        ci, n = self._curve(segments, closed)
        self.shapes.append({'name': name, 'fill': False, 'outline': True,
                            'style': {'fill': color, 'line': color, 'line_width': width},
                            'edges': [[ci, k] for k in range(n)]})

    def to_json(self):
        if self.end:
            self._tweened()
            self.end = None
        for s in self.shapes:
            for part in ('fill', 'line'):
                c = s['style'][part]
                if isinstance(c, Fade):
                    first = [round(v, 4) for v in c.keys[0][1]]
                    s['style'][part] = first
                    track = [(f, [round(v, 4) for v in color], how) for f, color, how in c.keys]
                    if s['fill' if part == 'fill' else 'outline'] and any(color != first for _, color, _ in track):
                        for i, n in enumerate('rgba'):
                            s['%s_color_%s_keys' % (part, n)] = [
                                {'frame': f, 'value': color[i], **_how(how)} for f, color, how in track]
        for i, p in enumerate(self.points):
            p['id'] = i + 1
        for k, s in enumerate(self.shapes):
            s['id'] = len(self.points) + k + 1
        return {'points': self.points, 'curves': self.curves, 'shapes': self.shapes,
                'next_id': len(self.points) + len(self.shapes) + 1}


def _gradient_path(m, radial):
    """Where a gradient runs through `m` (its own space, 1638.4 pixels across the origin, to pixels):
    (start, end, squash). A linear one's bands are straight across the way from start to end, whatever `m` leans; a
    radial one's circle goes to an oval, its longer half the way and its shorter the squash."""
    a, b, c, d, tx, ty = m
    half = 819.2
    det = a * d - b * c
    if radial:
        # The oval's longer axis: where a^2 + b^2 .. of a turned x axis is greatest.
        turn = 0.5 * math.atan2(2 * (a * c + b * d), a * a + b * b - c * c - d * d)
        co, si = math.cos(turn), math.sin(turn)
        ux, uy = (a * co + c * si) * half, (b * co + d * si) * half
        longer = math.hypot(ux, uy)
        if longer < 1e-6 or abs(det) < 1e-12:
            return None
        return (tx, ty), (tx + ux, ty + uy), abs(det) * half * half / (longer * longer)
    if abs(det) < 1e-12:
        return None
    # Its x is (d, -c) / det along: the way it grows, and how far for one more.
    gx, gy = d / det, -c / det
    grow = gx * gx + gy * gy
    ux, uy = gx / grow * half, gy / grow * half
    return (tx - ux, ty - uy), (tx + ux, ty + uy), 1.0


# A drawing of more edges than this becomes a layer of its own, made once however often it is shown.
_BIG = 2000
# One of more colours than this, most of its edges under a pixel long, is a picture traced to shapes.
_TRACED_COLORS = 64
_TRACED_DETAIL = 1.0


def _straightened(edges, by):
    """Edges with each run of straight ones that has the same either side all along in as few as stay within `by` of it."""
    meet = {}
    for i, e in enumerate(edges):
        meet.setdefault(e[0], []).append(i)
        meet.setdefault(e[2], []).append(i)

    def sides(e, start):
        return (e[3], e[4], e[5]) if e[0] == start else (e[4], e[3], e[5])

    def on(place, i, kind):
        """The next edge of a run through `place`, where edge `i` ends, and its far end."""
        both = meet[place]
        if len(both) != 2:
            return None
        j = both[0] if both[1] == i else both[1]
        e = edges[j]
        return (j, e[2] if e[0] == place else e[0]) if e[1] is None and sides(e, place) == kind else None

    used, out = [False] * len(edges), []
    for i, e in enumerate(edges):
        if used[i]:
            continue
        used[i] = True
        if e[1] is not None:
            out.append(e)
            continue
        run = collections.deque((e[0], e[2]))
        # On past its end, then back past its start (where it is seen the other way round).
        for kind, put, last in (((e[3], e[4], e[5]), run.append, e[2]), ((e[4], e[3], e[5]), run.appendleft, e[0])):
            j = i
            while (step := on(last, j, kind)) and not used[step[0]]:
                j, last = step
                used[j] = True
                put(last)
        run = list(run)
        keep, spans = {0, len(run) - 1}, [(0, len(run) - 1)]
        while spans:
            a, b = spans.pop()
            if b - a < 2:
                continue
            (ax, ay), (bx, by_) = run[a], run[b]
            dx, dy = bx - ax, by_ - ay
            long = math.hypot(dx, dy)
            if long < 1e-9:
                far, k = max((math.hypot(run[q][0] - ax, run[q][1] - ay), q) for q in range(a + 1, b))
            else:
                far, k = max((abs((run[q][0] - ax) * dy - (run[q][1] - ay) * dx) / long, q) for q in range(a + 1, b))
            if far > by:
                keep.add(k)
                spans += [(a, k), (k, b)]
        kept = [run[q] for q in sorted(keep)]
        out += [(p, None, q, e[3], e[4], e[5]) for p, q in zip(kept, kept[1:]) if p != q]
    return out


def _traced(data, m):
    """A picture traced to shapes has tens of thousands of them, specks finer than a pixel, which this app would need
    tens of gigabytes to hold: such shape data with its areas of nearly one colour (16 levels of each) as one fill, and
    its detail under a pixel (through `m`) joined, the areas either side of an edge still sharing it. Any other shape data as it is."""
    edges, scale = data['edges'], math.sqrt(abs(m[0] * m[3] - m[1] * m[2])) / data.get('units', UNITS)
    if len(edges) <= _BIG or len({f['color'] for f in data['fills']}) <= _TRACED_COLORS or scale < 1e-12:
        return data
    size = _TRACED_DETAIL / scale
    if 2 * sum(math.dist(e[0], e[2]) < size for e in edges) < len(edges):
        return data
    # A fill's number (1 on) as that of the one most used of those of nearly its colour.
    used = collections.Counter(f for e in edges for f in e[3:5])
    near = [tuple(int(v * 255) >> 4 for v in _rgba(fill['color'])) for fill in data['fills']]
    colors = {}
    for i in sorted(range(len(near)), key=lambda i: -used[i + 1]):
        colors.setdefault(near[i], i + 1)
    first = [0] + [colors[c] for c in near]
    # Every place in a square of that size is the first one met there; an edge from it to itself goes.
    squares, places = {}, {}

    def at(p):
        place = places.get(p)
        if place is None:
            place = places[p] = squares.setdefault((p[0] // size, p[1] // size), p)
        return place

    between = {}
    for a, ctrl, b, f0, f1, ln in edges:
        a, b = at(a), at(b)
        f0, f1 = (first[f] if f < len(first) else f for f in (f0, f1))
        if a != b and (f0 != f1 or ln):
            between.setdefault((a, b) if a < b else (b, a), []).append(
                (a, ctrl if math.dist(a, b) > 2 * size else None, b, f0, f1, ln))
    out = []
    for (a, b), same in between.items():
        if len(same) == 1:
            out += same
            continue
        # What lay between edges now one is gone: left are the fills outside them, those not on the other side of the next.
        sides = collections.Counter()
        for e in same:
            left, right = (e[3], e[4]) if e[0] == a else (e[4], e[3])
            sides[left] += 1
            sides[right] -= 1
        lefts, rights = ([f for f, n in sides.items() for _ in range(n * way)] for way in (1, -1))
        line = max(e[5] for e in same)
        for left, right in list(zip(lefts, rights)) or ([(0, 0)] if line else []):
            out.append((a, None, b, left, right, line))
            line = 0
    return {**data, 'edges': _straightened(out, size / 3), 'traced': True}


def add_shape_data(drawing, data, m, k, notes, tone=None, special=None):
    """.fla shape data into `drawing`: its points through `m` (pixels, then to document units by `k`), its colours
    through `tone`. `special`(fill, make, loops): a gradient or picture fill, taken there where it can be (True), its
    area drawn by make(drawing, colour, name) and its outlines in pixels in `loops`."""
    units = data.get('units', UNITS)

    ax, bx, cx, dx = m[0] / units * k, m[2] / units * k, -m[1] / units * k, -m[3] / units * k
    ex, fx = m[4] * k, -m[5] * k

    def moved(run):
        """Segments joined end to start, each from (from, ctrl, to) in the file's units into document space."""
        x, y = run[0][0]
        here = (ax * x + bx * y + ex, cx * x + dx * y + fx)
        out = []
        for _, ctrl, (x, y) in run:
            there = (ax * x + bx * y + ex, cx * x + dx * y + fx)
            if ctrl is not None:
                x, y = ctrl
                ctrl = (ax * x + bx * y + ex, cx * x + dx * y + fx)
            out.append((here, ctrl, there))
            here = there
        return out

    fills, lines = data['fills'], data['lines']
    # Fills: each edge has a fill on either side; going round each fill, an edge is forward with the fill
    # on its right (fill1) and backward with it on its left (fill0).
    by_fill = {}
    for (p0, ctrl, p2, f0, f1, ln) in data['edges']:
        if p0 == p2 and ctrl is None:
            continue
        if f1:
            by_fill.setdefault(f1, []).append((p0, ctrl, p2))
        if f0:
            by_fill.setdefault(f0, []).append((p2, ctrl, p0))
    def filled(fi):
        loops = [moved(lp) for lp in _loops(by_fill[fi]) if len(lp) >= 2]
        if data.get('traced'):
            return lambda into, color, name: loops and into.add_fill(loops[0], loops[1:], color, name), loops
        polys = [_flatten(lp) for lp in loops]
        # An outline goes round with its fill on its right and a hole the other way, so the largest's way round is an
        # outline's. (Counting what each lies inside goes wrong where two of them touch.)
        areas = [_area(poly) for poly in polys]
        largest = max(areas, key=abs, default=0.0)
        outer = [a * largest > 0 or a == 0 for a in areas]
        # A hole goes with the smallest outline round it: of those whose box holds it, the first it is really in, and
        # the last one left without looking (one fill can have thousands of outlines).
        boxes = [(min(p[0] for p in poly), min(p[1] for p in poly), max(p[0] for p in poly), max(p[1] for p in poly))
                 for poly in polys]
        order = sorted((i for i in range(len(polys)) if outer[i]), key=lambda i: abs(areas[i]))
        holes = {}
        for h, poly in enumerate(polys):
            if outer[h]:
                continue
            hx0, hy0, hx1, hy1 = boxes[h]
            near = 1e-6 + 1e-4 * max(hx1 - hx0, hy1 - hy0)
            round_it = [i for i in order if boxes[i][0] - near <= hx0 and boxes[i][1] - near <= hy0 and
                        boxes[i][2] + near >= hx1 and boxes[i][3] + near >= hy1]
            # Two of three of its sides' middles: one may lie on the outline.
            sides = list(zip(poly, poly[1:] + poly[:1]))
            tries = [((p[0] + q[0]) / 2, (p[1] + q[1]) / 2) for p, q in sides[::max(len(sides) // 3, 1)][:3]]
            for i in round_it:
                if i == round_it[-1] or 2 * sum(_inside(t, polys[i]) for t in tries) > len(tries):
                    holes.setdefault(i, []).append(loops[h])
                    break

        def make(into, color, name):
            for i in range(len(loops)):
                if outer[i]:
                    into.add_fill(loops[i], holes.get(i, []), color, name)
        return make, loops

    # Fills never overlap in a shape, so the plain ones go first, together.
    later = []
    for fi in sorted(by_fill):
        if fi > len(fills):
            continue
        fill = fills[fi - 1]
        make, loops = filled(fi)
        if special and fill['kind'] != 'solid' and loops:
            later.append((fi, fill, make, loops))
        else:
            make(drawing(), _toned(_fill_color(fill, notes), tone), 'Fill %d' % fi)
    for fi, fill, make, loops in later:
        flat = [[(x / k, -y / k) for x, y in _flatten(lp)] for lp in loops]
        if not special(fill, make, flat):
            make(drawing(), _toned(_fill_color(fill, notes), tone), 'Fill %d' % fi)
    # Lines: runs of edges with the same line style, joined where they meet end to end.
    by_line = {}
    for (p0, ctrl, p2, f0, f1, ln) in data['edges']:
        if ln and ln <= len(lines):
            by_line.setdefault(ln, []).append((p0, ctrl, p2))
    for li, edges in sorted(by_line.items()):
        style = lines[li - 1]
        width = max(style['width'] / 20.0, 1.0) * k
        color = _toned(_fill_color(style['paint'], notes) if 'paint' in style else _rgba(style['color']), tone)
        if not style.get('plain', True):
            notes.append('stroke style (dashed, dotted, ...) drawn solid')
        if (style.get('cap', 1) != 1 or style.get('join', 1) != 1) and style['width'] > 60:
            notes.append('line ends')
        for run, closed in _runs(edges):
            drawing().add_line(moved(run), closed, color, width, 'Line %d' % li)


def _runs(edges):
    """Edges joined into runs end to end (turning edges round as needed), broken where three or more meet."""
    ends = {}
    for i, (a, c, b) in enumerate(edges):
        ends.setdefault(a, []).append(i)
        ends.setdefault(b, []).append(i)
    used = [False] * len(edges)
    out = []

    def walk(start_point, i, forward):
        run = []
        p = start_point
        while i is not None:
            used[i] = True
            a, c, b = edges[i]
            if a == p:
                run.append((a, c, b))
                p = b
            else:
                run.append((b, c, a))
                p = a
            nxt = None
            if len(ends.get(p, ())) == 2:
                for j in ends[p]:
                    if not used[j]:
                        nxt = j
            i = nxt
        return run, p

    # Runs from the ends (points not joining exactly two), then what is left: closed loops.
    for p, members in ends.items():
        if len(members) != 2:
            for i in members:
                if not used[i]:
                    run, _ = walk(p, i, True)
                    out.append((run, False))
    for i in range(len(edges)):
        if not used[i]:
            run, last = walk(edges[i][0], i, True)
            out.append((run, last == run[0][0] and len(run) > 1))
    return out


# --- When a timeline's frames show ------------------------------------------------------------------
# A clock: [(frame of the document it starts on, how many frames, the timeline's frame there, whether it goes on a frame
# each frame or stays on that one)], in order.

# How much is brought in of drawings a symbol has but the file never shows (Converter.weight).
_SPARE = 60000

# What stands for a big drawing, before its place in Converter.texts, until the file is written.
_KEPT = '\x01drawing '


def _cut(clock, a, b):
    """The parts of `clock` on frames `a` to `b` (one past the last), counted from `a`."""
    out = []
    for t, n, s, on in clock:
        if not on:
            if a <= s < b:
                out.append((t, n, s - a, False))
            continue
        lo, hi = max(a, s), min(b, s + n)
        if lo < hi:
            out.append((t + lo - s, hi - lo, lo - a, True))
    return out


def _split(clock, cels):
    """`clock` cut at the edges of `cels` (first frame, one past the last): its parts with the cel's number after."""
    starts = [a for a, _ in cels]
    out = []
    for t, n, s, on in clock:
        k = bisect.bisect_right(starts, s) - 1
        if not on:
            if s < cels[k][1]:
                out.append((t, n, s, on, k))
            continue
        while n > 0 and k < len(cels):
            some = min(n, cels[k][1] - s)
            if some > 0:
                out.append((t, some, s, on, k))
                t, n, s = t + some, n - some, s + some
            k += 1
    return out


def _played(clock, first, loop, length):
    """The frames a symbol `length` long shows while `clock` runs, from its frame `first`: `loop` 0 goes round, 1 stops
    on the last, 2 stays on the first."""
    out = []

    def add(t, n, s, on):
        if out and not on and out[-1][3] is False and out[-1][2] == s and out[-1][0] + out[-1][1] == t:
            out[-1] = (out[-1][0], out[-1][1] + n, s, False)
        elif n > 0:
            out.append((t, n, s, on))

    for t, n, e, on in clock:
        if loop == 2 or length <= 1:
            add(t, n, first % length, False)
            continue
        s = (first + e) % length if loop == 0 else min(first + e, length - 1)
        if not on:
            add(t, n, s, False)
            continue
        while n > 0:
            if loop and s == length - 1:
                add(t, n, s, False)
                break
            some = min(n, length - s)
            add(t, some, s, True)
            t, n = t + some, n - some
            s = 0 if loop == 0 else length - 1
    return out


def _times(clock):
    """The document's frames something shows on, as (first, one past the last), joined where they meet."""
    out = []
    for t, n, *_ in sorted(clock, key=lambda s: s[0]):
        if out and t <= out[-1][1]:
            out[-1] = (out[-1][0], max(out[-1][1], t + n))
        else:
            out.append((t, t + n))
    return out


# --- The scene ---------------------------------------------------------------------------------------

# An instance's blend mode as a layer's: multiply, screen, lighten, darken, difference, add, subtract, overlay, hard light.
_BLENDS = {3: 2, 4: 8, 5: 7, 6: 1, 7: 21, 8: 11, 9: 5, 13: 14, 14: 16}


class Converter:
    # The colour effects of the instances around what is being made (_tone_of), and whether it is a mask's area.
    tone, masking = None, False
    # Over 0 while drawings the file never shows are made, each just as it is; and how many more edges of those there is
    # room for.
    still, room = 0, _SPARE

    def __init__(self, fla_path):
        self.cf = CompoundFile(fla_path)
        self.name = os.path.splitext(os.path.basename(fla_path))[0]
        self.notes = []
        self.next_id = 1
        self.symbols, self.drawn, self.texts = {}, {}, []
        self.media = {}
        self.packed = {}
        self.sounds, self.sound_packs = {}, {}
        self.contents = self.cf.read('Contents') if 'Contents' in self.cf.streams else b''
        info = read_contents(self.contents)
        self.info = info
        self.k = 2.0 / info['height']

    # Streams: Symbol N or S N <time>, Page N or P N <time>, Media N or M N <time>.
    def _stream(self, prefix_long, prefix_short, number):
        for name in (f'{prefix_long} {number}',):
            if name in self.cf.streams:
                return name
        for name in self.cf.streams:
            parts = name.split(' ')
            if len(parts) >= 2 and parts[0] == prefix_short and parts[1] == str(number):
                return name
        return None

    def symbol(self, number):
        if number not in self.symbols:
            name = self._stream('Symbol', 'S', number)
            page = None
            if name:
                try:
                    page = read_timeline(self.cf.read(name), self.notes)
                except Exception as e:
                    self.notes.append('unreadable symbol: %s (%s)' % (name, e))
            self.symbols[number] = page
        return self.symbols[number]

    def symbol_length(self, page):
        length = 0
        for layer in page.children:
            if layer.kind == 'CPicLayer':
                length = max(length, sum(f.duration for f in layer.children if f.kind == 'CPicFrame'))
        return length

    def symbol_name(self, number):
        names = self.info['names']
        return names.get('Symbol %d' % number) or names.get(self._stream('Symbol', 'S', number)) or 'Symbol %d' % number

    def new_id(self):
        self.next_id += 1
        return self.next_id - 1

    def layer(self, name, kind, **extra):
        j = {'id': self.new_id(), 'name': name, 'type': kind, 'visible': True, 'render_visible': True,
             'locked': False, 'edit_with_bones': False, 'edit_descendants': True, 'expanded': False,
             'selected': False, 'position': [0.0, 0.0], 'rotation': 0.0,
             'scale': [1.0, 1.0], 'opacity': 1.0, 'parent_bone_deform': 'CURVE'}
        j.update(extra)
        return j

    # The .fla's matrices act in pixels with y down; layers in document units with y up.
    def to_layer_transform(self, m):
        """The layer transform making `m` (pixels) exactly: (position, rotation, scale, shear), as
        Open Animate's layers keep it (translate, rotate, shear, scale: the X axis by the rotation, the Y axis by
        the rotation and the shear's y), and what is left for what is inside (nothing: the identity)."""
        a, b, c, d, tx, ty = m
        # In document space: y flipped both sides.
        p, q, r, s = a, -c, -b, d
        sx = math.hypot(p, r)
        if sx < 1e-9:
            return ([tx * self.k, -ty * self.k], 0.0, [0.0, 0.0], [0.0, 0.0]), (1, 0, 0, 1, 0, 0)
        theta = math.atan2(r, p)
        # The Y axis unturned: its length is the scale's y, its lean from up the shear (a mirrored one
        # points down: a negative scale).
        co, si = math.cos(-theta), math.sin(-theta)
        yx, yy = co * q - si * s, si * q + co * s
        sy = math.hypot(yx, yy)
        if yy < 0:
            yx, yy, sy = -yx, -yy, -sy
        shear = math.degrees(math.atan2(-yx, yy)) if abs(sy) > 1e-12 else 0.0
        return ([tx * self.k, -ty * self.k], math.degrees(theta), [sx, sy], [0.0, round(shear, 6)]), \
            (1, 0, 0, 1, 0, 0)

    @staticmethod
    def shear_of(shear):
        """A layer's shear, for its JSON: left out when there is none."""
        return {'shear': shear} if abs(shear[0]) > 1e-6 or abs(shear[1]) > 1e-6 else {}

    def doc_point(self, p):
        """A point in pixels (y down) in document units (y up)."""
        return [p[0] * self.k, -p[1] * self.k]

    def held_tone(self):
        """The colour effects around, for what can't change them on the way: as they start."""
        if isinstance(self.tone, Tones):
            self.notes.append('tint tween')
            return self.tone.keys[0][1]
        return self.tone

    def picture(self, media):
        """A Media stream's picture, in the colour effects around it: (pack id, (width, height)), or None."""
        stream = self._stream('Media', 'M', media)
        if not stream:
            self.notes.append('missing bitmap')
            return None
        tone = self.held_tone()
        key = (stream, tone)
        if key not in self.media:
            data = self.cf.read(stream)
            got = None
            try:
                got = read_media(data, tone)
            except Exception:
                pass
            if not got:
                self.notes.append('unknown bitmap format')
                return None
            ext, data, size = got
            size = size or (_jpeg_size(data) if ext == 'jpg' else _png_size(data))
            pack_id = hashlib.sha1(data).hexdigest()[:24]
            self.packed[pack_id] = ('%s.%s' % (stream.replace(' ', '_'), ext), data)
            self.media[key] = (pack_id, size, tone is not None and ext == 'jpg')
        pack_id, size, untinted = self.media[key]
        if untinted:
            self.notes.append('tinted photo')
        return (pack_id, size) if size else None

    def sound(self, number):
        """A Media stream's sound: (name, bytes, (rate, bits, channels) of plain samples or None for an MP3), or None."""
        stream = self._stream('Media', 'M', number)
        data = self.cf.read(stream) if stream else b''
        name = 'Sound %d' % number
        if _mp3_seconds(data):
            return name, data, None
        # The library's record of it has a byte of flags (rate, bits, channels, how it is packed), a zero, then how many
        # samples there are: found by that number, as many as the stream holds.
        for bits, channels in ((16, 2), (16, 1), (8, 2), (8, 1)):
            block = channels * bits // 8
            count = struct.pack('<I', len(data) // block)
            low = (2 if bits == 16 else 0) | (channels - 1)
            at = self.contents.find(count, 2) if data and len(data) % block == 0 else -1
            while at >= 0:
                flags = struct.unpack_from('<H', self.contents, at - 2)[0]
                if flags & 3 == low and flags >> 4 in (0, 3):
                    return name, data, (44100 >> (3 - (flags >> 2 & 3)), bits, channels)
                at = self.contents.find(count, at + 1)
        self.notes.append('unknown sound format' if data else 'missing sound')
        return None

    def sound_file(self, sound):
        """The file a keyframe's sound plays: (pack id, seconds, loops back to where it should), or None."""
        if sound.media not in self.sounds:
            self.sounds[sound.media] = self.sound(sound.media)
        got = self.sounds[sound.media]
        if not got:
            return None
        name, data, plain = got
        cut = 0
        if plain:
            rate, bits, channels = plain
            block = channels * bits // 8
            seconds = len(data) // block / rate
            if sound.loops != 1 and 0 < sound.last < seconds * 44100:
                # Going round, it goes back at the end of its file: so one stopped sooner ends there.
                cut = round(sound.last / 44100 * rate)
                data, seconds = data[:cut * block], cut / rate
        else:
            seconds = _mp3_seconds(data)
            if sound.loops != 1 and 0 < sound.last < (seconds - 0.05) * 44100:
                self.notes.append('sound loop end')
        key = (sound.media, cut)
        if key not in self.sound_packs:
            data = _wav(data, *plain) if plain else data
            pack_id = hashlib.sha1(data).hexdigest()[:24]
            file = re.sub(r'[<>:"/\\|?*\x00-\x1f]', '_', re.sub(r'\.(wav|mp3|aiff?|au)$', '', name.split('/')[-1], flags=re.I))
            self.packed[pack_id] = ('%s.%s' % (file.strip('. ') or 'Sound', 'wav' if plain else 'mp3'), data)
            self.sound_packs[key] = pack_id
        return self.sound_packs[key], seconds

    def sound_layers(self, page, before=0):
        """The main timeline's sounds, as Media layers (one per .fla layer, more where its sounds play over each other).
        A stream plays while its keyframe lasts; an event to its end, whatever the timeline does; a start is an event only
        where that sound isn't playing; a stop ends it. `before`: the frames before the scene's."""
        fps = self.info['fps']
        placed = []
        for row, layer in enumerate(reversed([c for c in page.children if c.kind == 'CPicLayer'])):
            at = before
            for f in [f for f in layer.children if f.kind == 'CPicFrame']:
                if f.sound:
                    placed.append((at + 1, row, layer, f))
                at += f.duration
        clips = []
        for start, row, layer, f in sorted(placed, key=lambda p: p[:2]):
            s = f.sound
            playing = [c for c in clips if c['sound'] == s.media and c['start'] <= start < c['end']]
            if s.sync == 'stop':
                for c in playing:
                    c['end'] = start
                continue
            if s.sync == 'start' and playing:
                continue
            got = self.sound_file(s)
            if not got:
                continue
            pack_id, seconds = got
            first = min(s.first / 44100, seconds)
            last = min(s.last / 44100, seconds) if s.last > s.first else seconds
            if last - first < 1e-6:
                continue
            once = (last - first) * fps
            length = max(1, math.ceil(once * s.loops - 1e-6)) if s.loops else max(math.ceil(once), self.length + 1 - start)
            if s.sync == 'stream':
                length = min(length, f.duration)
            volume = 1.0
            if s.levels:
                loud = [v for _, left, right in s.levels for v in (left, right)]
                volume = min(max(loud) / 32768, 1.0)
                if max(loud) != min(loud):
                    self.notes.append('sound envelope')
            clips.append({'sound': s.media, 'start': start, 'end': start + length, 'in': first, 'pack': pack_id,
                          'loop': s.loops != 1, 'volume': volume, 'row': row, 'layer': layer})
        lanes = []
        for c in clips:
            if c['end'] <= c['start']:
                continue
            for lane in lanes:
                if (lane[0]['row'], lane[0]['volume']) == (c['row'], c['volume']) and lane[-1]['end'] <= c['start']:
                    lane.append(c)
                    break
            else:
                lanes.append([c])
        out = []
        for lane in sorted(lanes, key=lambda lane: lane[0]['row']):
            layer = lane[0]['layer']
            name = layer.name or 'Sound'
            if len({c['pack'] for c in lane}) == 1:
                name = self.packed[lane[0]['pack']][0].rsplit('.', 1)[0]
            clips = [{'id': i + 1, 'filepath': self.packed[c['pack']][0], 'start': c['start'],
                      'length': c['end'] - c['start'], 'in': round(c['in'], 6), 'timing': 'REAL_TIME',
                      'end': 'LOOP' if c['loop'] else 'HIDE', 'packed': c['pack']} for i, c in enumerate(lane)]
            # (A guide layer's sound isn't published.)
            out.append(self.layer(name, 'MEDIA', media=self.media_settings(clips, lane[0]['volume'], layer.mode == 1)))
        return out

    @staticmethod
    def media_settings(clips, volume=1.0, muted=False):
        return {'fit': 'ORIGINAL', 'greyscale': False, 'tint': [0.2, 0.45, 1.0, 1.0], 'tint_amount': 0.0,
                'in_front': False, 'dont_auto_key': True, 'volume': round(volume, 4), 'muted': muted,
                'next_clip_id': len(clips) + 1, 'clips': clips}

    def media_layer(self, element, residual, name):
        got = self.picture(element.media)
        if not got:
            return None
        pack_id, (w, h) = got
        m = _mul(residual, element.matrix)
        # The picture's middle sits at the layer's origin.
        mid = _mul(m, (1, 0, 0, 1, w / 2, h / 2))
        (pos, rot, scale, shear), _ = self.to_layer_transform(mid)
        file_name = self.packed[pack_id][0]
        return self.layer(name, 'MEDIA', position=pos, rotation=rot, scale=scale, **self.shear_of(shear),
                          media=self.media_settings([{'id': 1, 'filepath': file_name, 'start': 1, 'length': self.length,
                                             'in': 0.0, 'timing': 'FRAME_BY_FRAME', 'end': 'HOLD',
                                             'packed': pack_id}]))

    def mask_card(self, layer, kind=None):
        """A mask card showing only what is over `layer`."""
        card = {'name': 'Mask', 'start': 'NOTHING', 'enabled': True, 'render': True, 'cuts': 'ALL',
                'end_lines': False, 'end_lines_flat': False, 'line_reach': 0.0, 'show_expanded': False,
                'steps': [{'mode': 'ADD', 'invert': False, 'layers': [layer['id']], 'combine': 'UNION',
                           'grow': 0.0, 'fills_only': False, 'strokes_only': False, 'inside_stroke': False,
                           'filled': False, 'extend': 'NONE', 'show_expanded': False}]}
        if kind:
            card['kind'] = kind
        if layer['visible'] and layer.get('opacity') == 0.0:
            # A mask layer of several drawings: those hidden now mask nothing.
            card['steps'][0]['hidden_masks'] = False
        return card

    def gradient_fill(self, fill, m, make):
        """A gradient fill as a group: a gradient layer masked by the area it fills. Where nothing shows through it, the
        area stays under it in its average colour (a gradient layer reaches only as far as the camera frame)."""
        stops = sorted(fill['stops'], key=lambda s: s[0])
        path = _gradient_path(_mul(m, fill['matrix']), fill['radial']) if stops else None
        if path is None:
            return None
        (x0, y0), (x1, y1), squash = path
        if len(stops) == 1:
            return None
        points, cps, out = [], [], []
        last = -1.0
        tone = self.held_tone()
        colors = [_toned(_rgba(c), tone) for _, c in stops]
        for i, (ratio, _) in enumerate(stops):
            # Two stops in one place, a hard edge: a hair apart, as a path's points are.
            t = max(ratio / 255.0, last + 1e-4)
            last = t
            p = self.doc_point((x0 + (x1 - x0) * t, y0 + (y1 - y0) * t))
            points.append({'id': i + 1, 'pos': [round(v, 6) for v in p]})
            out.append({'point': i + 1, 'color': [round(v, 4) for v in colors[i]], 'midpoint': 0.5,
                        'falloff': 'LINEAR'})
        for i, p in enumerate(points):
            def third(j):
                q = points[j]['pos'] if 0 <= j < len(points) else p['pos']
                return [round((q[a] - p['pos'][a]) / 3, 6) for a in (0, 1)]
            cps.append({'point': i, 'curvature': 0.0, 'handle_in': third(i - 1), 'handle_out': third(i + 1)})
        flags = fill['flags']
        gradient = {'type': 'RADIAL' if fill['radial'] else 'LINEAR', 'mix': 'RGB', 'squash': round(squash, 6),
                    'ends': 'REFLECT' if flags & 4 else 'REPEAT' if flags & 8 else 'EXTEND', 'stops': out}
        if fill['radial'] and abs(fill['focal']) > 2:
            self.notes.append('gradient focal point')
        area = Drawing()
        solid = all(c[3] > 0.999 for c in colors)
        make(area, _toned(_fill_color(fill, []), tone)[:3] + [1.0], 'Area')
        if area.empty():
            return None
        base = self.layer('Area', 'VECTOR', drawing=area.to_json(), visible=solid)
        top = self.layer('Gradient', 'VECTOR', gradient=gradient, masks=[self.mask_card(base)],
                         drawing={'points': points, 'curves': [{'closed': False, 'points': cps}], 'shapes': [],
                                  'next_id': len(points) + 1})
        return self.layer('Gradient Fill', 'GROUP', children=[top, base])

    def picture_fill(self, fill, m, make, loops):
        """A picture fill: its picture (repeated as far as the area goes) masked by the area it fills, or the picture
        alone where the area is the whole of it."""
        got = self.picture(fill['media'])
        if not got:
            return None
        w, h = got[1]
        a, b, c, d, tx, ty = fill['matrix']
        # The matrix takes the picture's pixels to twips.
        whole = _mul(m, (a / 20, b / 20, c / 20, d / 20, tx, ty))
        if abs(whole[0] * whole[3] - whole[1] * whole[2]) < 1e-12:
            return None
        back = _inverse(whole)
        inside = [[_apply(back, p) for p in lp] for lp in loops]
        xs = [p[0] for lp in inside for p in lp]
        ys = [p[1] for lp in inside for p in lp]
        near = 1.0
        tiles = [(0, 0)]
        if not fill.get('clipped'):
            across = range(math.floor((min(xs) + near) / w), max(math.ceil((max(xs) - near) / w), 1))
            down = range(math.floor((min(ys) + near) / h), max(math.ceil((max(ys) - near) / h), 1))
            if len(across) * len(down) > 100:
                return None
            tiles = [(i, j) for j in down for i in across] or tiles
        pictures = []
        for i, j in tiles:
            tile = Obj('CPicBitmap')
            tile.media, tile.matrix = fill['media'], (1.0, 0.0, 0.0, 1.0, i * w, j * h)
            pictures.append(self.media_layer(tile, whole, 'Picture'))
        if len(tiles) == 1 and len(inside) == 1 and max(abs(min(xs)), abs(min(ys)), abs(max(xs) - w),
                                                        abs(max(ys) - h)) < near and \
                abs(abs(_area(inside[0])) - w * h) < near * (w + h):
            return pictures[0]
        area = Drawing()
        make(area, [0.6, 0.6, 0.6, 1.0], 'Area')
        if area.empty():
            return None
        base = self.layer('Area', 'VECTOR', drawing=area.to_json(), visible=False)
        top = pictures[0] if len(pictures) == 1 else self.layer('Pictures', 'GROUP', children=pictures)
        top['masks'] = [self.mask_card(base, 'ALPHA')]
        return self.layer('Picture Fill', 'GROUP', children=[top, base])

    def add_shape(self, data, m, drawing, flush, out):
        """Shape data into the drawing being made, its gradient and picture fills as layers of their own above what
        is under them (a mask's area keeps them flat: only where it is counts)."""
        def special(fill, make, loops):
            made = None
            if fill['kind'] == 'gradient' and 'matrix' in fill:
                made = self.gradient_fill(fill, m, make)
            elif fill['kind'] == 'bitmap' and 'media' in fill:
                made = self.picture_fill(fill, m, make, loops)
            if made:
                flush('Drawing')
                out.append(made)
            return made is not None

        # A big drawing (traced ones have tens of thousands of edges) is a layer of its own, kept as the text it is in the
        # file: far smaller than its points, and shown again the same way it isn't made again.
        if len(data['edges']) > _BIG and not isinstance(self.tone, Tones) and not drawing[0].course and \
                all(f['kind'] == 'solid' for f in data['fills']):
            flush('Drawing')
            key = id(data), m, self.tone
            if key not in self.drawn:
                plain = _traced(data, m)
                if plain is not data:
                    self.notes.append('traced picture')
                add_shape_data(lambda: drawing[0], plain, m, self.k, self.notes, self.tone)
                if drawing[0].empty():
                    return
                self.drawn[key] = '%s%d' % (_KEPT, len(self.texts))
                self.texts.append(json.dumps(drawing[0].to_json(), separators=(',', ':')).encode())
                drawing[0] = Drawing()
            out.append(self.layer('Drawing', 'VECTOR', drawing=self.drawn[key]))
            return
        add_shape_data(lambda: drawing[0], data, m, self.k, self.notes, self.tone, None if self.masking else special)

    def elements(self, frame, m, depth, clock, target=None):
        """A keyframe's content as layers, top first, while `clock` (since its start) shows it: its own drawing at the
        bottom, then its objects (drawing groups, instances, bitmaps) above in order. Runs of drawings share one
        vector layer. `target`: the keyframe it tweens to."""
        out = []
        drawing = [Drawing()]

        def flush(name):
            if not drawing[0].empty():
                out.append(self.layer(name, 'VECTOR', drawing=drawing[0].to_json()))
            drawing[0] = Drawing()

        if getattr(frame, 'morph', None) and not self.still and any(e or on and n > 1 for _, n, e, on in clock):
            self.add_morph(frame, _mul(m, frame.matrix), drawing, flush, out, clock)
        else:
            self.add_shape(frame.data, _mul(m, frame.matrix), drawing, flush, out)
        self._objects(frame, frame.children, m, depth, drawing, flush, out, clock, target)
        flush('Drawing')
        out.reverse()
        return out

    def course(self, f, clock):
        """How far along a tween keyframe `f` is while `clock` shows it: [(frame, 0-1, how it gets there)]."""
        ease = self.ease_of(f, 'all')
        out = []
        for i, (t, n, e, on) in enumerate(clock):
            free = i + 1 == len(clock) or clock[i + 1][0] > t + n
            out.append((t, self.eased(ease, e / f.duration), {'interp': 'STEP'}))
            if on and e == 0 and n == f.duration and free:
                out.append((t + n, 1.0, {**self.key_timing(f, 'all'), '_': ease}))
            elif on:
                out += [(t + j, self.eased(ease, (e + j) / f.duration), {'interp': 'LINEAR'}) for j in range(1, n)]
        return [(0, out[0][1], {'interp': 'LINEAR'})] + [k for i, k in enumerate(out) if i or k[0]]

    def add_morph(self, f, m, drawing, flush, out, clock):
        """A shape tween: its outlines with each point, handle, colour and width keyed from its first shape to its
        next one."""
        course = self.course(f, clock)
        fills, lines = f.morph['fills'], f.morph['lines']

        def way(segment, side):
            """A segment's curves at one end of the tween, in document space."""
            def tr(p):
                return self.doc_point(_apply(m, (p[0] / 20.0, p[1] / 20.0)))

            at = segment['start'][side]
            here, curves = tr(at), []
            for one in segment['curves']:
                ctrl, to = one[side]
                there = tr(to)
                curves.append((here, None if one[2] else tr(ctrl), there))
                here = there
            return curves

        def color(styles, i, notes):
            return _toned(_fill_color(styles[i], notes) if 'kind' in styles[i] else _rgba(styles[i]['color']),
                          self.held_tone()) if 0 <= i < len(styles) else None

        areas, strokes = {}, []
        for s in f.morph['segments']:
            if not s['curves']:
                continue
            if max(s['fills']) >= 0:
                areas.setdefault(s['fills'], []).append(s)
            elif max(s['lines']) >= 0:
                strokes.append(s)

        def area(pair):
            def make(into, *_):
                """The area the segments with one pair of fills go round, as one shape (Even-Odd: holes are holes)."""
                ones, twos = [], []
                for s in areas[pair]:
                    a, b = way(s, 0), way(s, 1)
                    # (A loop left open is closed straight across.)
                    if math.dist(a[-1][2], a[0][0]) > 1e-6 or math.dist(b[-1][2], b[0][0]) > 1e-6:
                        a.append((a[-1][2], None, a[0][0]))
                        b.append((b[-1][2], None, b[0][0]))
                    # What is a line at one end can be a curve at the other.
                    ones.append(a)
                    twos.append(b)
                if not into.course:
                    into.course, into.end = course, Drawing()
                into.add_fill(ones[0], ones[1:], one, 'Fill %d' % (pair[0] + 1))
                into.end.add_fill(twos[0], twos[1:], two, 'Fill')

            one, two = color(fills, pair[0], self.notes), color(fills, pair[1], self.notes)
            one = one or (two[:3] + [0.0] if two else [0.0] * 4)
            two = two or one[:3] + [0.0]
            return make

        flush('Drawing')
        drawing[0] = Drawing(course)
        for pair in areas:
            first = fills[pair[0]] if 0 <= pair[0] < len(fills) else None
            if first and first['kind'] == 'gradient' and not self.masking:
                kept = len(self.notes)
                make = area(pair)
                del self.notes[kept:]
                made = self.gradient_fill(first, m, make)
                if made:
                    if not 0 <= pair[1] < len(fills) or fills[pair[1]] != first:
                        self.notes.append('gradient tween')
                    flush('Drawing')
                    drawing[0] = Drawing(course)
                    out.append(made)
                    continue
            elif first and first['kind'] == 'bitmap' and 'media' in first and not self.masking:
                kept = len(self.notes)
                make = area(pair)
                del self.notes[kept:]
                loops = [[_apply(m, (x / 20.0, y / 20.0)) for x, y in [s['start'][side]] + [c[side][1] for c in s['curves']]]
                         for s in areas[pair] for side in (0, 1)]
                made = self.picture_fill(first, m, make, loops)
                if made:
                    if not 0 <= pair[1] < len(fills) or fills[pair[1]] != first:
                        self.notes.append('gradient tween')
                    flush('Drawing')
                    drawing[0] = Drawing(course)
                    out.append(made)
                    continue
            area(pair)(drawing[0])
        for s in strokes:
            i, j = s['lines']
            one, two = color(lines, i, self.notes), color(lines, j, self.notes)
            one = one or two[:3] + [0.0]
            two = two or one[:3] + [0.0]
            widths = [max(lines[x if 0 <= x < len(lines) else y]['width'] / 20.0, 1.0) * self.k for x, y in ((i, j), (j, i))]
            a, b = way(s, 0), way(s, 1)
            closed = len(a) > 1 and math.dist(a[-1][2], a[0][0]) < 1e-6 and math.dist(b[-1][2], b[0][0]) < 1e-6
            drawing[0].add_line(a, closed, one, widths[0], 'Line %d' % (max(i, 0) + 1))
            drawing[0].end.add_line(b, closed, two, widths[1], 'Line')
        flush('Drawing')

    def _objects(self, frame, objects, m, depth, drawing, flush, out, clock, target):
        at = 0
        for el in objects:
            if el.kind == 'CPicShape':
                self.add_shape(el.data, _mul(m, el.matrix), drawing, flush, out)
                # What is in a group has its place on the frame, not in the group.
                self._objects(frame, el.children, m, depth, drawing, flush, out, clock, None)
            elif el.kind in _INSTANCES:
                flush('Drawing')
                g = self.instance([(frame, el, self.tween_end(target, at, el), clock)], m, depth, clock)
                at += 1
                if g:
                    out.append(g)
            elif el.kind == 'CPicBitmap':
                flush('Drawing')
                g = self.media_layer(el, m, 'Bitmap')
                if g:
                    out.append(g)
            elif el.kind == 'CPicText' and getattr(el, 'runs', None):
                flush('Drawing')
                out.append(self.text_layer(el, m))

    @staticmethod
    def tween_end(target, at, el):
        """The instance a tween takes instance `at` of its keyframe to, on the keyframe `target`, or None."""
        if target is None:
            return None
        later = [o for o in target.children if o.kind in _INSTANCES]
        if at < len(later) and later[at].symbol == el.symbol:
            return later[at]
        # One goes to another symbol's place too (a drawing tweened gets a symbol for each of its ends).
        return later[0] if at == 0 and len(later) == 1 and len(target.children) == 1 else None

    def font_of(self, face):
        """An .fla font (its PostScript name, "Arial-Black") as (family, weight, italic): the installed font
        that has that name, else worked out from the name ("TimesNewRomanPS-BoldMT": Times New Roman,
        bold)."""
        try:
            import _oanim
            found = _oanim.text_font_from_postscript(face)
        except (ImportError, AttributeError):
            found = None
        if found:
            return tuple(found)
        base, _, style = face.partition('-')
        for tail in ('PSMT', 'MT', 'PS'):
            if base.endswith(tail) and len(base) > len(tail):
                base = base[:-len(tail)]
        family = re.sub(r'(?<=[a-z])(?=[A-Z])', ' ', base)
        weight = 700 if 'Bold' in style else 900 if 'Black' in style else 400
        family_ok = True
        try:
            import _oanim
            family_ok = _oanim.text_font_installed(family)
        except (ImportError, AttributeError):
            pass
        if not family_ok:
            self.notes.append('font not installed')
        return family, weight, 'Italic' in style or 'Oblique' in style

    def text_layer(self, el, m):
        """A text field as a text layer: its runs' fonts, sizes and colours, aligned as in the .fla. Its
        origin is the first line's top on its left end (or middle, or right end, as aligned); a box that
        wraps starts at the box's left edge, inside the text field's 2-pixel gutter."""
        runs = []
        tone = self.held_tone()
        for r in el.runs:
            family, weight, italic = self.font_of(r['face'])
            color = [round(c, 4) for c in _toned(r['color'], tone)]
            runs.append({'text': r['text'], 'font': family, 'weight': 700 if r['bold'] else weight,
                         'italic': italic or r['italic'], 'size': round(r['size'] * self.k, 6),
                         'fill': True, 'outline': False,
                         'style': {'fill': color, 'line': color, 'line_width': 0.0}})
        align = {'center': 'CENTER', 'right': 'RIGHT', 'justify': 'JUSTIFY'}.get(el.align, 'LEFT')
        size = max(el.runs[0]['size'], 1e-3) if el.runs else 12.0
        gutter = 2.0
        inner = max(el.width - 2 * gutter, 0.0)
        across = el.left + gutter
        if not el.wraps:
            across += {'CENTER': inner / 2, 'RIGHT': inner}.get(align, 0.0)
        whole = _mul(m, el.matrix)
        (pos, rot, scale, shear), _ = self.to_layer_transform(whole)
        pos = self.doc_point(_apply(whole, (across, gutter)))
        text = {'runs': runs, 'align': align if el.wraps or align != 'JUSTIFY' else 'LEFT',
                'letter_spacing': round(el.letter_spacing / size, 6),
                # An .fla's line spacing is pixels added between lines: about that much of the font's own.
                'line_spacing': round(1.0 + el.line_spacing / (size * 1.15), 6),
                'box_width': round(inner * self.k, 6) if el.wraps else 0.0}
        first = ''.join(r['text'] for r in el.runs).split('\n')[0].strip()[:24]
        return self.layer(first or 'Text', 'TEXT', position=pos, rotation=rot, scale=scale, text=text,
                          **self.shear_of(shear))

    def instance(self, seen, m, depth, within):
        """A symbol instance over the keyframes that hold it, `seen`: (keyframe, instance, the instance it tweens to or
        None, when it shows as a clock since the keyframe's start) each. A layer with the instance's transform and
        opacity, keyed where they change, hidden while it isn't there (of the times in `within`). What is inside
        follows the symbol's own frames: a switch of its drawings, or its layers with keys of their own."""
        frame0, el, _, _ = seen[0]
        if depth > 24:
            self.notes.append('symbols nested too deep')
            return None
        page = self.symbol(el.symbol)
        if page is None:
            return None
        # The group sits on the instance's transformation point (its pivot), what is inside moved back
        # by as much, so it turns and scales about the same point it did in the .fla.
        pivot = getattr(el, 'pivot', (0.0, 0.0))
        residual = (1, 0, 0, 1, -pivot[0], -pivot[1])
        shows = [(t, n, e, on, k) for k, (_, _, _, clock) in enumerate(seen) for t, n, e, on in clock]
        shows.sort(key=lambda s: s[0])
        clock = self.symbol_clock(page, seen, shows)
        if el.kind == 'CPicSprite' and any(f.sound for l in page.children for f in l.children if f.kind == 'CPicFrame'):
            self.notes.append('movie clip sound')
        extra, tones, still = self.placed(seen, shows, m, pivot)
        blend = getattr(el, 'blend', 0)
        if blend in _BLENDS:
            extra['blend_mode'] = _BLENDS[blend]
        elif blend > 2:
            self.notes.append('blend mode')
        outer = self.tone
        if tones is None:
            still = None if still is None or still == _PLAIN else still
            self.tone = outer if still is None else outer.under(still) if isinstance(outer, Tones) else _over(still, outer)
        else:
            self.tone = outer.under(tones) if isinstance(outer, Tones) else tones.on(outer)
        name = el.name or self.symbol_name(el.symbol)
        try:
            cels = None if el.kind == 'CPicButton' else self.cels(page, clock)
            if cels:
                g = self.switch_layer(name, page, residual, depth, clock, cels)
            else:
                g = self.layer(name, 'GROUP', children=self.timeline(page, residual, depth + 1, clock))
        finally:
            self.tone = outer
        g.update(extra)
        g.update(self.visibility(shows, within))
        return g

    def symbol_clock(self, page, seen, shows):
        """When each of a symbol's frames shows: a graphic symbol's go by how its instance plays them (Single Frame
        stays on its First Frame, Loop goes round, Play Once stops on its last), in step with the timeline it is on;
        a movie clip plays on its own from when it appears, to where a script stops it; a button shows its Up frame."""
        length = max(self.symbol_length(page), 1)
        if getattr(seen[0][1], 'clip', False) and not self.still:
            hold = self.stops_at(page)
            clock = [(t, n, t - shows[0][0], True) for t, n, _, _, _ in shows]
            return _played(clock, 0, 0, length) if hold is None else _played(clock, 0, 1, hold + 1)
        clock = []
        for t, n, e, on, k in shows:
            el = seen[k][1]
            clock += _played([(t, n, e, on)], el.first, el.loop, length)
        return clock

    @staticmethod
    def stops_at(page):
        """The frame a movie clip's script stops it on, or None."""
        found = []
        for layer in page.children:
            at = 0
            for f in layer.children if layer.kind == 'CPicLayer' else []:
                if f.kind == 'CPicFrame':
                    script = re.sub(r'(?s)//[^\r\n]*|/\*.*?\*/', '', getattr(f, 'script', None) or '')
                    if re.search(r'(?<![\w.])(?:this\.)?stop\s*\(\s*\)', script):
                        found.append(at)
                    at += f.duration
        return min(found, default=None)

    def placed(self, seen, shows, m, pivot):
        """An instance's transform and opacity over the keyframes it is on, as a layer's fields and keys, and its colour
        effect: where that changes (Tones, or None), and the one it has all along (a tween can be held on its way)."""
        def values(o):
            whole = _mul(m, o.matrix)
            spot = pivot if o.symbol == seen[0][1].symbol else getattr(o, 'pivot', pivot)
            (_, rot, scale, shear), _ = self.to_layer_transform(whole)
            return {'position': self.doc_point(_apply(whole, spot)), 'rotation': rot, 'scale': scale, 'shear': shear,
                    'opacity': self.opacity_of(o), 'tone': [v for pair in _tone_of(o, None) or _PLAIN for v in pair]}

        eases = {'position': 'position', 'rotation': 'rotation', 'scale': 'scale', 'shear': 'rotation',
                 'opacity': 'color', 'tone': 'color'}
        keys = {p: [] for p in eases}
        turned = 0.0

        def put(p, frame, value, interp, ease=0):
            if p == 'tone':
                interp = {**interp, 'by': ease}
            value = [round(v, 7) for v in value] if isinstance(value, list) else round(value, 7)
            # (A tween that got there already has its key.)
            if not keys[p] or keys[p][-1]['frame'] != frame:
                keys[p].append({**self.key(frame, value, 'LINEAR'), **interp})

        hold, even = {'interp': 'STEP'}, {'interp': 'LINEAR'}
        for i, (t, n, e, on, k) in enumerate(shows):
            f, o, to, _ = seen[k]
            now = values(o)
            # Turned as many whole turns as it had come to.
            now['rotation'] += 360 * round((turned - now['rotation']) / 360) if keys['rotation'] else 0
            if to is None and getattr(f, 'motion', None) and f.duration > 1:
                turned = self.moved(f, o, m, (t, n, e, on), now, put)
                continue
            if to is None:
                for p, v in now.items():
                    put(p, t, v, hold)
                turned = now['rotation']
                continue
            then = values(to)
            # Clockwise is down in degrees here.
            then['rotation'] = now['rotation'] - self.turned(f, now['rotation'] - then['rotation'])
            path = self.guided(f, now['position'], then['position'], m)
            after = shows[i + 1] if i + 1 < len(shows) else None
            whole = on and e == 0 and n == f.duration and (
                after is None or after[0] > t + n or (after[4] == k + 1 and after[2] == 0))

            def at(p, u):
                if p == 'position' and path:
                    return path(self.eased(self.ease_of(f, p), u))
                u = self.eased(self.ease_of(f, eases[p]), u)
                a, b = now[p], then[p]
                return [x + (y - x) * u for x, y in zip(a, b)] if isinstance(a, list) else a + (b - a) * u

            for p in eases:
                bent = p == 'position' and path
                if whole and not bent:
                    put(p, t, now[p], hold)
                    if now[p] != then[p]:
                        put(p, t + n, then[p], self.key_timing(f, eases[p]), self.ease_of(f, eases[p]))
                    continue
                for j in range(n if on and (bent or now[p] != then[p]) else 1):
                    put(p, t + j, at(p, (e + j) / f.duration), even if j else hold)
                if whole:
                    put(p, t + n, at(p, 1.0), even)
            turned = then['rotation'] if whole else at('rotation', (e + (n - 1 if on else 0)) / f.duration)
        out, tones, still = {}, None, None
        for p, track in keys.items():
            first = track[0]['value']
            if p == 'tone':
                if any(k['value'] != first for k in track):
                    track = self.dedupe([{**track[0], 'frame': 0, 'interp': 'LINEAR'}] + track)
                    tones = Tones([(k['frame'], tuple(zip(k['value'][::2], k['value'][1::2])),
                                    {a: b for a, b in k.items() if a not in ('frame', 'value', 'by')}, k['by'])
                                   for i, k in enumerate(track) if not i or k['value'] != track[i - 1]['value'] or
                                   k['interp'] != 'STEP' or i + 1 < len(track) and track[i + 1]['interp'] != 'STEP'])
                else:
                    still = tuple(zip(first[::2], first[1::2]))
                continue
            if p == 'shear':
                out.update(self.shear_of(first))
            elif p != 'opacity' or first != 1.0:
                out[p] = first
            if any(k['value'] != first for k in track):
                # Nothing said twice: a key that holds what the one before it did, where the next jumps too.
                kept = [k for i, k in enumerate(track) if k['value'] != (track[i - 1]['value'] if i else first) or
                        k['interp'] != 'STEP' or i + 1 < len(track) and track[i + 1]['interp'] != 'STEP']
                out[p + '_keys'] = self.dedupe([self.key(0, first, 'LINEAR')] + kept)
        # A tween goes straight, however it is eased (one along a guide has a key a frame): no key's path bends on to the next.
        for k in out.get('position_keys', ()):
            k['use_handles'] = False
        return out, tones, still

    def moved(self, f, o, m, show, now, put):
        """The keys of a motion tween that keeps each property's own (tween 3), `now` as it starts, while `show` shows
        it. Returns how far it has turned at the end."""
        t, n, e, on = show
        tracks, stops = self.motion_of(f)
        x0, y0 = o.pivot if hasattr(o, 'pivot') else (0.0, 0.0)
        px, py = _apply(o.matrix, (x0, y0))
        a, b, c, d = o.matrix[:4]
        flip = -1 if m[0] * m[3] - m[1] * m[2] < 0 else 1

        def at(j):
            def by(name, start):
                got = tracks.get(name)
                return got(j) if got else start

            turn = by('Rotation_Z', 0.0) - (tracks['Rotation_Z'](0) if 'Rotation_Z' in tracks else 0.0)
            wide, tall = (by(k, 1.0) / (tracks[k](0) or 1.0 if k in tracks else 1.0) for k in ('Scale_X', 'Scale_Y'))
            kx, ky = (math.radians(by(k, 0.0) - (tracks[k](0) if k in tracks else 0.0)) for k in ('Skew_X', 'Skew_Y'))
            # Its size and lean in its own space, then turned where it stands.
            sa, sb = math.cos(ky) * wide, math.sin(ky) * wide
            sc, sd = -math.sin(kx) * tall, math.cos(kx) * tall
            la, lb, lc, ld = a * sa + c * sb, b * sa + d * sb, a * sc + c * sd, b * sc + d * sd
            (_, rot, scale, shear), _ = self.to_layer_transform(_mul(m, (la, lb, lc, ld, 0.0, 0.0)))
            turn *= -flip
            rot += turn
            spot = (px + by('Motion_X', 0.0), py + by('Motion_Y', 0.0))
            return {'position': self.doc_point(_apply(m, spot)), 'rotation': rot, 'scale': scale, 'shear': shear,
                    'opacity': by('Alpha_Amount', now['opacity'] * 100.0) / 100.0, 'tone': now['tone']}

        shift = now['rotation'] - at(0)['rotation']
        # The keyframes its properties have, where it goes evenly between them; else a key a frame.
        frames = range(n if on else 1) if stops is None or not on else \
            [0] + [s - e for s in stops if 0 < s - e < n]
        for j in frames:
            v = at(e + j)
            v['rotation'] += shift
            for p, value in v.items():
                put(p, t + j, value, {'interp': 'LINEAR' if j else 'STEP'})
        return at(e + (n - 1 if on else 0))['rotation'] + shift

    def motion_of(self, f):
        """What a motion tween's properties are on each frame of it, {name: at(frame)}, and the frames they have
        keyframes on, or None where one doesn't go evenly between them."""
        if isinstance(f.motion, tuple):
            return f.motion
        tracks, stops, even = {}, set(), True
        last = max(f.duration - 1, 1)
        try:
            root = ElementTree.fromstring(f.motion)
        except ElementTree.ParseError:
            root = ElementTree.Element('none')
        for el in root.iter():
            el.tag = el.tag.rsplit('}', 1)[-1]
        ease = 0.0
        for el in root:
            if el.tag == 'TimeMap':
                ease = float(el.get('strength') or 0)

        for prop in root.iter('Property'):
            def pair(k, name):
                return float((k.get(name) or k.get('anchor') or '0,0').split(',')[-1])

            keys = sorted((float(k.get('timevalue') or 0) / 1000.0, pair(k, 'previous'), pair(k, 'anchor'),
                           pair(k, 'next')) for k in prop.iter('Keyframe'))
            if not keys:
                continue
            own = 0.0 if prop.get('ignoreTimeMap') == '1' else ease
            if max(k[2] for k in keys) - min(k[2] for k in keys) > 1e-6:
                stops |= {round(k[0]) for k in keys}
                even = even and not own and all(
                    abs(a[3] - a[2]) + abs(b[1] - b[2]) < 1e-6 for a, b in zip(keys, keys[1:]))

            def at(frame, keys=keys, own=own):
                frame = self.eased(own, min(max(frame / last, 0.0), 1.0)) * last if own else frame
                i = bisect.bisect_right([k[0] for k in keys], frame) - 1
                if i < 0 or i + 1 == len(keys):
                    return keys[max(i, 0)][2]
                a, b = keys[i], keys[i + 1]
                u = (frame - a[0]) / (b[0] - a[0])
                if a[3] == a[2] and b[1] == b[2]:
                    return a[2] + (b[2] - a[2]) * u
                v = 1 - u
                return v * v * v * a[2] + 3 * v * v * u * a[3] + 3 * v * u * u * b[1] + u * u * u * b[2]

            tracks[prop.get('id')] = at
            if prop.get('id') not in ('Motion_X', 'Motion_Y', 'Rotation_Z', 'Scale_X', 'Scale_Y', 'Skew_X', 'Skew_Y',
                                      'Alpha_Amount') and len({k[2] for k in keys}) > 1:
                self.notes.append('tween effect')
        f.motion = (tracks, sorted(stops) if even else None)
        return f.motion

    def guided(self, f, a, b, m):
        """The way a tween's position goes along its motion guide from `a` to `b` (document units), as a function of
        how far along it is (0-1), or None where it goes straight."""
        ways = []
        for run in getattr(f, 'guide', None) or ():
            way = [self.doc_point(_apply(m, p)) for p in run]
            near = []
            for spot in (a, b):
                # The nearest place on it, as how far along: (how far off, how far along).
                best, gone = (math.inf, 0.0), 0.0
                for (x0, y0), (x1, y1) in zip(way, way[1:]):
                    dx, dy = x1 - x0, y1 - y0
                    long = math.hypot(dx, dy)
                    u = min(1.0, max(0.0, ((spot[0] - x0) * dx + (spot[1] - y0) * dy) / (long * long))) if long else 0.0
                    off = math.hypot(x0 + dx * u - spot[0], y0 + dy * u - spot[1])
                    if off < best[0]:
                        best = (off, gone + long * u)
                    gone += long
                near.append(best)
            ways.append((near[0][0] + near[1][0], near, way))
        if not ways:
            return None
        off, near, way = min(ways, key=lambda w: w[0])
        # (Only what sits on the guide follows it: a few pixels off at most.)
        if max(near[0][0], near[1][0]) > 8 * self.k:
            return None

        def along(u):
            left = near[0][1] + (near[1][1] - near[0][1]) * u
            for (x0, y0), (x1, y1) in zip(way, way[1:]):
                long = math.hypot(x1 - x0, y1 - y0)
                if left <= long or (x1, y1) == tuple(way[-1]):
                    s = min(1.0, max(0.0, left / long)) if long else 0.0
                    return [x0 + (x1 - x0) * s, y0 + (y1 - y0) * s]
                left -= long
            return list(way[-1])
        return along

    @staticmethod
    def guide_paths(layer, at):
        """The lines drawn on the motion guide above `layer`, on its frame `at`, each as points along it (pixels)."""
        guide = getattr(layer, 'parent', None)
        if guide is None or guide.mode != 1:
            return None
        start = 0
        for f in guide.children:
            if f.kind != 'CPicFrame':
                continue
            if start <= at < start + f.duration:
                break
            start += f.duration
        else:
            return None
        out = []

        def look(data, m, children):
            units = data.get('units', UNITS)
            for run, closed in _runs([(a, c, b) for a, c, b, _, _, line in data['edges'] if line]):
                pts = _flatten(run, 16)
                out.append([_apply(m, (x / units, y / units)) for x, y in pts + ([pts[0]] if closed else [run[-1][2]])])
            for o in children:
                if o.kind == 'CPicShape':
                    look(o.data, o.matrix, o.children)

        look(f.data, f.matrix, f.children)
        return out

    @staticmethod
    def visibility(clock, within):
        """A layer's visibility keys to show only while `clock` does, where that isn't all of the times in `within`."""
        mine, around = _times(clock), _times(within)
        if mine == around:
            return {}
        keys = [{'frame': 0, 'value': 1.0 if mine[0][0] <= around[0][0] else 0.0, 'interp': 'STEP'}]
        for a, b in mine:
            for frame, value in ((a, 1.0), (b, 0.0)):
                # (Nothing to hide from after the last time it could show.)
                if keys[-1]['value'] != value and (value or b < around[-1][1]):
                    keys.append({'frame': frame, 'value': value, 'interp': 'STEP'})
        if len(keys) == 1:
            return {}
        return {'visible': keys[0]['value'] > 0, 'visible_keys': keys}

    # --- Symbols that swap drawings: switch layers -------------------------------------------------------

    def moves(self, page):
        """Whether a symbol's frames move what is on them (a tween, or an instance over several keyframes), rather than
        each being a drawing of its own."""
        if not hasattr(page, 'moving'):
            page.moving = False
            for layer in page.children:
                frames = [f for f in layer.children if f.kind == 'CPicFrame'] if layer.kind == 'CPicLayer' else []
                if any(f.tween and f.duration > 1 and not self.blank(f) for f in frames) or \
                        any(self.goes_on(a, b) for a, b in zip(frames, frames[1:])):
                    page.moving = True
        return page.moving

    def cels(self, page, clock):
        """The drawings a symbol swaps between, as (first frame, one past its last), where it is to be a switch: it has
        two or more, and what moves on them doesn't play across them. None where it isn't."""
        if self.still:
            return None
        cuts = {0}
        length = self.symbol_length(page)
        for layer in page.children:
            if layer.kind == 'CPicLayer' and layer.mode != 3:
                at = 0
                for f in layer.children:
                    if f.kind == 'CPicFrame':
                        cuts.add(at)
                        # Picks from inside a tween are drawings of their own.
                        if f.tween and not self.blank(f):
                            for _, _, s, on in clock:
                                if not on and at < s < at + f.duration:
                                    cuts |= {s, s + 1}
                        at += f.duration
                cuts.add(at)
        cuts = sorted(c for c in cuts if c <= length)
        if not cuts or cuts[-1] != length:
            cuts.append(length)
        cels = list(zip(cuts, cuts[1:]))
        if len(cels) < 2:
            return None
        if self.moves(page) and any(on and len(_split([(t, n, s, on)], cels)) > 1 for t, n, s, on in clock):
            return None
        return cels

    def weight(self, page):
        """About how much there is in a symbol, all its frames together: its edges, and each layer it would make as
        much as 40."""
        if not hasattr(page, 'edges_in'):
            page.edges_in = 0

            def count(objects):
                n = 0
                for o in objects:
                    n += len(o.data['edges']) if getattr(o, 'data', None) else 40
                    if o.kind in _INSTANCES:
                        inner = self.symbol(o.symbol)
                        n += self.weight(inner) / max(self.symbol_length(inner), 1) if inner is not None else 0
                    elif o.kind == 'CPicShape':
                        n += count(o.children)
                return n

            page.edges_in = sum(40 + len(f.data['edges']) + count(f.children) for l in page.children if
                                l.kind == 'CPicLayer' for f in l.children if f.kind == 'CPicFrame')
        return page.edges_in

    def switch_layer(self, name, page, m, depth, clock, cels):
        """A symbol that swaps drawings as a switch: a child for each drawing, picked when the .fla shows it. The ones
        it never shows are there to pick too, as long as there is room (_SPARE)."""
        shows = _split(clock, cels)
        used = {k for _, _, _, _, k in shows}
        spare = [k for k in range(len(cels)) if k not in used]
        if spare:
            weight = self.weight(page) * len(spare) / len(cels)
            if weight > self.room or len(spare) > 400:
                self.notes.append('drawings not shown')
                spare = []
            else:
                self.room -= weight
        labels = {}
        for layer in page.children:
            at = 0
            for f in layer.children if layer.kind == 'CPicLayer' else []:
                if f.kind == 'CPicFrame':
                    if f.label:
                        labels.setdefault(at, f.label)
                    at += f.duration
        ids, names, children = {}, set(), []
        for k, (a, b) in enumerate(cels):
            if k not in used and k not in spare:
                continue
            if k in used:
                layers = self.timeline(page, m, depth + 1, [s[:4] for s in shows if s[4] == k])
            else:
                self.still += 1
                try:
                    layers = self.timeline(page, m, depth + 1, [(1, 1, a, False)])
                finally:
                    self.still -= 1
            if not layers:
                continue
            title = base = labels.get(a) or 'Frame %d' % (a + 1)
            n = 1
            while title in names:
                n += 1
                title = '%s (%d)' % (base, n)
            names.add(title)
            if len(layers) == 1 and 'visible_keys' not in layers[0] and layers[0]['visible']:
                child = layers[0]
                child['name'] = title
            else:
                child = self.layer(title, 'GROUP', children=layers)
            ids[k] = child['id']
            children.append(child)
        keys = []
        for t, _, _, _, k in shows:
            if not keys or keys[-1]['value'] != ids.get(k, 0):
                keys.append(self.key(t, ids.get(k, 0), 'STEP'))
        # (Each instance shows its own drawing: switches of one name aren't linked.)
        extra = {'switch': keys[0]['value'], 'link_same_named': False}
        if len(keys) > 1:
            extra['switch_keys'] = self.dedupe([self.key(0, keys[0]['value'], 'STEP')] + keys)
        return self.layer(name, 'SWITCH', children=children, **extra)

    @staticmethod
    def opacity_of(el):
        """An instance's opacity: its colour effect's alpha (one with something added goes on each colour, _tone_of)."""
        alpha = el.color[0][0] / 256.0 if el.effect != 0 and not el.color[0][1] else 1.0
        return 1.0 if alpha >= 0.999 else round(max(0.0, alpha), 4)

    @staticmethod
    def turned(f, by):
        """How far a tween turns, in degrees clockwise, from one keyframe to the next, `by` apart: the shorter way
        round, or the way its Rotate says and as many whole turns more."""
        if not f.spin:
            while by > 180:
                by -= 360
            while by < -180:
                by += 360
            return by
        way = by * f.spin % 360
        if way > 360 - 1e-3:
            # Nothing between them but rounding.
            way = 0.0
        return f.spin * (way + 360 * f.turns)

    @staticmethod
    def ease_of(f, prop):
        """How a tween eases one property: a number (-100 slowing away from the start to 100 slowing into the end),
        or a custom curve's points as (x, y) of the handle before, the point and the handle after."""
        return f.custom_ease.get(prop, f.custom_ease.get('all', f.ease))

    def key_timing(self, f, prop):
        """The interpolation of the key a tween arrives at, for one property."""
        ease = self.ease_of(f, prop)
        if isinstance(ease, (int, float)):
            e = max(-1.0, min(1.0, ease / 100.0))
            if e == 0:
                return {'interp': 'LINEAR'}
            if abs(e) == 1:
                return {'interp': 'EASE_IN' if e > 0 else 'EASE_OUT', 'ease': 'QUAD'}
            # t + e t (1 - t), exactly, as a cubic curve.
            return {'interp': 'BEZIER', 'bezier': [1 / 3, (1 + e) / 3, 2 / 3, (2 + e) / 3]}
        first, last = ease[0], ease[-1]
        if max(abs(first[2]), abs(first[3]), abs(last[2] - 1), abs(last[3] - 1)) > 1e-4 or \
                any(b[2] <= a[2] for a, b in zip(ease, ease[1:])):
            self.ease_note(f)
            return {'interp': 'LINEAR'}
        if len(ease) == 2:
            handles = [first[4], first[5], last[0], last[1]]
            if all(0 <= x <= 1 for x in handles[0::2]) and all(-2 <= y <= 3 for y in handles[1::2]):
                return {'interp': 'BEZIER', 'bezier': handles}
        # Handles that reach past each other are shortened there.
        if any(a[4] < a[2] or b[0] > b[2] or a[4] - b[0] > 1e-6 for a, b in zip(ease, ease[1:])):
            self.ease_note(f)
        points = []
        for i, (ix, iy, x, y, ox, oy) in enumerate(ease):
            into = [ix - x, iy - y] if i > 0 else [0.0, 0.0]
            out = [ox - x, oy - y] if i + 1 < len(ease) else [0.0, 0.0]
            points.append([x, y] + into + out + [0])
        return {'interp': 'CUSTOM', 'timing': points}

    def ease_note(self, f):
        """Says once for each tween that its ease isn't carried over exactly."""
        if not getattr(f, 'ease_noted', False):
            f.ease_noted = True
            self.notes.append('tween ease')

    def key(self, frame, value, interp):
        return {'frame': frame, 'value': value, 'interp': interp}

    def dedupe(self, keys):
        out = []
        for k in keys:
            if out and out[-1]['frame'] == k['frame']:
                out[-1] = k
            else:
                out.append(k)
        return out

    def layer_tree(self, page):
        """The page's layers, top first, as (layer, children) with folders holding theirs."""
        order = [c for c in page.children if c.kind == 'CPicLayer']
        roots, kids = [], {}

        def folder_of(layer):
            parent = getattr(layer, 'parent', None)
            if parent is not None and parent.mode == 4:
                return folder_of(parent)
            return parent if parent is not None and parent.mode == 3 else None

        def place(layer):
            folder = folder_of(layer)
            bucket = roots if folder is None else kids.setdefault(id(folder), [])
            if layer not in bucket:
                bucket.append(layer)
            # A mask layer (stored only as its masked layers' parent) sits just above them.
            parent = getattr(layer, 'parent', None)
            if parent is not None and parent.mode == 4:
                place(parent)
            if folder is not None:
                place(folder)

        for layer in order:
            place(layer)
        # Stored bottom first (as fla-viewer found too); Open Animate lists them top first.
        roots.reverse()
        for v in kids.values():
            v.reverse()
        return roots, kids

    def timeline(self, page, m, depth, clock, main=False):
        """A timeline's layers while `clock` shows it, top first."""
        roots, kids = self.layer_tree(page)
        ids = {}

        def build(layer):
            if layer.mode == 3:
                children = [x for x in (build(c) for c in kids.get(id(layer), [])) if x]
                if not children:
                    return None
                return self.layer(layer.name or 'Folder', 'GROUP', children=children, expanded=True)
            frames = [f for f in layer.children if f.kind == 'CPicFrame']
            if not frames:
                return None
            starts, t = [], 0
            for f in frames:
                starts.append(t)
                t += f.duration
            masking = self.masking
            self.masking = masking or layer.mode == 4
            try:
                content = self.keyframes(layer, frames, starts, m, depth, clock)
            finally:
                self.masking = masking
            return finished(layer, content)

        def changes(j):
            """Whether layers come and go in `j`, or it does."""
            return 'visible_keys' in j or 'switch_keys' in j or any(map(changes, j.get('children', ())))

        def finished(layer, content):
            def keep(j):
                ids[id(layer)] = j
                return j

            if not content:
                return None
            # An .fla layer's eye hides it only while drawing: published, every layer but the guides
            # shows (Include Hidden Layers, on by default). Sheets keep the art hidden under visible
            # guide copies of it, so a hidden layer comes in shown and only a hidden guide stays hidden.
            # Guides show on the .fla's stage, inside symbols too, and are left out only when published:
            # some sheets draw a part only on one (the front jaw's Line Reserve), so a guide comes in
            # shown in the viewport but not rendered.
            extra = {}
            if layer.mode == 1:
                extra['render_visible'] = False
                if layer.hidden:
                    extra['visible'] = False
            elif layer.mode == 4:
                # A mask never shows itself, with nothing under it to mask either. One of several drawings masks with
                # the one that shows (mask_card), so it isn't hidden, only clear.
                if any(map(changes, content)):
                    return keep(self.layer(layer.name or 'Layer', 'GROUP', children=content, opacity=0.0))
                extra['visible'] = False
            if len(content) == 1 and not main and not ('visible_keys' in content[0] and 'visible' in extra):
                j = content[0]
                j['name'] = layer.name or j['name']
                j.update(extra)
            else:
                j = self.layer(layer.name or 'Layer', 'GROUP', children=content, **extra)
            return keep(j)

        out = [x for x in (build(layer) for layer in roots) if x]
        # Masks: a mask layer's shapes show what's under them in the layers it masks.
        for layer in [c for c in page.children if c.kind == 'CPicLayer']:
            parent = getattr(layer, 'parent', None)
            if parent is not None and parent.mode == 4 and id(layer) in ids and id(parent) in ids:
                mask = ids[id(parent)]
                ids[id(layer)].setdefault('masks', []).append(self.mask_card(mask))
        return out

    @staticmethod
    def eased(ease, t):
        """How far a tween with `ease` (ease_of) has gone at `t` (0-1) of its time."""
        if isinstance(ease, (int, float)):
            return t + ease / 100.0 * t * (1 - t)
        for a, b in zip(ease, ease[1:]):
            if a[2] <= t <= b[2] and b[2] > a[2]:
                def at(i, u):
                    v = 1 - u
                    return v * v * v * a[2 + i] + 3 * v * v * u * a[4 + i] + 3 * v * u * u * b[i] + u * u * u * b[2 + i]
                lo, hi = 0.0, 1.0
                for _ in range(40):
                    mid = (lo + hi) / 2
                    if at(0, mid) < t:
                        lo = mid
                    else:
                        hi = mid
                return at(1, (lo + hi) / 2)
        return t

    @staticmethod
    def blank(f):
        return not f.children and not f.data['edges']

    def plain(self, number):
        """Whether everything in a symbol is lines and even fills, whose colours can be keyed."""
        page = self.symbol(number)
        if page is None:
            return True
        if not hasattr(page, 'plain'):
            page.plain = True

            def look(objects):
                return all(o.kind not in ('CPicBitmap', 'CPicText') and
                           (o.kind not in _INSTANCES or self.plain(o.symbol)) and
                           all(s['kind'] == 'solid' for s in (getattr(o, 'data', None) or {'fills': ()})['fills']) and
                           look(o.children) for o in objects)

            page.plain = all(look(l.children) for l in page.children if l.kind == 'CPicLayer')
        return page.plain

    def goes_on(self, a, b):
        """Whether keyframe `b` holds the same instances as `a`, before it, so one layer each can go on through both."""
        for f in (a, b):
            if not f.children or f.data['edges'] or any(o.kind not in _INSTANCES for o in f.children):
                return False
        if len(a.children) != len(b.children):
            return False
        for x, y in zip(a.children, b.children):
            px, py = getattr(x, 'pivot', (0.0, 0.0)), getattr(y, 'pivot', (0.0, 0.0))
            if x.symbol != y.symbol or x.kind != y.kind or getattr(x, 'blend', 0) != getattr(y, 'blend', 0) or \
                    x.name != y.name or getattr(x, 'clip', False) != getattr(y, 'clip', False):
                return False
            if (a.tween == 1 or b.tween == 1) and max(abs(px[0] - py[0]), abs(px[1] - py[1])) > 0.05:
                return False
            # (A gradient or a picture can't be keyed: it changes from one keyframe to the next as another copy.)
            if _tone_of(x, None) != _tone_of(y, None) and not self.plain(x.symbol):
                return False
        return True

    def keyframes(self, layer, frames, starts, m, depth, clock):
        """A layer's keyframes while `clock` shows its timeline: instances that go on from one keyframe to the next are
        a layer each, keyed; anything else is shown from its keyframe until the next (the last until the layer ends,
        which can be before the timeline does)."""
        content = []
        runs = []
        for i, f in enumerate(frames):
            when = _cut(clock, starts[i], starts[i] + f.duration)
            if not when or self.blank(f):
                continue
            target = frames[i + 1] if f.tween == 1 and i + 1 < len(frames) else None
            f.guide = self.guide_paths(layer, starts[i]) if target else None
            if runs and runs[-1][-1][0] == i - 1 and self.goes_on(frames[i - 1], f):
                runs[-1].append((i, f, when, target))
            else:
                runs.append([(i, f, when, target)])
        for run in runs:
            i, f, when, target = run[0]
            if any(g.tween == 2 and not getattr(g, 'morph', None) and (n > 1 and on or e)
                   for _, g, c, _ in run for _, n, e, on in c):
                self.notes.append('shape tween')
            if len(run) > 1 or all(o.kind in _INSTANCES for o in f.children) and f.children and not f.data['edges']:
                layers = [self.instance([(g, g.children[j], self.tween_end(to, j, g.children[j]), c)
                                         for _, g, c, to in run], m, depth, clock) for j in range(len(f.children))]
                content.extend(x for x in reversed(layers) if x)
                continue
            layers = self.elements(f, m, depth, when, target)
            hides = self.visibility(when, clock)
            if not layers or not hides:
                content.extend(layers)
                continue
            title = f.label or 'Frame %d' % (starts[i] + 1)
            if len(layers) == 1 and 'visible_keys' not in layers[0] and layers[0]['type'] == 'VECTOR':
                g = layers[0]
                g['name'] = title
            else:
                g = self.layer(title, 'GROUP', children=layers)
            g.update(hides)
            content.append(g)
        return content

    def convert(self):
        pages = sorted((n for n in self.cf.streams if n.split(' ')[0] in ('Page', 'P')),
                       key=lambda n: int(n.split(' ')[1]))
        if not pages:
            raise Fail('no scene in the file')
        # Scenes play in the order the document lists them, which can be another than the one they were made in.
        listed = list(self.info['names'])
        pages.sort(key=lambda p: listed.index(p) if p in listed else len(listed))
        return self.scenes([read_timeline(self.cf.read(p), self.notes) for p in pages],
                           [self.info['names'].get(p) for p in pages])

    def scenes(self, pages, names):
        """Every scene's layers, one scene after another on the timeline, each in a group where there are several."""
        lengths = [max(self.symbol_length(page), 1) for page in pages]
        self.length = sum(lengths)
        self.masking, self.still, self.room = False, 0, _SPARE
        root = (1, 0, 0, 1, -self.info['width'] / 2, -self.info['height'] / 2)
        if len(pages) == 1:
            return self.timeline(pages[0], root, 0, [(1, self.length, 0, True)], main=True) + self.sound_layers(pages[0])
        out, sounds, start = [], [], 1
        everything = [(1, self.length, 0, True)]
        for i, (page, name, length) in enumerate(zip(pages, names, lengths)):
            clock = [(start, length, 0, True)]
            layers = self.timeline(page, root, 0, clock, main=True)
            if layers:
                out.append(self.layer(name or 'Scene %d' % (i + 1), 'GROUP', children=layers,
                                      **self.visibility(clock, everything)))
            sounds += self.sound_layers(page, start - 1)
            start += length
        return out + sounds

    def report(self):
        counts = {}
        for n in self.notes:
            counts[n] = counts.get(n, 0) + 1
        return counts


_SAYS = {
    'gradient': 'gradients on lines, on masks and with only one colour came in as their average colour',
    'gradient focal point': 'gradients whose highlight is off their middle came in with it in the middle',
    'bitmap fill': 'picture fills with no picture in the file, or repeated more than 100 times, came in grey',
    'font not installed': 'text in fonts that are not installed shows in another font',
    'shape tween': 'shape tweens hold their first shape',
    'gradient tween': 'gradients and pictures in shape tweens stay as they start while the shape goes on',
    'tween effect': 'filters and colour effects in motion tweens hold their first look',
    'tween ease': 'custom tween eases with no exact match here came in close to them, or even',
    'drawings not shown': 'symbols with very many drawings came in with only the ones that are shown',
    'tint tween': 'a tint or brightness that changes along a tween stays as it starts',
    'tinted photo': 'photos (JPEG) inside a tinted symbol came in without its tint',
    'filters': 'filters (shadows, blurs, glows and the like) were left out',
    'blend mode': 'the Layer, Invert, Alpha and Erase blend modes came in as Normal',
    'missing sound': 'sounds that are not in the file were left out',
    'unknown sound format': 'sounds in a format that could not be read were left out',
    'sound envelope': 'sounds that fade or play more on one side play at their loudest throughout',
    'sound loop end': 'sounds that repeat a part of an MP3 repeat all of it to its end',
    'movie clip sound': 'sounds inside movie clips were left out',
    'video': 'videos were left out',
    'compiled clip': 'compiled clips and components were left out',
    'missing bitmap': 'pictures that are not in the file were left out',
    'unknown bitmap format': 'pictures in a format that could not be read were left out',
    'symbols nested too deep': 'symbols nested too deep inside each other were left out',
    'stroke style (dashed, dotted, ...) drawn solid': 'dashed, dotted and other line styles came in solid',
    'traced picture': 'pictures traced to thousands of tiny shapes came in as one shape for each color, without detail under a pixel',
    'line ends': 'flat and square line ends, and sharp corners on thick lines, came in round',
    'motion tween (Animate style) shown at its keyframes': 'motion tweens that are not classic ones show at their '
                                                           'keyframes only',
}


def convert(fla_path, oanim_path, template=None, compress=True):
    """_convert without Python's searches for loops of objects on the way: with millions of points they took a third
    of the time, and nothing it makes needs them."""
    was = gc.isenabled()
    gc.disable()
    try:
        return _convert(fla_path, oanim_path, compress)
    finally:
        if was:
            gc.enable()


def _convert(fla_path, oanim_path, compress):
    """Writes `fla_path` as the .oanim `oanim_path` (`compress` off: stored as it is, for a file opened at once
    and thrown away). Returns {"layers", "frames", "notes": [sentences]}."""
    from . import io_xfl
    # From CS5 on, .fla files are XFL: a zip of XML, or an .xfl project folder.
    c = io_xfl.XflConverter(fla_path) if io_xfl.is_xfl(fla_path) else Converter(fla_path)
    layers = c.convert()
    info = c.info
    bg = [round(v / 255.0, 4) for v in info['background']]
    doc = {'name': c.name, 'frame_start': 1, 'frame_end': max(1, c.length), 'frame_current': 1, 'fps': info['fps'],
           'width': info['width'], 'height': info['height'], 'resolution_linked': False,
           'resolution_aspect': round(info['width'] / info['height'], 6), 'background': bg,
           'layers': layers, 'next_layer_id': c.next_id, 'active_layer': layers[0]['id'] if layers else 0,
           'camera': {'position': [0.0, 0.0], 'roll': 0.0, 'zoom': 1.0, 'selected': False, 'passepartout': 0.6,
                      'keys': {}}}
    root = {'format': 'OpenAnimate', 'version': 4, 'document': doc}
    with zipfile.ZipFile(oanim_path, 'w', zipfile.ZIP_DEFLATED if compress else zipfile.ZIP_STORED) as z:
        # The big drawings go in where they are named, from the text they were kept as.
        parts = re.split(r'"%s(\d+)"' % re.escape(json.dumps(_KEPT)[1:-1]), json.dumps(root, separators=(',', ':')))
        parts = [c.texts[int(part)] if i % 2 else part.encode() for i, part in enumerate(parts)]
        about = zipfile.ZipInfo('document.json', time.localtime()[:6])
        about.compress_type, about.file_size = z.compression, sum(len(part) for part in parts)
        with z.open(about, 'w') as f:
            for part in parts:
                f.write(part)
        for pack_id, (name, data) in c.packed.items():
            z.writestr('media/%s/%s' % (pack_id, name), data, compress_type=zipfile.ZIP_STORED)
    notes = []
    for key, n in sorted(c.report().items()):
        if key in _SAYS:
            notes.append('%s (%d)' % (_SAYS[key], n))
        elif key.startswith(('unreadable symbol', 'part unreadable')):
            notes.append(key)
    def count(ls):
        return sum(1 + count(l.get('children', [])) for l in ls)
    return {'layers': count(layers), 'frames': c.length, 'notes': notes}
