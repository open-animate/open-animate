"""Opening a binary .fla (the older, pre-XFL format): a small one is built here, a compound file with
a Contents stream (stage, background, frame rate, library) and a scene whose layer's keyframe has a red square
and an instance (scaled 2x) of a symbol holding a blue square. Opening it makes an untitled document of the
same size and rate, a layer for each .fla layer, fills rebuilt from the file's edges and the instance a group.

Run with:  OpenAnimate --background --python tests/test_fla_import.py
"""

import faulthandler
import sys
import math
import pathlib
import struct
import subprocess
import tempfile
import zlib

import oanim

W, H, FPS = 640, 480, 12.0
INT_MIN = -2 ** 31


def u8(v): return struct.pack('<B', v)
def u16(v): return struct.pack('<H', v)
def u32(v): return struct.pack('<I', v)
def s32(v): return struct.pack('<i', v)


def cstring(text):
    data = text.encode('utf-16le')
    return b'\xff\xfe\xff' + u8(len(text)) + data


def new_class(name):
    return b'\xff\xff' + u16(1) + u16(len(name)) + name.encode('ascii')


def base(children=b''):
    """CPicObj: schema 4, flags, children, null tag, an unset point and two flags."""
    return u8(4) + u8(0) + children + u16(0) + s32(INT_MIN) + s32(INT_MIN) + u8(0) + u8(0)


def matrix(a=1.0, d=1.0, tx=0.0, ty=0.0):
    return s32(round(a * 65536)) + s32(0) + s32(0) + s32(round(d * 65536)) + s32(round(tx * 20)) + s32(round(ty * 20))


def square(x, y, size, rgba):
    """Shape data: one fill, a square drawn with straight edges (edge units 1/5120 px)."""
    k = 5120
    out = u8(5) + u32(4) + u16(1) + bytes(rgba) + u8(0) + u8(0) + u16(0)
    # First edge: a move to the corner, a style change (line 0, fills 0 and 1), then along the top.
    out += u8(0x40 | 2 | (2 << 4)) + u16(0) + u16(0) + u16(1) + s32(x * k) + s32(y * k) + s32(size * k) + s32(0)
    for dx, dy in ((0, size), (-size, 0), (0, -size)):
        out += u8(2 << 4) + s32(dx * k) + s32(dy * k)
    return out + u8(0) + s32(0)


def frame(children, shape, duration=1, tween=0, ease=0):
    tail = (u8(24) + u16(duration) + u16(0x600 | tween) + struct.pack('<h', ease) + u16(0) + u16(0) + b'\x00' * 11 + u16(0xFFFF) + cstring('') +
            u32(4) + u32(1) + u32(0) + u32(0) + cstring('') + b'\x00' * 8 + u32(0) + u16(0) + u32(0) + u16(0) +
            cstring('') + u32(1) + u32(0) + u32(0) + u32(1) + u32(0))
    return base(children) + u8(3) + matrix() + shape + tail


def layer(name, frames, mode=0):
    return (base(frames) + u8(11) + cstring(name) + u8(0) + u8(0) + u8(0) + u32(0xFFFFFFFF) + b'\x00' * 8 + u32(1) +
            u8(mode) + u16(0) + u8(0) + u8(0))


def page(layers):
    return base(layers) + u8(7) + u16(0) + u16(0) + u32(0) + u32(0)


def symbol_instance(number, a, tx, ty, alpha=256):
    return (base() + u8(19) + matrix(a, a, tx, ty) + u16(0) + u16(2) + u8(1) + u16(alpha) + u16(0) +
            (u16(256) + u16(0)) * 3 + u32(1 if alpha != 256 else 0) + u32(0) +
            cstring('') + u32(number) + b'\x00\x00\x00\x00\x01\x00\x00')


def timeline(layer_name, frame_children, shape):
    """A Page or Symbol stream: the classes declared on first use, later ones by reference."""
    out = u8(1) + new_class('CPicPage')
    body_layer = new_class('CPicFrame') + frame(frame_children, shape)
    return out + page(new_class('CPicLayer') + layer(layer_name, body_layer))


