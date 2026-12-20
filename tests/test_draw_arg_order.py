"""Drawing calls give a line's thickness before its corner flags.

The UI library's AddRect, AddPolyline and PathStroke take (..., thickness, flags) since its 1.92.8. A call written in
the old order with one argument fewer (AddRect(a, b, colour, rounding, corners)) still compiles, since flags turn into a
number, and draws its outline that many pixels thick: the Brush row's hover edge drew a grey box 160 pixels thick over
the rows above it. The full old order (six arguments, flags then thickness) is turned round by the library itself.

Run with:  OpenAnimate --background --python tests/test_draw_arg_order.py
"""

import os
import re

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src")
FLAGS = re.compile(r"ImDrawFlags|Corners|\bflags\b|\bcorners\b|\bClosed\b|\btrue\b|\bfalse\b")


def call_args(text, open_at):
    """The top-level arguments of the call whose '(' is at open_at."""
    depth, current, args = 0, "", []
    for c in text[open_at:]:
        if c in "([{":
            depth += 1
            if depth == 1:
                continue
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                args.append(current.strip())
                return args
        if c == "," and depth == 1:
            args.append(current.strip())
            current = ""
        else:
            current += c
    return args


def wrong_order(text):
    """(line, call) for each call that puts flags where the thickness goes."""
    found = []
    for m in re.finditer(r"\b(AddRect|PathStroke|AddPolyline)\s*\(", text):
        name, args = m.group(1), call_args(text, m.end() - 1)
        thickness_at = {"AddRect": 4, "PathStroke": 1, "AddPolyline": 3}[name]
        last_is_thickness = len(args) == thickness_at + 1
        if last_is_thickness and FLAGS.search(args[thickness_at]):
            found.append((text.count("\n", 0, m.start()) + 1, name + "(" + ", ".join(args) + ")"))
    return found


# The check itself finds the old order, and lets the new and the full old order by.
assert wrong_order("dl->AddRect(a, b, col, 4.0f, ImDrawFlags_RoundCornersRight);")
assert wrong_order("dl->PathStroke(col, ImDrawFlags_Closed);")
assert wrong_order("dl->AddPolyline(p, n, col, flags);")
assert not wrong_order("dl->AddRect(a, b, col, 4.0f, 1.0f, ImDrawFlags_RoundCornersRight);")
assert not wrong_order("dl->AddRect(a, b, col, 4.0f, ImDrawFlags_RoundCornersRight, 1.5f);")
assert not wrong_order("dl->AddRect(a, b, col, 4.0f, 2.0f);")
assert not wrong_order("dl->PathStroke(col, 0, 1.5f);")

bad = []
for folder, _, files in os.walk(ROOT):
    for name in files:
        if name.endswith((".cc", ".hh")):
            path = os.path.join(folder, name)
            with open(path, encoding="utf-8", errors="replace") as f:
                bad += ["%s:%d: %s" % (os.path.relpath(path, ROOT), line, call) for line, call in wrong_order(f.read())]
assert not bad, "flags where the thickness goes:\n" + "\n".join(bad)
print("drawing calls' thickness before flags: OK")
