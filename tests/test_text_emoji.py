"""An emoji, two places long in text, is never cut in half by a style or an edit.

Run with:  OpenAnimate --background --python tests/test_text_emoji.py
"""

import oanim

doc, L, ops = oanim.data.document, oanim.data.layers, oanim.ops
OK, NO = {"FINISHED"}, {"CANCELLED"}

GRIN, BEAM, STAR = "\U0001F600", "\U0001F601", "\U0001F31F"  # (the first two share their first half)
SIGN = "\U0001F200"  # (its second half is GRIN's)


def text(body):
    ops.wm.read_homefile(confirmed="1")
    assert ops.layer.new_text(text=body) == OK
    return L.active


# --- A style that starts or ends inside one takes it whole
body = "a" + GRIN + "b"
for start, end, bold in ((1, 2, GRIN), (2, 3, GRIN), (0, 2, "a" + GRIN), (2, 4, GRIN + "b"), (3, 4, "b")):
    layer = text(body)
    assert ops.text.style_set(start=str(start), end=str(end), bold="1") == OK, (start, end)
    assert layer.text_body == body, (start, end, ascii(layer.text_body))
    got = "".join(r["text"] for r in layer.text_runs if r["weight"] >= 700)
    assert got == bold, (start, end, ascii(got))

# --- One changed for another that shares a half of it
for was, now in (("a" + GRIN + "b", "a" + BEAM + "b"), (GRIN, BEAM), (GRIN + GRIN, BEAM + GRIN), (GRIN + GRIN, GRIN + BEAM),
                 ("x" + GRIN, "x" + STAR), (GRIN + BEAM, GRIN), (GRIN, GRIN + BEAM),
                 (GRIN, SIGN), ("a" + GRIN + "b", "a" + SIGN + "b"), (SIGN + GRIN, GRIN + GRIN)):
    layer = text(was)
    layer.text_body = now
    assert layer.text_body == now, (ascii(was), ascii(now), ascii(layer.text_body))

print("ok")