def compound_file(streams):
    """A compound file ([MS-CFB]) with 512-byte sectors: FAT in sector 0, then the directory and the streams
    (each padded to at least 4096 bytes so none goes in the mini stream)."""
    sectors, chains = [], {}
    in_directory = (1 + len(streams) + 3) // 4
    for name, data in streams.items():
        data = data + b'\x00' * max(0, 4096 - len(data))
        start = 1 + in_directory + len(sectors)
        n = (len(data) + 511) // 512
        chains[name] = (start, len(data), n)
        for i in range(n):
            sectors.append(data[i * 512:(i + 1) * 512].ljust(512, b'\x00'))
    fat = [0xFFFFFFFD] + [2 + i for i in range(in_directory - 1)] + [0xFFFFFFFE]
    for name, (start, size, n) in chains.items():
        fat += [start + i + 1 for i in range(n - 1)] + [0xFFFFFFFE]
    fat += [0xFFFFFFFF] * (128 - len(fat))

    def entry(name, kind, start, size):
        raw = name.encode('utf-16le') + b'\x00\x00'
        return (raw.ljust(64, b'\x00') + u16(len(raw)) + u8(kind) + u8(1) + u32(0xFFFFFFFF) * 3 + b'\x00' * 36 +
                u32(start) + struct.pack('<Q', size))

    directory = entry('Root Entry', 5, 0xFFFFFFFE, 0)
    for name, (start, size, n) in chains.items():
        directory += entry(name, 2, start, size)
    directory = directory.ljust(512 * in_directory, b'\x00')
    header = (bytes.fromhex('D0CF11E0A1B11AE1') + b'\x00' * 16 + u16(0x3E) + u16(3) + u16(0xFFFE) + u16(9) + u16(6) +
              b'\x00' * 10 + u32(1) + u32(1) + u32(0) + u32(4096) + u32(0xFFFFFFFE) + u32(0) + u32(0xFFFFFFFE) + u32(0) +
              u32(0) + u32(0xFFFFFFFF) * 108)
    return header + b''.join(struct.pack('<I', v) for v in fat) + directory + b''.join(sectors)


contents = (b'\x00' * 32 + u8(8) + 'Symbol 1'.encode('utf-16le') + cstring('Blue Box') + b'\x00' * 16 +
            b'\x14\x00\x05\x00\x00' + s32(0) + s32(W * 20) + s32(0) + s32(H * 20) + b'\x00' * 16 +
            bytes((255, 255, 255, 255)) + bytes((0xC0, 0xC0, 0xC0, 0xFF)) + u8(0) + u16(round(FPS * 256)) + b'\x00' * 16)
scene = timeline('Art', new_class('CPicSymbol') + symbol_instance(1, 2.0, 400, 100), square(100, 100, 50, (255, 0, 0, 255)))
blue = timeline('Layer 1', b'', square(0, 0, 10, (0, 0, 255, 255)))
folder = pathlib.Path(tempfile.mkdtemp())
path = folder / 'boxes.fla'
path.write_bytes(compound_file({'Contents': contents, 'Page 1': scene, 'Symbol 1': blue}))

assert oanim.ops.wm.open_mainfile(filepath=str(path), confirmed="1") == {'FINISHED'}
doc = oanim.data.document
assert (doc.width, doc.height) == (W, H) and abs(doc.fps - FPS) < 1e-3, (doc.width, doc.height, doc.fps)
assert doc.name == 'boxes'
k = 2.0 / H


def to_doc(x, y):
    return ((x - W / 2) * k, -(y - H / 2) * k)


layers = oanim.data.layers
art = next(l for l in layers.all() if l.name == 'Art')
assert art.type == 'GROUP', art.type
square_layer = next(l for l in layers.all() if l.type == 'VECTOR' and l.parent and l.parent.id == art.id)
shapes = square_layer.shapes
assert len(shapes) == 1, shapes
outline, closed = square_layer.shape_outline(0, 1)
assert closed
xs, ys = [p[0] for p in outline], [p[1] for p in outline]
(x0, y1), (x1, y0) = to_doc(100, 100), to_doc(150, 150)
assert abs(min(xs) - x0) < 1e-4 and abs(max(xs) - x1) < 1e-4 and abs(min(ys) - y0) < 1e-4 and abs(max(ys) - y1) < 1e-4, outline
style = square_layer.shape_style(0)
assert [round(c, 3) for c in style['fill'][:3]] == [1.0, 0.0, 0.0] and style['has_fill'] and not style['has_outline'], style

