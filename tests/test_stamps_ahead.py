"""A zoom's new stamps made in the background (SceneRenderer::stamps_ask, scene_renderer.cc).

Zoomed in past the document's pixels a brushed line is stamped again in the screen's (traced_line_pixel), so a zoom
that rests at a new size made every such line's stamps again in that frame: on a large file the rest frame
took 26 to 42 ms, 7 to 16 of them traced_line_dabs. Now a drawing made for another zoom stands in at the rest, its new
stamps are made on parallel_background's threads from copies of the lines, and the next render after they come draws
them: the same picture a fresh renderer draws. Meanwhile the renderer says the stamps are coming (stamps_coming), so a
view keeps its image rather than drawing the same again each frame. A drawing waiting for its stamps isn't kept (its
shapes made again once they come, not kept without their lines).

The stamps a render puts on the GPU are limited too (32 MB, stamps_upload_most): past it a drawing whose stamps aren't
there yet stands in as made for another zoom and is drawn by a later render (a test rig's rest uploaded all its lines' new
stamps in one frame, 13.6 ms). Checked here with the limit at a byte: one drawing a render.

Background runs have no GL: there this only checks the switch. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_stamps_ahead.py
"""

import oanim
from oanim import _oanim

ops = oanim.ops
W, H = 320, 240


def apart(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


def inked(picture):
    """Pixels with anything drawn (premultiplied alpha above a quarter)."""
    return sum(1 for i in range(3, len(picture), 4) if picture[i] > 64)


ops.wm.read_homefile(confirmed="1")
assert _oanim.stamps_ahead(True) >= 0
doc = oanim.data.document
doc.frame_current = 0
PS = 2.0 / doc.height
# Zoomed in past the document's pixels (doc.height / 2 a unit): lines stamped in the screen's.
NEAR, NEARER = doc.height * 0.8, doc.height * 1.3
if _oanim.render_kept(64, 48, 100.0, 0.0, 0.0) is None:
    print("stamps ahead: no OpenGL here, skipped")
else:
    # Three boxes with brushed lines (the Ink tool's brush) in the middle of the view.
    for n in range(3):
        assert ops.layer.new() == {"FINISHED"}
        ops.draw.preset_load(name="Ink")
        layer = oanim.data.layers.active
        x0 = -0.12 + 0.08 * n
        assert layer.add_primitive("BOX", [(x0, -0.06), (x0 + 0.06, 0.06)], fill=True)
        layer.set_shape_style(0, line=(0.1, 0.2 + 0.3 * n, 0.6, 1.0), line_width=3.0 * PS)
        assert _oanim.layer_shape_style(layer._id, 0)["brush"], "a brushed line"

    for on in (True, False):
        _oanim.stamps_ahead(on)
        # Seen at one zoom (everything made), then rested at another: a new renderer each time round (renderer=n).
        number = 1 if on else 2
        _oanim.render_kept(W, H, NEAR, 0.0, 0.0, renderer=number)
        _oanim.stamps_ahead_wait()
        before = _oanim.render_kept(W, H, NEAR, 0.0, 0.0, renderer=number)[0]
        assert _oanim.render_kept_state(number)[:2] == (False, True), ("all drawn at the first zoom", on)
        fresh = _oanim.render_kept(W, H, NEARER, 0.0, 0.0, fresh=True)[0]
        asked = _oanim.stamps_ahead()
        rested = _oanim.render_kept(W, H, NEARER, 0.0, 0.0, renderer=number)[0]
        coming, complete, waited = _oanim.render_kept_state(number)
        if on:
            # The stamps asked for, the lines drawn as made for the first zoom meanwhile.
            assert _oanim.stamps_ahead() - asked >= 3, ("lines asked for", _oanim.stamps_ahead() - asked)
            # (Small lines: their stamps may have come already, so `coming` may be either.)
            assert not complete and waited, ("stood in for only for the stamps", waited, complete)
            assert inked(rested) >= 0.7 * inked(fresh) > 0, ("drawn as made for another zoom", inked(rested),
                                                             inked(fresh))
            _oanim.stamps_ahead_wait()
            assert _oanim.render_kept_state(number)[0] is False, "not coming once made"
            rested = _oanim.render_kept(W, H, NEARER, 0.0, 0.0, renderer=number)[0]
            coming, complete, waited = _oanim.render_kept_state(number)
        else:
            assert _oanim.stamps_ahead() == asked, "none asked for while off"
            assert not coming and not waited
        # Rendered again until complete (with it off a few drawings may stand in for a render or two).
        for _ in range(4):
            if complete:
                break
            rested = _oanim.render_kept(W, H, NEARER, 0.0, 0.0, renderer=number)[0]
            coming, complete, waited = _oanim.render_kept_state(number)
        assert complete, ("complete", on)
        assert apart(rested, fresh) <= 1, ("as a fresh renderer draws it", on, apart(rested, fresh))
        # Its lines kept as made: the same again.
        again = _oanim.render_kept(W, H, NEARER, 0.0, 0.0, renderer=number, touch=True)[0]
        assert apart(again, fresh) <= 1, ("drawn again the same", on, apart(again, fresh))
        print("stamps ahead:", "on" if on else "off", "ok")

    # --- The upload limit: at a byte, the first drawing's stamps go up each render, the others stand in.
    _oanim.stamps_ahead(False)
    most = _oanim.stamps_upload_most()
    _oanim.stamps_upload_most(1)
    _oanim.render_kept(W, H, NEAR, 0.0, 0.0, renderer=3)
    first = _oanim.render_kept(W, H, NEAR, 0.0, 0.0, renderer=3)
    renders = 0
    complete = False
    while not complete and renders < 8:
        rested = _oanim.render_kept(W, H, NEARER, 0.0, 0.0, renderer=3)[0]
        coming, complete, waited = _oanim.render_kept_state(3)
        assert not coming and not waited, "standing in for the upload, not for stamps coming"
        renders += 1
    _oanim.stamps_upload_most(most)
    assert complete, "drawn whole in the end"
    assert renders == 3, ("a drawing's stamps put on the GPU a render", renders)
    fresh = _oanim.render_kept(W, H, NEARER, 0.0, 0.0, fresh=True)[0]
    assert apart(rested, fresh) <= 1, ("as a fresh renderer draws it", apart(rested, fresh))
    print("stamps ahead: upload limit ok")
    _oanim.stamps_ahead(True)
print("stamps ahead ok")
