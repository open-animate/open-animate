"""The Python docs (tools/python_docs): every public member of the API and every operator is documented, what they name is
there, and the guides' examples run as written."""

import contextlib
import importlib
import inspect
import io
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

import _oanim
import oanim

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools" / "python_docs"))
sys.dont_write_bytecode = True
import make_docs  # noqa: E402
import reference as ref  # noqa: E402


def name_of(entry):
    return entry["name"] if isinstance(entry, dict) else entry if isinstance(entry, str) else entry[0]


def names_in(parts):
    return [name_of(e) for _, _, entries in parts for e in entries]


def public(source):
    return {n for n in vars(source) if not n.startswith("_")}


assert oanim.ops.wm.read_homefile(confirmed=True) == {'FINISHED'}
assert oanim.ops.layer.new() == {'FINISHED'}
layer = oanim.data.layers.active
of_layer = {p["identifier"] for p in _oanim.rna_properties(_oanim.layer_pointer(layer.id))}
of_document = {p["identifier"] for p in _oanim.rna_properties(oanim.data.document)}

# --- Every member is documented once, or left out on purpose; nothing documented is gone from the app.
for what, listed, left_out, there in (
        ("Layer", names_in(ref.LAYER), ref.LAYER_LEFT_OUT, public(type(layer)) | of_layer),
        ("Document", names_in(ref.DOCUMENT), ref.DOCUMENT_LEFT_OUT, of_document),
        ("oanim.data", names_in(ref.DATA), ref.DATA_LEFT_OUT, public(type(oanim.data))),
        ("Layers", [name_of(e) for e in ref.LAYERS], set(), public(type(oanim.data.layers))),
        ("Texts", [name_of(e) for e in ref.TEXTS], set(), public(type(oanim.data.texts))),
        ("Text", [name_of(e) for e in ref.TEXT], set(), public(type(oanim.data.texts.new("Notes")))),
        ("Camera", [name_of(e) for e in ref.CAMERA], set(), public(type(oanim.data.camera)) | {"selected"}),
        ("oanim.context", [name_of(e) for e in ref.CONTEXT], set(), public(type(oanim.context))),
        ("Operator", [name_of(e) for e in ref.OPERATOR], set(), public(oanim.types.Operator) | {"poll"}),
        ("oanim.assets", [name_of(e) for e in ref.ASSETS], set(), public(type(oanim.assets)))):
    assert len(listed) == len(set(listed)), f"{what}: listed twice in reference.py: {sorted(listed)}"
    assert not set(listed) & left_out, f"{what}: listed and left out: {set(listed) & left_out}"
    missing = there - set(listed) - left_out
    assert not missing, f"{what}: not in tools/python_docs/reference.py: {sorted(missing)}"
    gone = (set(listed) | left_out) - there
    assert not gone, f"{what}: in reference.py but not in the app: {sorted(gone)}"
for module, entries in (("utils", ref.UTILS), ("keymap", ref.KEYMAP), ("media", ref.MEDIA)):
    source = importlib.import_module("oanim." + module)
    functions = {n for n, f in vars(source).items() if not n.startswith("_") and getattr(f, "__module__", "") == source.__name__}
    assert functions == {name_of(e) for e in entries}, f"oanim.{module}: {functions ^ {name_of(e) for e in entries}}"

# --- Each argument described is one the function takes, and each one it takes is described.
for source, parts in ((type(layer), [e for _, _, es in ref.LAYER for e in es]), (type(oanim.data.camera), ref.CAMERA),
                      (type(oanim.data.layers), ref.LAYERS), (type(oanim.data.texts), ref.TEXTS),
                      (type(oanim.assets), ref.ASSETS), (importlib.import_module("oanim.utils"), ref.UTILS),
                      (importlib.import_module("oanim.keymap"), ref.KEYMAP),
                      (importlib.import_module("oanim.media"), ref.MEDIA), (oanim, ref.TOP)):
    for entry in parts:
        if isinstance(entry, dict):
            signature = make_docs.signature_of(getattr(source, entry["name"]))
            takes = {p for p in inspect.signature(getattr(source, entry["name"])).parameters if p != "self"}
            assert takes == set(entry["args"]), f"{entry['name']}{signature} is described with {sorted(entry['args'])}"