# The instance: a group named after its library symbol, at its place, scaled 2x.
box = next(l for l in layers.all() if l.name == 'Blue Box')
assert box.type == 'GROUP'
px, py = to_doc(400, 100)
assert abs(box.location_x - px) < 1e-4 and abs(box.location_y - py) < 1e-4, (box.location_x, box.location_y)
assert abs(box.scale_x - 2.0) < 1e-4 and abs(box.scale_y - 2.0) < 1e-4 and abs(box.rotation) < 1e-3

# The byte before the stage's rect differs from file to file: the stage is read whatever it is.
from oanim import io_fla
stage_13 = contents.replace(b'\x14\x00\x05\x00\x00' + s32(0), b'\x13\x00\x05\x00\x00' + s32(0), 1)
assert stage_13 != contents
info = io_fla.read_contents(stage_13)
assert (info['width'], info['height']) == (W, H), info

# Given on the command line, it opens too: the importer is Python, which starts before the file opens.
p = subprocess.run([sys.executable, '--background', str(path), '--python-expr',
                    "import oanim; assert oanim.data.document.name == 'boxes', oanim.data.document.name"],
                   capture_output=True, timeout=120)
assert p.returncode == 0, (p.returncode, p.stdout, p.stderr)

# A motion tween: its ease and its fade come over, frame by frame. (Classes met before are named by number: a frame is the
# third class, the fifth thing in the stream, a symbol instance the seventh.)
def again(number):
    return u16(0x8000 | number)


empty = u8(5) + u32(0) + u16(0) + u16(0) + u8(0) + s32(0)
tween = (u8(1) + new_class('CPicPage') +
         page(new_class('CPicLayer') +
              layer('Art', new_class('CPicFrame') +
                    frame(new_class('CPicSymbol') + symbol_instance(1, 1.0, 100, 100), empty, 10, 1, -100) +
                    again(5) + frame(again(7) + symbol_instance(1, 1.0, 300, 100, 64), empty, 5))))
path = folder / 'tween.fla'
path.write_bytes(compound_file({'Contents': contents, 'Page 1': tween, 'Symbol 1': blue}))
assert oanim.ops.wm.open_mainfile(filepath=str(path), confirmed="1") == {'FINISHED'}
moving = next(l for l in oanim.data.layers.all() if l.name == 'Blue Box' and l.parent.name == 'Art')
for f in range(10):
    oanim.data.document.frame_current = f + 1
    t = (f / 10) ** 2
    assert abs(moving.location_x - to_doc(100 + 200 * t, 100)[0]) < 1e-4, (f, moving.location_x)
    assert abs(moving.opacity - (1 - 0.75 * t)) < 1e-3, (f, moving.opacity)


# --- What else a drawing holds, from a tree of (class, what is in it, what goes round that) --------------------
def written(tree):
    """A stream of `tree`, each class named the first time and by number after."""
    seen, count = {}, [1]

    def put(node):
        name, children, around = node
        if name in seen:
            tag = again(seen[name])
        else:
            tag = new_class(name)
            seen[name] = count[0]
            count[0] += 1
        count[0] += 1
        return tag + around(b''.join(put(c) for c in children))

    return u8(1) + put(tree)


def drawing(fills, loops):
    """Shape data: `fills`, then each loop of `loops` (its corners in pixels) with the fills on its left and right."""
    out = u8(5) + u32(4) + u16(len(fills)) + b''.join(fills) + u16(0)
    px = py = 0
    for corners, left, right in loops:
        for (x0, y0), (x1, y1) in zip(corners, corners[1:] + corners[:1]):
            x0, y0, x1, y1 = (round(v * 5120) for v in (x0, y0, x1, y1))
            out += u8(0x40 | 2 | (2 << 4)) + u16(0) + u16(left) + u16(right)
            out += s32(x0 - px) + s32(y0 - py) + s32(x1 - x0) + s32(y1 - y0)
            px, py = x1, y1
    return out + u8(0) + s32(0)


def box_loop(x, y, w, h, left=0, right=1):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)], left, right


def plain(*rgba):
    return bytes(rgba) + u8(0) + u8(0)


def fla_shape(data, children=(), at=(0, 0)):
    return 'CPicShape', children, lambda kids: base(kids) + u8(3) + matrix(tx=at[0], ty=at[1]) + data


def fla_frame(data=empty, children=(), duration=1):
    return 'CPicFrame', children, lambda kids: frame(kids, data, duration)


