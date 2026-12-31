"""A pinned leg whose keys play again (a Cycle key): the foot goes along its path the same each time round, as the leg does with no pin.
With linear keys it is, on every frame, as with the same keys written out in the Cycle's place: with the hips still, playing again too or
going on by themselves, in the leg's bone layer or one around it, the loop from the first key or a later one, with or without a key
after it. Smooth keys: a frame is as the one a loop before.

Run with:  OpenAnimate --background --python tests/test_pinned_leg_cycle.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
LEG = {0: (.2, -.2), 5: (-.3, -.4), 10: (.1, -.8), 15: (.2, -.2)}
HIPS = {0: .1, 5: -.1, 10: .05, 15: .1}
END = 45


def named(name):
    return next(l for l in layers.all() if l.name == name)


def rig(hips, around, start, cycle, interp, after=False, pinned=True, base=True):
    """`hips`: "still", "again" (as the leg), "on" (keyed all along by themselves) or "round" (so too, the same each time round from 5
    on). `cycle`: with Cycle keys, else written out."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current, doc.frame_end = True, 0, END
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    if around:
        assert ops.layer.new_bone() == DONE
        layers.active.name = "Leg"
        if layers.active.parent is None or layers.active.parent.name != "Body":
            assert ops.layer.move_to_group(group=str(named("Body").id)) == DONE
    own = "Leg" if around else "Body"
    for layer, name, head, tail, parent in (("Body", "hips", (0, 0), (0, .6), ""), (own, "thigh", (0, 0), (.2, -.8), "hips"),
                                            (own, "shin", (.2, -.8), (0, -1.6), "thigh")):
        layers.active = named(layer)
        across = around and name == "thigh"
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                     parent="" if across else parent) == DONE
        if across:
            assert ops.armature.bone_parent_set(bone=name, parent=parent, parent_layer=str(named("Body").id)) == DONE
        ops.armature.select_none()
    layers.active = named(own)
    rest = {b["name"]: b["setup_angle"] for l in (named("Body"), named(own)) for b in l.bones}

    def put(frame, **turns):
        doc.frame_current = -1 if frame == 0 else frame
        for name, turn in turns.items():
            named("Body" if name == "hips" else own).bone_set(name, angle=rest[name] + turn)

    # (A Cycle key's own frame shows the first it plays again already.)
    keys = [(f, f if f < 15 or cycle else start) for f in LEG]
    if not cycle:
        # Written out: what a loop plays again after 15 (the leg's, up to the key after it).
        for f in range(16, END + 1):
            at = start + (f - 15) % (15 - start)
            if at in LEG:
                keys.append((f, at))
    for f, of in keys:
        if f < 31 or not after:
            put(f, thigh=LEG[of][0], shin=LEG[of][1])
        if hips == "again":
            put(f, hips=HIPS[of])
    if after:
        put(31, thigh=-.1, shin=-.5)
    if hips == "on":
        # (On every key of the leg's, which pinning it would key them on, and between.)
        for f in sorted({*range(0, END + 1, 5), 12, 22, 37}):
            put(f, hips=.15 * math.sin(f * .7))
    if hips == "round":
        for f in range(0, END + 1, 5):
            put(f, hips=.1 if f == 0 else .05 if f % 10 == 0 else -.1)
    # (Pinned after: with a pin, the hips keyed key the leg to hold it.)
    doc.frame_current = 0
    if pinned:
        assert ops.armature.ik_end_add(bone="shin") == DONE
        if base:
            assert ops.armature.ik_base_add(bone="thigh") == DONE
        assert ops.armature.ik_pin_set(bone="shin", type="IK_END", to="SCENE") == DONE
    doc.frame_current = 10
    for l in {named("Body"), named(own)}:
        layers.active = l
        ops.anim.keys_deselect_all()
        assert ops.anim.keys_select(layers=str(l.id), frame_start="0", frame_end=str(END)) in (DONE, {"CANCELLED"})
        ops.anim.keys_interpolation_set(interp=interp)
        if cycle and (l.name == own or hips == "again"):
            ops.anim.keys_deselect_all()
            for bone in ("thigh", "shin", "hips"):
                if (l.name == "Body" and hips == "again") if bone == "hips" else l.name == own:
                    ch = 'bones["%s"].angle' % bone
                    assert ops.anim.keys_select(layers=str(l.id), path=ch, frame_start="15", frame_end="15", extend="1") == DONE, ch
            assert ops.anim.keys_interpolation_set(interp="CYCLE", **({"cycle_back": str(15 - start)} if start else {})) == DONE
    ops.anim.keys_deselect_all()


