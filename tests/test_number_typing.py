"""Typing into a number field (editors/number_field.cc): a click without a drag turns the field into a text box, and
Enter keeps what was typed. Taking the text box over must not read as the field let go: panels that begin their change
when a field is pressed and end it when it is let go (Properties' Selected Points) dropped it there, so the first value
typed did nothing and it took typing it again.

Run with:  OpenAnimate --background --python tests/test_number_typing.py
"""

import oanim

number_type = oanim._oanim.number_type
X, Y = 60.0, 18.0

frames = number_type(1.0, [
    (X, Y, False, "", False),   # over it
    (X, Y, True, "", False),    # pressed
    (X, Y, False, "", False),   # let go without a drag: typing
    (X, Y, False, "", False),
    (X, Y, False, "2.5", False),
    (X, Y, False, "", True),    # Enter
    (X, Y, False, "", False),
])
assert frames[1]["activated"] and not frames[1]["deactivated"], frames[1]
assert frames[2]["typing"], ("a click types into it", frames[2])
assert not any(f["deactivated"] for f in frames[:5]), (
    "taking the text box over isn't letting go", [f["deactivated"] for f in frames])
assert not any(f["activated"] for f in frames[2:]), ("pressed once", [f["activated"] for f in frames])
assert frames[5]["deactivated"] and frames[5]["after_edit"], ("Enter lets go after an edit", frames[5])
assert frames[5]["changed"] and abs(frames[5]["value"] - 2.5) < 1e-9, frames[5]
assert abs(frames[-1]["value"] - 2.5) < 1e-9
assert sum(f["deactivated"] for f in frames) == 1, [f["deactivated"] for f in frames]

# A key over it (here minus) is an edit too, as a drag a frame long: active, changed, let go of. Without that nothing that takes
# an edit heard of it: no undo step, no unsaved mark.
frames = number_type(1.5, [(X, Y, False, text, False) for text in ("", "-", "", "")])
assert frames[-1]["value"] == -1.5 and sum(f["changed"] for f in frames) == 1, frames
assert [f["activated"] for f in frames] == [False, True, False, False], [f["activated"] for f in frames]
assert [f["after_edit"] for f in frames] == [False, False, True, False] == [f["changed"] for f in frames], frames
assert not any(f["activated"] for f in number_type(0.0, [(X, Y, False, text, False) for text in ("", "-", "")])), "nothing to change"

print("number typing: OK")