def fla_layer(name, frames, mode=0):
    return 'CPicLayer', frames, lambda kids: layer(name, kids, mode)


def opened(name, layers_, **streams):
    streams = {k.replace('_', ' '): v for k, v in streams.items()}
    file = folder / (name + '.fla')
    file.write_bytes(compound_file({'Contents': contents, 'Page 1': written(('CPicPage', layers_, page)),
                                    'Symbol 1': blue, **streams}))
    assert oanim.ops.wm.open_mainfile(filepath=str(file), confirmed="1") == {'FINISHED'}, name
    return {l.name: l for l in oanim.data.layers.all()}


def drawn_box(l, shape):
    """A shape's box in stage pixels."""
    pts = [l.to_document(p) for p in l.shape_outline(shape, 8)[0]]
    xs, ys = [p[0] / k + W / 2 for p in pts], [H / 2 - p[1] / k for p in pts]
    return [round(v, 1) for v in (min(xs), min(ys), max(xs), max(ys))]


# --- A group in a moved group: what is in it has its place on the frame, not in the group.
red = drawing([plain(255, 0, 0, 255)], [box_loop(0, 0, 10, 10)])
found = opened('groups', [fla_layer('Art', [fla_frame(children=[
    fla_shape(empty, [fla_shape(empty, [fla_shape(red, at=(70, 80)),
                                        ('CPicSymbol', (), lambda kids: symbol_instance(1, 1.0, 200, 90))],
                                at=(30, 40))], at=(30, 40))])])])
flat = next(l for l in oanim.data.layers.all() if l.type == 'VECTOR' and l.parent.name == 'Art')
assert drawn_box(flat, 0) == [70, 80, 80, 90], drawn_box(flat, 0)
px, py = to_doc(200, 90)
inner = found['Blue Box']
assert abs(inner.location_x - px) < 1e-4 and abs(inner.location_y - py) < 1e-4, (inner.location_x, inner.location_y)

# --- One fill in a ring and in two pieces touching the ring's hole from inside: which outlines are holes goes by the
# way round they are, not by what they lie in, which is either way where they touch.
found = opened('touching', [fla_layer('Art', [fla_frame(drawing([plain(255, 0, 0, 255)], [
    box_loop(100, 100, 100, 100), box_loop(120, 120, 60, 60, 1, 0),
    ([(120, 150), (130, 140), (130, 160)], 0, 1), ([(180, 150), (170, 160), (170, 140)], 0, 1)]))])])
art = next(l for l in oanim.data.layers.all() if l.type == 'VECTOR')
boxes = sorted(drawn_box(art, i) for i in range(len(art.shapes)))
assert boxes == [[100, 100, 200, 200], [120, 140, 130, 160], [170, 140, 180, 160]], boxes

# --- A layer that ends before the timeline does shows nothing from there on.
found = opened('ends', [fla_layer('Long', [fla_frame(red, duration=6)]), fla_layer('Short', [fla_frame(red, duration=2)]),
                        fla_layer('Two', [fla_frame(red, duration=1), fla_frame(red, duration=2)])])


def shown_on(name, f):
    oanim.data.document.frame_current = f
    leaves = [l for l in oanim.data.layers.all() if l.type == 'VECTOR']

    def seen(l):
        return l is None or l.visible and seen(l.parent)

    def under(l):
        return l is not None and (l.name == name or under(l.parent))

    return any(under(l) and seen(l) for l in leaves)


for name, last in (('Long', 6), ('Short', 2), ('Two', 3)):
    assert [f for f in range(1, 7) if shown_on(name, f)] == list(range(1, last + 1)), name

# --- A plain group (no drawing of its own) shows what is in it.
found = opened('plain group', [fla_layer('Art', [fla_frame(children=[
    ('CPicObj', [fla_shape(red, at=(70, 80))], base)])])])
assert drawn_box(next(l for l in oanim.data.layers.all() if l.type == 'VECTOR'), 0) == [70, 80, 80, 90]


# --- Several layers of version 10's kind (what animates each one after the rest of it, 2 with a number a thing).
def newest_layer(name, kind, tail):
    return 'CPicLayer', [fla_frame(red)], lambda kids: (
        base(kids) + u8(13) + cstring(name) + u8(0) * 3 + u32(0xFFFFFFFF) + b'\x00' * 8 + u32(1) + u8(0) + u16(0) + u8(0) + u8(0) +
        u8(kind) + tail)