def played():
    out = {}
    for f in [-1] + list(range(1, END + 1)):
        doc.frame_current = f
        out[max(f, 0)] = [tuple(l.to_document(b[e][:2])) for l in layers.all() if l.type == "BONE" for b in l.bones for e in ("head", "tail")]
    return out


def off(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


for hips in ("still", "again", "on"):
    for around in (False, True):
        for start in (0, 5):
            for after in (False, True):
                what = (hips, "around" if around else "own", "from", start, "a key after" if after else "")
                rig(hips, around, start, False, "LINEAR", after)
                want = played()
                rig(hips, around, start, True, "LINEAR", after)
                got = played()
                # (Not the stretch into a Cycle key, which is Smooth whatever is asked: that one below.)
                into = {f for f in want if 10 < (f if f < 15 or (after and f >= 31 and hips != "again") else start + (f - 15) % (15 - start)) < 15}
                # (Nor after the leg's last key with the hips keyed further on, where pinning it keys it once more.)
                into |= {f for f in want if after and hips != "still" and f > 31}
                far = max((round(off(want[f], got[f]), 4), f) for f in want if f not in into)
                assert far[0] < 2e-3, (what, "farthest off, on frame", far)
# With no IK Base the leg's chain has the hips in it: some of the chain plays again and some goes on by itself.
for start in (0, 5):
    for after in (False, True):
        rig("on", False, start, False, "LINEAR", after, base=False)
        want = played()
        rig("on", False, start, True, "LINEAR", after, base=False)
        got = played()
        into = {f for f in want if 10 < (f if f < 15 or (after and f >= 31) else start + (f - 15) % (15 - start)) < 15}
        far = max((round(off(want[f], got[f]), 4), f) for f in want if f not in into)
        assert far[0] < 2e-3, ("the hips in the chain, going on", start, after, "farthest off, on frame", far)
# The hips keyed all along by themselves, but the same each time round: the leg is too, on its way into the Cycle key as well, where it
# goes to what is keyed there and not to where the loop begins.
for around in (False, True):
    rig("round", around, 5, True, "LINEAR")
    got = played()
    far = max((round(off(got[f], got[f + 10]), 4), f) for f in range(6, 26))
    assert far[0] < 2e-3, ("the hips the same each time round", around, "farthest off, on frame", far)
    assert off(got[14], got[15]) > .1 and off(got[24], got[25]) > .1
for hips in ("still", "again"):
    for around in (False, True):
        rig(hips, around, 0, True, "SMOOTH")
        got = played()
        far = max((round(off(got[f], got[f + 15]), 4), f) for f in range(0, END - 14))
        assert far[0] < 2e-3, (hips, around, "a loop later, on frame", far)
        # The pin does something: with none the foot goes elsewhere between keys.
        rig(hips, around, 0, True, "SMOOTH", pinned=False)
        free = played()
        assert max(off(got[f], free[f]) for f in got) > .01, (hips, around)
# The stretch into the Cycle key goes to that key's own pose, though its frame shows the one it plays again from: as into the same key
# Smooth, and the same each time round.
for around in (False, True):
    rig("again", around, 5, True, "LINEAR")
    got = played()
    far = max((round(off(got[f], got[f + 10]), 4), f) for f in range(6, END - 9))
    assert far[0] < 2e-3, (around, "from a later key, a loop later, on frame", far)
    for l in {named("Body"), named("Leg" if around else "Body")}:
        layers.active = l
        assert ops.anim.keys_select(layers=str(l.id), frame_start="15", frame_end="15") == DONE
        assert ops.anim.keys_interpolation_set(interp="SMOOTH") == DONE
    plain = played()
    far = max((round(off(got[f], plain[f]), 4), f) for f in range(0, 15))
    assert far[0] < 2e-3, (around, "into the Cycle key, on frame", far)
print("pinned leg cycle: ok")