# --- What the texts name is there: operators, groups of them, and modules.
ops = {op["idname"]: op for op in _oanim.ops_list()}
texts = [(f.name, f.read_text(encoding="utf-8")) for f in sorted((ROOT / "tools/python_docs/pages").glob("*.md"))]
texts.append(("reference.py", (ROOT / "tools/python_docs/reference.py").read_text(encoding="utf-8")))
OWN = {"layer.spread", "layer.center", "layer.hide_others"}  # The guides' own operators.
for file, text in texts:
    for name in re.findall(r"oanim\.ops\.(\w+(?:\.\w+)?)", text):
        if name in OWN:
            continue
        ok = name in ops or ("." not in name and any(i.startswith(name + ".") for i in ops)) or \
            (name.endswith("_") and any(i.startswith(name) for i in ops))
        assert ok, f"{file} names oanim.ops.{name}, which isn't there"
        assert name not in ops or not ops[name]["mouse_only"], f"{file} names oanim.ops.{name}, which the docs leave out"

# --- Every operator lands under a heading of its group's page.
groups = {}
for idname, op in ops.items():
    if not op["mouse_only"]:
        groups.setdefault(idname.split(".")[0], []).append(idname.split(".")[1])
assert set(groups) == set(ref.GROUPS), set(groups) ^ set(ref.GROUPS)
for group, names in groups.items():
    placed = [n for _, under in make_docs.group_parts(group, names) for n in under]
    assert sorted(placed) == sorted(names), group
# One that fits under none stops the docs being made, saying which.
group = next(g for g in groups if ref.GROUPS[g][2] and not any(re.match(p, "~nowhere") for _, p in ref.GROUPS[g][2]))
try:
    make_docs.group_parts(group, groups[group] + ["~nowhere"])
    raise AssertionError("an operator under no heading went unsaid")
except SystemExit as e:
    assert "~nowhere has no heading" in str(e), e

# --- The guides' examples run, in order, each guide in a new document. Their example folder is a made-up one here.
with tempfile.TemporaryDirectory() as folder:
    folder = pathlib.Path(folder)
    for name in make_docs.GUIDES + make_docs.MORE:
        guide = make_docs.Guide(name)
        assert guide.title and guide.card.endswith("."), name
        oanim.ops.wm.read_homefile(confirmed=True)
        if name == "command-line":
            oanim.ops.wm.save_as_mainfile(filepath=str(folder / "walk.oanim"))
            shutil.copy(folder / "walk.oanim", folder / "jump.oanim")
        if name == "operators":
            for _ in range(3):
                oanim.ops.layer.new()
            for picked in oanim.data.layers:
                picked.selected = True
        for title, code in guide.examples():
            code = code.replace("C:/animation", folder.as_posix())
            out = io.StringIO()
            try:
                with contextlib.redirect_stdout(out):
                    scope = {"__name__": "__main__", "oanim": oanim, "C": oanim.context, "D": oanim.data}
                    exec(compile(code, f"{name}: {title}", "exec"), scope)
                    if "register" in scope:
                        scope["register"]()
            except BaseException as error:
                raise AssertionError(f"{name}.md, {title}: {type(error).__name__}: {error}") from error
            # And does what the guide says.
            layers = {l.name: l for l in oanim.data.layers.all()}
            if title == "ball.py":
                ball = layers["Ball"]
                assert ball.key_frames == [0, 1, 24] and ball.shape_count == 1, ball.key_frames
                oanim.data.document.frame_current = 24
                assert abs(ball.location_x - 1) < 1e-5
            elif (name, title) == ("first-script", "Python Console"):
                assert abs(layers["Ball"].opacity - 0.5) < 1e-5
            elif (name, title) == ("operators", "Python Console"):
                xs = sorted(l.location_x for l in layers.values())
                assert xs == [0.5 * i for i in range(len(xs))] and len(xs) > 2, xs
                oanim.ops.ed.undo()
                assert all(l.location_x == 0 for l in oanim.data.layers.all()), "Spread Layers isn't one undo step"
                oanim.ops.ed.redo()
            elif title == "pick_layers.py":
                group = oanim.data.layers.active
                assert group.type == 'GROUP' and {c.name for c in group.children} == {"Arm", "Body"}
            elif title == "wave.py":
                assert layers["Arm"].key_frames == [0, 1, 8, 16, 24], layers["Arm"].key_frames
            elif title == "ease.py":
                keys = {k["frame"]: k["interp"] for k in layers["Arm"].keyframes("rotation")}
                assert 16 not in keys and keys[8] == 'EASE_IN_OUT', keys
            elif title == "draw.py":
                assert out.getvalue().strip() == "7 points, 2 shapes", out.getvalue()
            elif title == "style.py":
                assert abs(layers["Sign"].shape_style(0)["fill"][1] - 0.78) < 1e-5
            elif title == "bend.py":
                assert 12 in layers["Sign"].key_frames
            elif title == "export_frames.py":
                assert sorted(f.name for f in folder.glob("*.svg")) == ["jump.svg", "walk.svg"]
            elif title in ("shortcut.py", "shortcut_shift.py"):
                want = ("Window", "layer.new_raster", "F6") if title == "shortcut.py" else ("Viewport", "layer.duplicate", "Shift F6")
                assert want in oanim.keymap.items(), want
            elif title == "my_tools.py":
                assert ("Viewport", "layer.hide_others", "F7") in oanim.keymap.items()
                assert oanim.ops.layer.hide_others() == {'FINISHED'}