found = opened('version 10', [newest_layer('One', 0, b''), newest_layer('Two', 2, u32(2) + u32(5) + u32(6)), newest_layer('Three', 1, b'')])
assert {'One', 'Two', 'Three'} <= set(found), set(found)


# --- A layer masked by one the file has not come to yet, which is written inside it.
def older_layer(name, mode=0, mask=u16(0)):
    return (base(u16(0x8000 | 3) + frame(b'', red)) + u8(8) + cstring(name) + u8(0) * 3 + u32(0) + b'\x00' * 8 + u32(1) + u8(mode) +
            u16(0) + mask + u8(0))


ahead = (u8(1) + new_class('CPicPage') + page(
    new_class('CPicLayer') + (base(new_class('CPicFrame') + frame(b'', red)) + u8(8) + cstring('Under') + u8(0) * 3 + u32(0) +
                              b'\x00' * 8 + u32(1) + u8(0) + u16(0) + again(3) + older_layer('Cut', 4).replace(again(3), again(5), 1) + u8(0)) +
    again(3) + older_layer('Last').replace(again(3), again(5), 1)))
file = folder / 'ahead.fla'
file.write_bytes(compound_file({'Contents': contents, 'Page 1': ahead}))
assert oanim.ops.wm.open_mainfile(filepath=str(file), confirmed="1") == {'FINISHED'}
assert {'Under', 'Last'} <= {l.name for l in oanim.data.layers.all()}, [l.name for l in oanim.data.layers.all()]


# --- A shape tween: its record's curves, as they start and as they end, its fills and its lines.
def morph_record(sides, fills, lines):
    """`sides`: per segment (lines, fills, its corners at the start, at the end)."""
    classes, count = {}, [0]
    out = u8(1) + b'\x00' * 56 + u16(len(sides))
    for line, fill, one, two in sides:
        out += MORPH_TAG(classes, 'CMorphSegment') + struct.pack('<4i', *line, *fill)
        t = lambda p: struct.pack('<2i', round(p[0] * 20), round(p[1] * 20))
        out += t(one[0]) + t(two[0]) + u16(len(one))
        for a, b in zip(one[1:] + one[:1], two[1:] + two[:1]):
            out += MORPH_TAG(classes, 'CMorphCurve') + t(a) + t(a) + t(b) + t(b) + s32(1)
    return out + u16(0) + u16(len(fills)) + b''.join(fills) + u16(len(lines)) + b''.join(lines)


table = [8]  # what the stream has numbered before the record: page, layer, frame (a class and a thing each), the record's


def MORPH_TAG(classes, name):
    if name in classes:
        table[0] += 1
        return again(classes[name])
    classes[name] = table[0] + 1
    table[0] += 2
    return new_class(name)


def tweened_frame(shape, record, duration):
    whole = frame(b'', shape, duration, 2)
    # (The tag of the record comes after the turns and a number: 38 bytes and two names on from the duration.)
    head = base(b'') + u8(3) + matrix() + shape
    at = len(head) + 1 + 2 + 2 + 2 + 2 + 2 + 11 + 2
    tail = whole[at:]
    known = cstring('') + u32(4) + u32(1) + u32(0) + u32(0) + cstring('') + u32(0) + u32(0) + u32(0)
    assert tail.startswith(known) and tail[len(known):][:2] == u16(0), tail[:60]
    return whole[:at] + known + new_class('CPicMorphShape') + record + tail[len(known) + 2:]


one, two = [(100, 100), (150, 100), (150, 150), (100, 150)], [(300, 100), (400, 100), (400, 200), (300, 200)]
record = morph_record([((-1, -1), (0, 1), one, two)], [plain(255, 0, 0, 255), plain(0, 0, 255, 255)], [])
stream = (u8(1) + new_class('CPicPage') + page(new_class('CPicLayer') + layer(
    'Art', new_class('CPicFrame') + tweened_frame(drawing([plain(255, 0, 0, 255)], [(one, 0, 1)]), record, 10) +
    again(5) + frame(b'', drawing([plain(0, 0, 255, 255)], [(two, 0, 1)]), 2))))
