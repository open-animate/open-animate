"""The sounds of .fla files, binary and XFL: each a Media layer below the drawings, starting on its keyframe, its samples as
they are in the file. A stream ends with its keyframe, an event plays to its end, a start only where its sound isn't playing
and a stop ends it; how often it plays, the part of it played and its volume come over
(scripts/modules/oanim/io_fla.py, io_xfl.py).

Run with:  OpenAnimate --background --python tests/test_fla_sound.py
"""

import pathlib
import struct
import tempfile
import time
import zipfile

import oanim
from oanim import io_fla

FPS = 10
NS = 'xmlns="http://ns.adobe.com/xfl/2008/"'
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_fla_sound_"))


def samples(seconds, level, rate=44100, channels=2):
    """A buzz: `level` up and down by turns, 20 samples each."""
    return b''.join(struct.pack('<h', level if n // 20 % 2 else -level) * channels for n in range(round(seconds * rate)))


# A second of a sound, half a second of another, and three seconds of an MP3 (its frames of nothing at all).
loud, quiet = samples(1, 16000), samples(0.5, 4000, 22050, 1)
MP3_FRAMES = 115
mp3 = (b'\xff\xfb\x90\x64' + b'\x00' * 413) * MP3_FRAMES
mp3_seconds = MP3_FRAMES * 1152 / 44100
assert abs(io_fla._mp3_seconds(mp3) - mp3_seconds) < 1e-6
assert abs(io_fla._mp3_seconds(b'ID3\x03\x00\x00\x00\x00\x00\x0a' + b'\xff' * 10 + mp3) - mp3_seconds) < 1e-6
assert io_fla._mp3_seconds(loud) is None and io_fla._mp3_seconds(b'') is None


def frames(*spans):
    """Keyframes of (duration, the sound's attributes, its envelope)."""
    out, at = '', 0
    for span in spans:
        length, attributes, envelope = (*span, '', '')[:3]
        out += '<DOMFrame index="%d" duration="%d" %s>%s<elements/></DOMFrame>' % (
            at, length, attributes, '<SoundEnvelope>%s</SoundEnvelope>' % envelope if envelope else '')
        at += length
    return out


def layer(name, *spans, more=''):
    return '<DOMLayer name="%s" %s><frames>%s</frames></DOMLayer>' % (name, more, frames(*spans))


def opened(name, *layers):
    """The Media layers a document of `layers` opens with, top first: (name, [(start, length, in, end)])."""
    media = ('<DOMSoundItem name="Loud.wav" href="Loud.wav" soundDataHRef="M 1.dat" format="44kHz 16bit Stereo" '
             'sampleCount="44100"/><DOMSoundItem name="voices/Quiet: one.wav" href="Quiet.wav" soundDataHRef="M 2.dat" '
             'format="22kHz 16bit Mono" sampleCount="11025"/><DOMSoundItem name="Song.mp3" href="Song.mp3"/>'
             '<DOMSoundItem name="Odd" href="Odd" soundDataHRef="M 4.dat" format="11kHz 16bit Mono" sampleCount="90"/>')
    path = folder / (name + '.fla')
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('DOMDocument.xml', '<DOMDocument %s width="640" height="480" frameRate="%d"><media>%s</media><timelines>'
                   '<DOMTimeline name="Scene 1"><layers>%s</layers></DOMTimeline></timelines></DOMDocument>'
                   % (NS, FPS, media, ''.join(layers)))
        z.writestr('bin/M 1.dat', loud)
        z.writestr('bin/M 2.dat', quiet)
        z.writestr('bin/M 4.dat', b'nothing known')
        z.writestr('LIBRARY/Song.mp3', mp3)
    return media_layers(path)


def media_layers(path):
    assert oanim.ops.wm.open_mainfile(filepath=str(path), confirmed="1") == {'FINISHED'}, path
    found = []
    for l in oanim.data.layers.all():
        assert l.type == 'MEDIA', l.name
        assert all(c['packed'] and not c['missing'] for c in l.media_clips), l.media_clips
        found.append((l.name, [(c['start'], c['length'], round(c['in_point'], 3), c['end']) for c in l.media_clips]))
    return found


def peak(seconds):
    """How loud it is there, once the sound is decoded."""
    for _ in range(200):
        got = max(abs(x) for x in oanim.media.mix(seconds, 600))
        if got > 0.01:
            break
        time.sleep(0.01)
    return got


LOUD, QUIET = 'soundName="Loud.wav" ', 'soundName="voices/Quiet: one.wav" '

# --- A stream stops with its keyframe, an event goes on over the next; each starts on its frame, as loud as it is.
found = opened('sync', layer('Voice', (4, LOUD + 'soundSync="stream"'), (26,)), layer('Bang', (12,), (3, LOUD), (15,)))
assert found == [('Loud', [(1, 4, 0.0, 'HIDE')]), ('Loud', [(13, 10, 0.0, 'HIDE')])], found
assert abs(peak(0.2) - 16000 / 32768) < 0.01, peak(0.2)  # (frame 1 is at a tenth of a second)
assert peak(0.6) < 0.01 and peak(1.25) < 0.01 and abs(peak(2.0) - 16000 / 32768) < 0.01
assert peak(2.35) < 0.01, 'played once'

# --- Sounds one after another share their .fla layer's; one that comes in while another plays gets a layer of its own.
found = opened('lanes', layer('Talk', (12, LOUD), (5, QUIET), (13, LOUD)), layer('Over', (3, LOUD), (27, QUIET)))
assert found == [('Talk', [(1, 10, 0.0, 'HIDE'), (13, 5, 0.0, 'HIDE'), (18, 10, 0.0, 'HIDE')]),
                 ('Loud', [(1, 10, 0.0, 'HIDE')]), ('Quiet_ one', [(4, 5, 0.0, 'HIDE')])], found
assert abs(peak(1.5) - 4000 / 32768) < 0.01, '22 kHz, one side'

# --- A start is nothing while its sound plays, a stop ends it.
found = opened('stop', layer('A', (5, LOUD), (10, LOUD + 'soundSync="start"'), (15, LOUD + 'soundSync="start"')),
               layer('B', (18,), (12, LOUD + 'soundSync="stop"')))
assert found == [('Loud', [(1, 10, 0.0, 'HIDE'), (16, 3, 0.0, 'HIDE')])], found

# --- How often it plays, the part of it played, its volume.
found = opened('loops', layer('Twice', (30, LOUD + 'soundLoop="2"')))
assert found == [('Loud', [(1, 20, 0.0, 'LOOP')])] and abs(peak(1.9) - 16000 / 32768) < 0.01, found
found = opened('forever', layer('Always', (30, QUIET + 'soundLoopMode="loop"')))
assert found == [('Quiet_ one', [(1, 30, 0.0, 'LOOP')])] and peak(2.9) > 0.1, found
found = opened('part', layer('Part', (30, LOUD + 'inPoint44="8820" outPoint44="22050"')))
assert found == [('Loud', [(1, 3, 0.2, 'HIDE')])], found
found = opened('part_again', layer('Part', (30, LOUD + 'soundLoop="3" outPoint44="22050"')))
assert found == [('Loud', [(1, 15, 0.0, 'LOOP')])], found
assert peak(1.55) > 0.4 and peak(1.65) < 0.01, 'three halves of a second'
opened('half', layer('Half', (30, LOUD, '<SoundEnvelopePoint level0="16384" level1="16384"/>')))
assert abs(peak(0.5) - 8000 / 32768) < 0.01, peak(0.5)

# --- An MP3 is kept as it is; a guide layer's sound stays silent; what can't be read is left out, and what isn't there.
found = opened('kinds', layer('Song', (40, 'soundName="Song.mp3"')), layer('Guide', (40, LOUD), more='layerType="guide"'),
               layer('Odd', (40, 'soundName="Odd"')), layer('Gone', (40, 'soundName="Gone"')))
assert found == [('Song', [(1, 31, 0.0, 'HIDE')]), ('Loud', [(1, 10, 0.0, 'HIDE')])], found
song, guide = oanim.data.layers.all()
assert song.media_clips[0]['filepath'].endswith('.mp3') and not song.media_muted and guide.media_muted


# --- The binary format: a frame's sound by its Media stream, how it is kept told by the library's record of it.
def u8(v):
    return bytes([v])


def u16(v):
    return struct.pack('<H', v)


def u32(v):
    return struct.pack('<I', v)


def cstring(s):
    return b'\xff\xfe\xff' + u8(len(s)) + s.encode('utf-16le')


def new_class(name):
    return u16(0xFFFF) + u16(1) + u16(len(name)) + name.encode()


def base(children=b''):
    return u8(4) + u8(0) + children + u16(0) + struct.pack('<ii', -2147483648, -2147483648) + u8(0) + u8(0)


def frame(duration, media=0, sync=0, loops=1, first=0, last=0x3FFFFFFF, levels=()):
    sound = (u16(media) + u16(len(levels)) + b''.join(u32(at) + u16(a) + u16(b) for at, a, b in levels) + u16(loops) +
             u8(sync) + u32(first) + u32(last))
    tail = (u8(24) + u16(duration) + u16(0x600) + u16(0) + sound + u16(0xFFFF) + cstring('') + u32(4) + u32(1) + u32(0) +
            u32(0) + cstring('') + b'\x00' * 8 + u32(0) + u16(0) + u32(0) + u16(0) + cstring('') + u32(1) + u32(0) +
            u32(0) + u32(1) + u32(0))
    unmoved = struct.pack('<iiiiii', 65536, 0, 0, 65536, 0, 0)
    return base() + u8(3) + unmoved + u8(5) + u32(0) + u16(0) + u16(0) + u8(0) + u32(0) + tail


# Two layers, bottom first: the classes named the first time, then by number (a class and each thing made of it count).
bottom = (new_class('CPicFrame') + frame(5, 2, 3) + u16(0x8005) + frame(25))
top = u16(0x8005) + frame(3) + u16(0x8005) + frame(27, 7, 0, 0x7FFF, 4410, 22050, [(0, 32768, 32768)])


def fla_layer(name, frames):
    return (base(frames) + u8(11) + cstring(name) + u8(0) + u8(0) + u8(0) + u32(0xFFFFFFFF) + b'\x00' * 8 + u32(1) +
            u8(0) + u16(0) + u8(0) + u8(0))


page = u8(1) + new_class('CPicPage') + base(new_class('CPicLayer') + fla_layer('Voice', bottom) + u16(0x8003) +
                                            fla_layer('Hum', top)) + u8(7) + u16(0) + u16(0) + u32(0) + u32(0)
contents = (b'\x14\x00\x05\x00\x00' + struct.pack('<iiii', 0, 640 * 20, 0, 480 * 20) + b'\x00' * 16 +
            bytes((255, 255, 255, 255, 0xC0, 0xC0, 0xC0, 0xFF, 0)) + u16(FPS * 256) + b'\x00' * 40 +
            u32(44100) + b'\x07\x07' + u16(0x0F) + u32(44100) + b'\x00' * 20 + u16(0x0A) + u32(11025) + b'\x00' * 20)


class Streams:
    streams = {'Contents': contents, 'Page 1': page, 'Media 2': quiet, 'Media 7': loud, 'Media 9': loud[:-1]}

    def __init__(self, path):
        pass

    def read(self, name):
        return self.streams[name]


kept, io_fla.CompoundFile = io_fla.CompoundFile, Streams
try:
    c = io_fla.Converter('binary.fla')
    made = c.convert()
    assert c.sound(9) is None and c.sound(4) is None, c.notes
finally:
    io_fla.CompoundFile = kept
assert [n for n in c.notes if 'sound' in n] == ['unknown sound format', 'missing sound'], c.notes
assert [(l['name'], [(k['start'], k['length'], k['in'], k['end']) for k in l['media']['clips']]) for l in made] == [
    ('Sound 7', [(4, 27, 0.1, 'LOOP')]), ('Sound 2', [(1, 5, 0.0, 'HIDE')])], made
files = {name: data for name, data in c.packed.values()}
assert files['Sound 2.wav'][20:36] == struct.pack('<HHIIHH', 1, 1, 22050, 44100, 2, 16) and files['Sound 2.wav'][44:] == quiet
assert files['Sound 7.wav'][44:] == loud[:22050 * 4], 'round again from where it is to stop'
print("fla sound: ok")