for idname in OWN:
    _oanim.unregister_operator(idname)

# --- The pages themselves: made beside a website's page, every link between them going somewhere.
with tempfile.TemporaryDirectory() as folder:
    folder = pathlib.Path(folder)
    (folder / "support.html").write_text('<head><link rel="icon" href="favicon.ico"></head><header class="nav"><a href="index.html">'
                                         '</a><a href="support.html" aria-current="page">Support</a>'
                                         '<a href="python/index.html">Docs</a></header><footer class="footer"></footer>',
                                         encoding="utf-8")
    with contextlib.redirect_stdout(io.StringIO()):
        make_docs.make(folder)
    pages = {f.name: f.read_text(encoding="utf-8") for f in (folder / "python").glob("*.html")}
    assert len(pages) == len(ref.GROUPS) + len(make_docs.GUIDES) + len(make_docs.MORE) + 12, sorted(pages)
    ids = {name: re.findall(r'\sid="([^"]+)"', text) for name, text in pages.items()}
    for name, found in ids.items():
        twice = {i for i in found if found.count(i) > 1}
        assert not twice, f"{name}: ids used twice: {twice}"
    links = [(name, link) for name, text in pages.items() for link in re.findall(r'href="([^"]+)"', text)]
    links += [("search.json", entry[2]) for entry in __import__("json").loads((folder / "python/search.json").read_text(encoding="utf-8"))]
    for name, link in links:
        if link.startswith(("http", "../")) or link == "python.css":
            continue
        page, _, part = link.partition("#")
        page = page or name
        assert page in pages, f"{name} links to {link}"
        assert not part or part in ids[page], f"{name} links to {link}, and {page} has no {part}"
    # The website's links, from one folder down: Docs is these pages, and the page shown.
    for name, text in pages.items():
        assert '<a href="../index.html"></a><a href="../support.html">Support</a><a href="index.html" aria-current="page">Docs</a>' in text, name
    for name, text in pages.items():
        assert "bl_" not in text or name in ("blender.html", "changes.html"), f"{name} says bl_"
        assert "`" not in re.sub(r"<pre.*?</pre>", "", text, flags=re.S).replace("(`)", ""), f"{name} shows a backtick"

# --- A script stopped with a reason says it, as the guide's check of a file does.
with tempfile.TemporaryDirectory() as folder:
    script = pathlib.Path(folder) / "stop.py"
    script.write_text('raise SystemExit("No file called walk")', encoding="utf-8")
    run = subprocess.run([sys.executable, "--background", "--python", str(script)], capture_output=True, text=True)
    assert run.returncode == 1 and "No file called walk" in run.stdout + run.stderr, (run.returncode, run.stdout, run.stderr)
print("python docs OK")