file = folder / 'morph.fla'
file.write_bytes(compound_file({'Contents': contents, 'Page 1': stream}))
assert oanim.ops.wm.open_mainfile(filepath=str(file), confirmed="1") == {'FINISHED'}
for f in range(1, 13):
    oanim.data.document.frame_current = f
    seen = [l for l in oanim.data.layers.all() if l.type == 'VECTOR' and l.visible]
    u = min((f - 1) / 10, 1)
    assert len(seen) == 1, (f, seen)
    got, want = drawn_box(seen[0], 0), [100 + 200 * u, 100, 150 + 250 * u, 150 + 50 * u]
    assert all(abs(a - b) < 0.11 for a, b in zip(got, want)), (f, got, want)
    fill = seen[0].shape_style(0)['fill']
    assert abs(fill[0] - (1 - u)) < 0.01 and abs(fill[2] - u) < 0.01, (f, fill)


# --- Pictures kept without loss: a byte of alpha, then red, green and blue; the older kind has no alpha to say.
def unpng(data):
    """A PNG's pixels (RGBA, no filter on any row, as the importer writes them)."""
    at, packed = 8, b''
    while at < len(data):
        n = struct.unpack_from('>I', data, at)[0]
        if data[at + 4:at + 8] == b'IDAT':
            packed += data[at + 8:at + 8 + n]
        at += 12 + n
    return zlib.decompress(packed)


pixels = bytes((255, 200, 100, 50, 255, 1, 2, 3))  # two, solid
for head, clear in ((b'\x03\x05', b'\x00\x01'), (b'\x02\x05', b'\x01'), (b'\x03\x05', b'\x01\x01')):
    body = zlib.compress(pixels)
    kept = head + u16(8) + u16(2) + u16(1) + b'\x00' * 16 + clear + u16(4) + body[:4] + u16(len(body) - 4) + body[4:] + u16(0)
    kind, png, size = io_fla.read_media(kept)
    assert kind == 'png' and size == (2, 1) and unpng(png) == b'\x00' + bytes((200, 100, 50, 255, 1, 2, 3, 255)), (head, unpng(png))


# --- Names in the oldest files are one byte a letter; scenes have names too, and a long name its length in two bytes.
def oldest(text):
    return u8(len(text)) + text.encode('cp1252')


long = 'x' * 300
named = io_fla.read_contents(
    b'\x00' * 8 + oldest('Page 1') + oldest('Intro') + b'\x00' * 6 + oldest('Symbol 12') + oldest('Caf\xe9') + b'\x00' * 6 +
    u8(8) + 'Symbol 3'.encode('utf-16le') + b'\xff\xfe\xff\xff' + u16(300) + long.encode('utf-16le') + b'\x00' * 6 +
    u8(6) + 'Page 2'.encode('utf-16le') + cstring('Symbol 3') + b'\x00' * 6 + b'the word Symbol 9 in a text')['names']
assert named == {'Page 1': 'Intro', 'Symbol 12': 'Caf\xe9', 'Symbol 3': long, 'Page 2': 'Symbol 3'}, named


# --- What stops the timeline, in the ways the versions keep a script: a command, a list of them, a list of actions, text.
def command(kind):
    return u8(1) + u8(kind) + cstring('') * 3 + u16(0) + u16(0)


def actions(*kinds):
    return u32(1) + u32(0) + u32(0) + u32(0) + u32(0) + u32(len(kinds)) + b''.join(
        u32(kind) + {0: b'\x00' * 8 + cstring('') * 2 + u32(0), 11: b'\x00' * 12}.get(kind, b'') for kind in kinds)


for read, data, stops in ((io_fla._command, command(2), True), (io_fla._command, command(1), False),
                          (io_fla._commands, u32(2) + command(1) + command(2), True), (io_fla._commands, u32(1) + command(8), False),
                          (io_fla._script, actions(0, 2), True), (io_fla._script, actions(0, 1, 11, 12), False),
                          (io_fla._script, u32(1) + u32(1) + u32(0) + u32(0) + cstring('stop();'), True)):
    ar = io_fla.Archive(data)
    assert ('stop' in (read(ar) or '')) == stops and ar.p == len(data), (read.__name__, data, ar.p)

# --- A mask layer never shows itself, one with nothing to mask either.
found = opened('mask', [fla_layer('Cut', [fla_frame(red)], mode=4), fla_layer('Art', [fla_frame(red)])])
assert not found['Cut'].visible and found['Art'].visible


