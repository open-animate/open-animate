"""Operators' options: every one is listed and described (the Python docs are made from the list), a misspelled one is
refused with the name meant, and an operator of your own goes by plain names."""

import re
from pathlib import Path

import _oanim
import oanim

ROOT = Path(__file__).resolve().parent.parent
TYPES = {"bool", "int", "float", "str", "choice"}
ops = {op["idname"]: op for op in _oanim.ops_list()}

# --- The list names operators that exist, each option typed and described in a line.
for idname in _oanim.ops_options_listed():
    assert idname in ops, f"op_options.cc lists {idname}, which isn't an operator"
listed = set()
for idname, op in ops.items():
    names = [o["name"] for o in op["options"]]
    assert len(names) == len(set(names)), f"{idname} lists an option twice: {names}"
    listed.update(names)
    for option in op["options"]:
        where = f"{idname} {option['name']}"
        assert option["type"] in TYPES, f"{where}: type {option['type']!r}"
        assert bool(option["choices"]) == (option["type"] == "choice"), f"{where}: choices {option['choices']}"
        text = option["description"]
        assert option["internal"] == (not text), f"{where}: no description"
        assert len(text) <= 130 and not text.endswith("."), f"{where}: {text!r}"
    # What its panel shows can be given from a script too.
    for name in op["panel"]:
        assert name in names, f"{idname} shows {name} in its panel, but op_options.cc doesn't list it"

# --- Every option the source reads is listed for some operator. (Which operator reads which is checked as the tests
# run: OANIM_CHECK_OPTIONS=1 in CMakeLists.txt.)
read = re.compile(r'\bop_(?:arg|has_arg|arg_bool|arg_int|arg_float|arg_used)\(C, "(\w+)"')
found = set()
for file in sorted((ROOT / "src").rglob("*.cc")):
    for name in read.findall(file.read_text(encoding="utf-8", errors="replace")):
        found.add(name)
        assert name in listed, f"{file.name} reads the option {name}, which op_options.cc doesn't list"
assert len(found) > 200, len(found)

# --- Menus, drags and the like stay out of the docs.
for idname, op in ops.items():
    if re.search(r"_(menu|pie|popup|hovered|modal|adjust)$", idname):
        assert op["mouse_only"], f"{idname} needs a mouse: add it to MOUSE_ONLY in op_options.cc"
assert not ops["mesh.primitive_box_add"]["mouse_only"]


# --- A misspelled option is refused, with the name meant, and the operator doesn't run.
def refused(call, *words):
    try:
        call()
    except TypeError as error:
        for word in words:
            assert word in str(error), f"{error} doesn't say {word}"
        return
    raise AssertionError("a misspelled option was let through")


doc = oanim.context.document
layers = len(list(doc.layers)) if hasattr(doc, "layers") else len(list(oanim.data.layers))
refused(lambda: oanim.ops.mesh.primitive_box_add(widht=2), "widht", "'width'")
refused(lambda: oanim.ops.layer.switch_set(chlid="A"), "'child'")
refused(lambda: oanim.ops.gradient.stops_reverse(zzz=1), "It has: layer")
refused(lambda: oanim.ops.layer.new(name="x"), "no options")
assert len(list(oanim.data.layers)) == layers
# A right one goes through, as does one only the app passes; an operator that isn't there says so instead.
assert oanim.ops.layer.new() == {"FINISHED"}
assert oanim.ops.mesh.primitive_box_add(width=2, height=1, fill=True) == {"FINISHED"}
oanim.ops.mesh.translate(move_x=0.1, setup=False)
try:
    oanim.ops.layer.no_such_thing(width=2)
    raise AssertionError("an operator that isn't there ran")
except KeyError:
    pass


# --- Your own operator: plain names, and the older ones with bl_ before them still work.
class Plain(oanim.types.Operator):
    idname = "test.plain"
    label = "Plain Names"
    description = "Adds a layer"

    def execute(self, context):
        oanim.ops.layer.new()
        return {"FINISHED"}


class Older(oanim.types.Operator):
    bl_idname = "test.older"
    bl_label = "Older Names"
    bl_options = {"REGISTER", "UNDO"}

    def execute(self, context):
        oanim.ops.layer.new()
        return {"FINISHED"}


for cls, idname, label in ((Plain, "test.plain", "Plain Names"), (Older, "test.older", "Older Names")):
    oanim.utils.register_class(cls)
    info = next(op for op in _oanim.ops_list() if op["idname"] == idname)
    assert info["name"] == label and info["is_python"], info
    before = len(list(oanim.data.layers))
    category, name = idname.split(".")
    run = getattr(getattr(oanim.ops, category), name)
    assert run() == {"FINISHED"}
    assert len(list(oanim.data.layers)) == before + 1
    oanim.ops.ed.undo()
    assert len(list(oanim.data.layers)) == before, "running one is one undo step"
    refused(lambda: run(size=1), "no options")
    oanim.utils.unregister_class(cls)
    assert not any(op["idname"] == idname for op in _oanim.ops_list())

# --- Running one is an undo step unless it says undo = False; one of the older names only if its bl_options say so.
class NoUndo(oanim.types.Operator):
    idname = "test.no_undo"
    label = "No Undo"
    undo = False

    def execute(self, context):
        return {"FINISHED"}


class OlderNoOptions(oanim.types.Operator):
    bl_idname = "test.older_no_options"
    bl_label = "Older, No Options"

    def execute(self, context):
        return {"FINISHED"}


for cls, undo in ((Plain, True), (Older, True), (NoUndo, False), (OlderNoOptions, False)):
    oanim.utils.register_class(cls)
    idname = cls.idname or cls.bl_idname
    info = next(op for op in _oanim.ops_list() if op["idname"] == idname)
    assert info["undo"] is undo, (idname, info["undo"])
    oanim.ops.layer.new()
    layers = len(list(oanim.data.layers))
    assert getattr(oanim.ops.test, idname.split(".")[1])() == {"FINISHED"}
    oanim.ops.ed.undo()
    # Undo takes back the run, or with no step of its own, the new layer before it.
    assert len(list(oanim.data.layers)) == (layers if undo else layers - 1), idname
    oanim.utils.unregister_class(cls)
OlderNoOptions.bl_options = {"UNDOO"}
try:
    oanim.utils.register_class(OlderNoOptions)
    raise AssertionError("a misspelled bl_options entry was taken")
except ValueError as error:
    assert "UNDOO" in str(error), error

print("operator options ok")


# --- One of your own can't take the name of one of the app's, nor take that one away.
class Mine(oanim.types.Operator):
    idname = "layer.new"
    label = "Mine"

    def execute(self, context):
        return {"CANCELLED"}


try:
    oanim.utils.register_class(Mine)
    raise SystemExit("the app's own operator was replaced")
except ValueError as e:
    assert "layer.new" in str(e), e
oanim.utils.unregister_class(Mine)
assert oanim.ops.layer.new() == {"FINISHED"}, "still the app's"


# --- One that calls itself is stopped with an error, not let on till the app falls over.
class Again(oanim.types.Operator):
    idname = "test.again"
    label = "Again"
    runs = 0

    def execute(self, context):
        Again.runs += 1
        oanim.ops.test.again()
        return {"FINISHED"}


oanim.utils.register_class(Again)
oanim.ops.test.again()
assert 10 <= Again.runs <= 100, Again.runs
first, Again.runs = Again.runs, 0
oanim.ops.test.again()
assert Again.runs == first, "the count starts again each time"
oanim.utils.unregister_class(Again)
print("own operators: OK")