# --- Gradients: a gradient layer masked by the area it fills, its ends where the matrix puts them.
def gradient(stops, m, radial=False, flags=0):
    return (bytes((9, 9, 9, 255)) + u8(0x12 if radial else 0x10) + u8(0) + m + u8(len(stops)) + s32(0) + u32(flags) +
            b''.join(u8(at) + bytes(color) for at, color in stops))


def near(a, b, within=0.02):
    return all(abs(x - y) <= within for x, y in zip(a, b))


half = 819.2
across = matrix(50 / half, 50 / half, 150, 150)  # from x = 100 to 200
found = opened('linear', [fla_layer('Art', [fla_frame(drawing(
    [gradient([(0, (255, 0, 0, 255)), (255, (0, 0, 255, 255))], across)], [box_loop(100, 100, 100, 100)]))])])
fade, area = found['Gradient'], found['Area']
assert fade.gradient['type'] == 'LINEAR' and drawn_box(area, 0) == [100, 100, 200, 200]
assert area.visible and fade.masks, 'an area with nothing clear stays under its gradient'
for x, color in ((101, (1, 0, 0)), (150, (.5, 0, .5)), (199, (0, 0, 1)), (180, (.2, 0, .8))):
    got = fade.gradient_sample(*to_doc(x, 150))['color']
    assert near(got[:3], color), (x, got)
found = opened('radial', [fla_layer('Art', [fla_frame(drawing(
    [gradient([(0, (255, 255, 255, 255)), (255, (255, 255, 255, 0))], matrix(50 / half, 25 / half, 150, 150), True)],
    [box_loop(100, 100, 100, 100)]))])])
fade = found['Gradient']
assert fade.gradient['type'] == 'RADIAL' and not found['Area'].visible, 'a clear gradient has nothing under it'
for x, y, alpha in ((150, 150, 1), (175, 150, .5), (150, 162.5, .5), (150, 176, 0), (199, 150, .02)):
    got = fade.gradient_sample(*to_doc(x, y))['color']
    assert abs(got[3] - alpha) < 0.03, (x, y, got)


# --- Picture fills: the whole picture as it is, a piece of it masked by the area, a repeated one side by side.
def picture_fill(tx, ty, clipped=False):
    return bytes((0, 0, 0, 255)) + u8(0x41 if clipped else 0x40) + u8(0) + matrix(20, 20, tx, ty) + u16(1)


photo = io_fla._png(40, 20, bytes((200, 100, 50, 255)) * 800)
one = [fla_layer('Art', [fla_frame(drawing([picture_fill(100, 100)], [box_loop(100, 100, 40, 20)]))])]
opened('picture', one, Media_1=photo)
media = [l for l in oanim.data.layers.all() if l.type == 'MEDIA']
assert len(media) == 1 and not media[0].masks, media
px, py = to_doc(120, 110)
assert abs(media[0].location_x - px) < 1e-4 and abs(media[0].location_y - py) < 1e-4
found = opened('piece', [fla_layer('Art', [fla_frame(drawing([picture_fill(100, 100)], [box_loop(105, 105, 10, 10)]))])],
               Media_1=photo)
media = [l for l in oanim.data.layers.all() if l.type == 'MEDIA']
assert len(media) == 1 and media[0].masks and not found['Area'].visible, media
found = opened('tiles', [fla_layer('Art', [fla_frame(drawing([picture_fill(100, 100)], [box_loop(90, 100, 100, 40)]))])],
               Media_1=photo)
media = [l for l in oanim.data.layers.all() if l.type == 'MEDIA']
places = sorted((round(l.location_x / k + W / 2), round(H / 2 - l.location_y / k)) for l in media)
assert places == sorted((x, y) for x in (80, 120, 160, 200) for y in (110, 130)), places
assert found['Pictures'].masks and not found['Area'].visible
found = opened('missing', one)
assert not [l for l in oanim.data.layers.all() if l.type == 'MEDIA'], 'no picture: its area in grey'
assert len(next(l for l in oanim.data.layers.all() if l.type == 'VECTOR').shapes) == 1


# --- A colour effect goes into the colours, its alpha the layer's opacity; a blend mode is the layer's.
def effect_instance(alpha, rgb, blend=1):
    whole = symbol_instance(1, 1.0, 100, 100, alpha)
    colors = b''.join(struct.pack('<hh', mul, add) for mul, add in rgb)
    at = whole.index(u16(alpha) + u16(0) + (u16(256) + u16(0)) * 3) + 4
    whole = whole[:at] + colors + u16(3) + whole[at + 14:]
    return whole[:-3] + u8(blend) + u16(0)


opened('tint', [fla_layer('Art', [fla_frame(children=[
    ('CPicSymbol', (), lambda kids: effect_instance(128, ((128, 100), (128, 0), (128, 50)), 3))])])])
tinted = next(l for l in oanim.data.layers.all() if l.name == 'Blue Box')
assert abs(tinted.opacity - 0.5) < 1e-3 and tinted.blend_mode == 'MULTIPLY', (tinted.opacity, tinted.blend_mode)
inner = next(l for l in oanim.data.layers.all() if l.type == 'VECTOR')
fill = inner.shape_style(0)['fill']
assert near(fill, (100 / 255, 0, .5 + 50 / 255, 1), 0.005), fill


# --- Movie clips, with their script and name, show their first frame; so do the texts beside them.
def movie_clip(tx, ty, script=''):
    return (symbol_instance(1, 1.0, tx, ty) + u8(8) + u32(5) + u32(1) + u32(0) + u32(0) + u32(0) + cstring(script) +
            cstring('clip') + u8(2) + u32(0) + u32(0) + u32(0) + u32(0) + u8(0) + u32(0) + cstring(''))


def text_field(text, tx, ty):
    style = (u8(15) + u16(20 * 20) + cstring('ArialMT') + cstring('Arial') + u32(0) + bytes((0, 0, 255, 255)) + u16(0) +
             u8(0) + u8(0) + b'\x00' * 3 + u8(0) + u16(0) + b'\x00' * 6 + u16(0) + cstring('') + b'\x00' * 3 + u8(0) +
             cstring('') + u8(0) + u8(0) + cstring(''))
    return (base() + u8(14) + matrix(tx=tx, ty=ty) + s32(0) + s32(100 * 20) + s32(0) + s32(30 * 20) + u8(1) + u8(0) +
            u32(0) + u16(0) + cstring('') + u8(0) + u16(len(text)) + style + text.encode('utf-16le') + u16(0) +
            cstring('') + u32(0) + u32(0) + cstring('') + cstring('') + u8(0) + u16(0))


found = opened('clip', [fla_layer('Art', [fla_frame(children=[
    ('CPicSprite', (), lambda kids: movie_clip(50, 60, 'stop(); // Symbol 1')),
    ('CPicText', (), lambda kids: text_field('Hello', 200, 100)),
    ('CPicSprite', (), lambda kids: movie_clip(80, 90))])])])
clips = [l for l in oanim.data.layers.all() if l.name == 'clip']
assert sorted(round(l.location_x / k + W / 2) for l in clips) == [50, 80], clips
label = next(l for l in oanim.data.layers.all() if l.type == 'TEXT')
assert label.text_body == 'Hello' and abs(label.text_runs[0]['size'] - 20 * k) < 1e-5, label.text_body

# --- The word "Symbol " in the library's own text is not an item, and doesn't hang the import.
faulthandler.dump_traceback_later(20, exit=True)
for text in (u8(3) + 'Symbol of peace'.encode('utf-16le') + b'\x00' * 8, u8(3) + b'Symbol 2 is a word here' + b' and so on' * 20):
    info = io_fla.read_contents(contents + text)
    assert info['names'] == {'Symbol 1': 'Blue Box'}, info['names']
faulthandler.cancel_dump_traceback_later()
# The background and rate are found by where they are, the grid's colour not the usual grey.
white = contents.replace(bytes((255, 255, 255, 255, 0xC0, 0xC0, 0xC0, 0xFF)), b'')
at = white.index(b'\x14\x00\x05\x00\x00') + 1 + 57
white = white[:at].ljust(at, b'\x00') + bytes((10, 20, 30, 255, 1, 2, 3, 255, 0)) + u16(30 * 256) + b'\x00' * 16
info = io_fla.read_contents(white)
assert info['background'] == (10, 20, 30, 255) and info['fps'] == 30, info

# --- A part that can't be read leaves what came before it.
whole = written(('CPicPage', [fla_layer('Kept', [fla_frame(red)]), fla_layer('Lost', [fla_frame(red)])], page))
notes = []
kept = io_fla.read_timeline(whole[:whole.rindex(cstring('Lost')) + 4], notes)
assert kept.children[0].name == 'Kept' and any('part unreadable' in n for n in notes), notes

print("fla import: ok")
