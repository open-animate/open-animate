"""Makes the Python docs' pages, in the website's look: the guides in pages/, and the reference read from the app itself
(its operators and their options, and the members of `oanim`), with the words in reference.py.

    python tools/python_docs/make_docs.py <website folder>

Writes <website folder>/python/. It runs the built app without a window for the reference (OANIM_EXE picks another
one). Run it again after the API, a guide or the website's header changes."""

import html
import inspect
import json
import os
import pathlib
import re
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
VERSION = "0.1"
SITE_URL = "https://openanimate.org/python/"

GUIDES = ["first-script", "operators", "shortcuts", "layers", "drawings", "command-line"]
MORE = ["blender", "changes"]
COLORS = ["green", "blue", "purple", "teal", "pink", "magenta"]

if __name__ == "__main__" and "_oanim" not in sys.modules and "OANIM_DOCS_OUT" not in os.environ:
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    exe = os.environ.get("OANIM_EXE") or str(ROOT / "build/bin" / ("RelWithDebInfo/OpenAnimate.exe" if os.name == "nt" else "OpenAnimate"))
    env = dict(os.environ, OANIM_DOCS_OUT=str(pathlib.Path(sys.argv[1]).resolve()))
    run = subprocess.run([exe, "--background", "--python", str(pathlib.Path(__file__).resolve())], env=env,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8")
    print(run.stdout if run.returncode else run.stdout.strip().splitlines()[-1])
    sys.exit(run.returncode)

sys.path.insert(0, str(HERE))
sys.dont_write_bytecode = True
import reference as ref  # noqa: E402

esc = lambda text: html.escape(text, quote=False)
attr = lambda text: html.escape(text, quote=True)

# --- Python in colour -------------------------------------------------------------------------------------------

KEYWORDS = r"\b(?:import|from|as|class|def|return|for|in|if|elif|else|is|not|and|or|None|True|False|with|raise)\b"
TOKEN = re.compile(r"(?P<c>#[^\n]*)|(?P<s>\"\"\"[\s\S]*?\"\"\"|f?\"[^\"\n]*\"|f?'[^'\n]*')|(?P<k>" + KEYWORDS +
                   r")|(?P<f>[A-Za-z_]\w*(?=\())|(?P<u>(?<![\w.])\d+(?:\.\d+)?)|(?P<d>@\w+)")


def colored(code):
    out, at = [], 0
    for m in TOKEN.finditer(code):
        kind = "k" if m.lastgroup == "d" else m.lastgroup
        out.append(esc(code[at:m.start()]) + f'<span class="{kind}">{esc(m[0])}</span>')
        at = m.end()
    return "".join(out) + esc(code[at:])


COPY = ('<svg viewBox="0 0 14 14" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linejoin="round" aria-hidden="true">'
        '<rect x="4.5" y="4.5" width="8" height="8" rx="2"/><path d="M9.5 1.5h-6a2 2 0 0 0-2 2v6"/></svg>')
MAG = ('<svg viewBox="0 0 18 18" fill="none" stroke="#9aa3b5" stroke-width="2" stroke-linecap="round" aria-hidden="true">'
       '<circle cx="8" cy="8" r="5.5"/><path d="M12.2 12.2 16 16"/></svg>')
DOWN = ('<svg viewBox="0 0 12 12" fill="none" stroke="#9aa3b5" stroke-width="2" stroke-linecap="round" '
        'stroke-linejoin="round" aria-hidden="true"><path d="M2 4l4 4 4-4"/></svg>')


def code_block(text, title="Python", python=True):
    body = colored(text) if python else esc(text)
    return (f'<div class="code"><div class="top"><span>{esc(title)}</span><button class="copy" type="button">{COPY}'
            f'<span>Copy</span></button></div><pre tabindex="0"><code>{body}</code></pre></div>')


# --- Links: code in a text that names something documented links to it --------------------------------------------

LINKS = {}


def code(text):
    """`text` as code, linked to what it names."""
    shown = f"<code>{esc(text)}</code>"
    name = re.sub(r"\(.*$", "", text)
    link = LINKS.get(name) or LINKS.get(re.sub(r"_$", "", name))
    if not link and name.startswith("oanim.ops."):
        link = LINKS.get(".".join(name.split(".")[:3]))
    return f'<a href="{attr(link)}">{shown}</a>' if link else shown


def inline(text, here=""):
    """A line's `code`, **bold** and [links](page)."""
    out = []
    for part in re.split(r"(`[^`]+`)", text):
        if len(part) > 2 and part[0] == part[-1] == "`":
            made = code(part[1:-1])
            # Not a link to the page it is on.
            if here and f'href="{here}"' in made:
                made = f"<code>{esc(part[1:-1])}</code>"
            out.append(made)
            continue
        part = esc(part)
        part = re.sub(r"\*\*(.+?)\*\*", r"<b>\1</b>", part)
        out.append(re.sub(r"\[([^\]]+)\]\(([^)]+)\)", r'<a href="\2">\1</a>', part))
    return "".join(out)


def slug(text):
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")


# --- The guides ---------------------------------------------------------------------------------------------------


class Guide:
    """A page of pages/: "title:" and "card:" lines, "---", then text in a small part of Markdown."""

    def __init__(self, name):
        text = (HERE / "pages" / f"{name}.md").read_text(encoding="utf-8")
        head, self.text = text.split("\n---\n", 1)
        self.name = name
        self.link = f"{name}.html"
        self.head = dict(line.split(": ", 1) for line in head.splitlines())
        self.title, self.card = self.head["title"], self.head["card"]

    def blocks(self):
        """The text as blocks: ("code", language, title, text), ("note", text), ("h2", text), ("list", rows), ..."""
        lines = self.text.strip("\n").split("\n")
        i = 0
        while i < len(lines):
            line = lines[i]
            if not line.strip():
                i += 1
            elif line.startswith("```"):
                language, _, title = line[3:].partition(" ")
                end = lines.index("```", i + 1)
                yield "code", language, title, "\n".join(lines[i + 1:end])
                i = end + 1
            elif line.startswith("## ") or line.startswith("### "):
                yield "h3" if line.startswith("###") else "h2", line.lstrip("# ")
                i += 1
            else:
                end = i
                while end < len(lines) and lines[end].strip() and not lines[end].startswith("```"):
                    end += 1
                rows = lines[i:end]
                if line.startswith("|"):
                    yield "table", [[c.strip() for c in row.strip("|").split("|")] for row in rows]
                elif line.startswith("> "):
                    yield "note", " ".join(row[2:] for row in rows)
                elif line.startswith("- ") or line.startswith("1. "):
                    yield "ul" if line[0] == "-" else "ol", [re.sub(r"^(-|\d+\.) ", "", row) for row in rows]
                else:
                    yield "p", " ".join(rows)
                i = end

    def examples(self):
        """The Python in it, in order: what tests/test_python_docs.py runs."""
        return [(title, text) for kind, *rest in self.blocks() if kind == "code" for language, title, text in [rest]
                if language == "python"]

    def html(self):
        out, heads, lead = [], [], True
        for kind, *rest in self.blocks():
            if kind == "code":
                language, title, text = rest
                out.append(code_block(text, title or "Python", language == "python"))
            elif kind in ("h2", "h3"):
                if kind == "h2":
                    heads.append((slug(rest[0]), rest[0]))
                out.append(f'<{kind} id="{slug(rest[0])}">{inline(rest[0])}</{kind}>')
            elif kind == "table":
                rows = rest[0]
                two = " two" if len(rows[0]) == 2 else ""
                out.append('<div class="tbl">' + "".join(
                    f'<div class="tr{two}{" h" if n == 0 else ""}">' + "".join(
                        f"<span>{inline(c)}</span>" if n == 0 or not c.startswith("`") or c.count("`") > 2 or c[-1] != "`"
                        else inline(c) for c in row) + "</div>" for n, row in enumerate(rows)) + "</div>")
            elif kind == "note":
                out.append(f'<div class="note"><p>{inline(rest[0])}</p></div>')
            elif kind in ("ul", "ol"):
                out.append(f"<{kind}>" + "".join(f"<li>{inline(row)}</li>" for row in rest[0]) + f"</{kind}>")
            else:
                out.append(f'<p{" class=" + chr(34) + "lead" + chr(34) if lead else ""}>{inline(rest[0])}</p>')
                lead = False
        return "\n".join(out), heads


# --- The reference, read from the app -----------------------------------------------------------------------------

TYPE_NAMES = {"str": "str", "enum": "enum", "bool": "bool", "int": "int", "float": "float"}


def tidy(number):
    return f"{number:.6g}"


def property_row(entry, rna, page, owner, search):
    """A property: (name, type, text), or a name the app describes."""
    extra = ""
    if isinstance(entry, str):
        info = rna[entry]
        name, kind = entry, TYPE_NAMES[info["type"]]
        text = info["description"].rstrip(".") + "."
        # What has no more to say than its name.
        if info.get("items"):
            extra = ", ".join(f"<code>{esc(i)}</code>" for i in info["items"])
        elif "min" in info and abs(info["min"]) < 1e5 and abs(info["max"]) < 1e5:
            extra = f"{tidy(info['min'])} to {tidy(info['max'])}"
        if info["read_only"]:
            text += " Read only."
        shown = esc(text)
    else:
        name, kind, text = entry
        shown = inline(text, page)
    search.append([owner, name, f"{page}#{name}", plain(text)])
    found = f"{name} {name.replace('_', ' ')} {plain(text)}".lower()
    return (f'<div class="tr" id="{name}" data-item="{attr(found)}"><code>{name}</code><span class="ty">{kind}</span>'
            f'<span>{shown}{f"<span class=opts>{extra}</span>" if extra else ""}</span></div>')


def plain(text):
    return re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", text).replace("`", "").replace("**", "")


def signature_of(function):
    """A function's signature as a script writes a call: no self, no annotations."""
    parts = []
    star = False
    for p in inspect.signature(function).parameters.values():
        if p.name in ("self", "cls") and not parts and function.__qualname__ != "register_class" \
                and function.__qualname__ != "unregister_class":
            continue
        if p.kind is p.VAR_KEYWORD:
            parts.append(f"**{p.name}")
            continue
        if p.kind is p.KEYWORD_ONLY and not star:
            parts.append("*")
            star = True
        default = json.dumps(p.default) if isinstance(p.default, str) else repr(p.default)
        parts.append(p.name if p.default is p.empty else f"{p.name}={default}")
    return "(" + ", ".join(parts) + ")"


def method_card(entry, function, page, owner, search, prefix=""):
    name = entry["name"]
    signature = signature_of(function)
    args = "".join(f"<div><code>{esc(n)}</code><span>{inline(text, page)}</span></div>" for n, text in entry["args"].items())
    returns = f'<span class="tag">Returns {inline(entry["returns"], page)}</span>' if entry["returns"] else ""
    search.append([owner, prefix + name + signature, f"{page}#{name}", plain(entry["text"])])
    found = f"{name} {name.replace('_', ' ')} {plain(entry['text'])}".lower()
    return (f'<div class="op" id="{name}" data-item="{attr(found)}"><div class="sig"><a class="mono" href="#{name}">'
            f"{colored(prefix + name + signature)}</a>{returns}</div><p>{inline(entry['text'], page)}</p>"
            f'{f"<div class={chr(34)}args m{chr(34)}>{args}</div>" if args else ""}</div>')


def members(entries, source, rna, page, owner, search, prefix=""):
    """Properties as one table, then the methods, in the order given."""
    rows = "".join(property_row(e, rna, page, owner, search) for e in entries if not isinstance(e, dict))
    table = (f'<div class="tbl"><div class="tr h"><span>Name</span><span>Type</span><span>What it is</span></div>{rows}</div>'
             if rows else "")
    return table + "".join(method_card(e, inspect.getattr_static(source, e["name"]), page, owner, search, prefix)
                           if not inspect.ismodule(source) else
                           method_card(e, getattr(source, e["name"]), page, owner, search, prefix)
                           for e in entries if isinstance(e, dict))


def sections(parts, source, rna, page, owner, search):
    out, heads = [], []
    for title, text, entries in parts:
        heads.append((slug(title) + "-", title))
        out.append(f'<section class="art"><h2 id="{slug(title)}-">{esc(title)}</h2>{f"<p>{inline(text, page)}</p>" if text else ""}'
                   f"{members(entries, source, rna, page, owner, search)}</section>")
    return "\n".join(out), heads


def filter_box(label, count, noun):
    return (f'<label class="filter">{MAG}<input type="search" placeholder="{attr(label)}" aria-label="{attr(label)}">'
            f'<span class="n" data-n="# {noun}">{count} {noun}</span></label>')


EMPTY = '<p class="empty" hidden>Nothing here matches. Ctrl K searches every page.</p>'


def operator_text(op):
    """What it does. Notes on options in the app's tooltip are left to the options themselves."""
    text = re.sub(r" \([^()]*=[^()]*\)", "", op["description"]).rstrip(".")
    return re.sub(r"\boptions? (\w+)=", r"\1", text) + "."


def operator_card(op, page, search):
    name = op["idname"].split(".")[1]
    options = [o for o in op["options"] if not o["internal"]]
    if not options:
        inside = ""
    elif len(options) <= 4:
        inside = ", ".join(f"{o['name']}=…" for o in options)
    else:
        inside = "…"
    text = operator_text(op)
    rows = []
    for o in options:
        more = ", ".join(f"<code>{esc(c)}</code>" for c in o["choices"])
        rows.append(f'<div><code>{esc(o["name"])}</code><span class="ty">{"enum" if o["type"] == "choice" else o["type"]}</span>'
                    f'<span>{esc(o["description"])}.{f"<span class=opts>{more}</span>" if more else ""}</span></div>')
    tag = '<span class="tag">Undo step</span>' if op["undo"] else ""
    search.append(["Operators", f"oanim.ops.{op['idname']}()", f"{page}#{name}", text.rstrip(".")])
    found = f"{op['idname']} {name.replace('_', ' ')} {text} {' '.join(o['name'] for o in options)}".lower()
    return (f'<div class="op" id="{name}" data-item="{attr(found)}"><div class="sig"><a class="mono" href="#{name}">'
            f'{colored(f"oanim.ops.{op["idname"]}({inside})")}</a>{tag}</div><p>{esc(text)}</p>'
            f'{f"<div class={chr(34)}args{chr(34)}>{"".join(rows)}</div>" if rows else ""}</div>')


def group_parts(group, names):
    """The group's operators under their headings: [(heading, [names])]. Every one must land under a heading."""
    headings = ref.GROUPS[group][2]
    if not headings:
        return [("", names)]
    parts = {title: [] for title, _ in headings}
    for name in names:
        title = next((t for t, pattern in headings if re.match(pattern, name)), None)
        if title is None:
            raise SystemExit(f"oanim.ops.{group}.{name} has no heading in reference.py's GROUPS")
        parts[title].append(name)
    empty = [t for t, ns in parts.items() if not ns]
    if empty:
        raise SystemExit(f"oanim.ops.{group}: no operator under {empty}")
    return list(parts.items())


# --- Pages --------------------------------------------------------------------------------------------------------


class Site:
    """The website's own header and footer, as support.html has them, for pages one folder down, with Docs the page shown."""

    def __init__(self, folder):
        docs = (folder / "support.html").read_text(encoding="utf-8").replace(' aria-current="page"', "")
        # One folder down; what is in the Python docs' own folder is beside the page.
        down = lambda text: re.sub(r'(href|src)="(?!https?:|#|mailto:|data:)([^"]+)"', r'\1="../\2"', text).replace('="../python/', '="')
        self.nav = down(re.search(r"<header.*?</header>", docs, re.S)[0]).replace(
            '<a href="index.html">Docs</a>', '<a href="index.html" aria-current="page">Docs</a>')
        self.foot = down(re.search(r"<footer.*?</footer>", docs, re.S)[0])
        self.squiggles = "\n".join(down(m) for m in re.findall(r'<img class="sq [^>]*>', docs))
        head = re.search(r"<head>.*?</head>", docs, re.S)[0]
        self.head = down("\n".join(re.findall(r'<link rel="(?:icon|apple-touch-icon|preload)"[^>]*>', head)))

    def page(self, name, title, description, body, art=False):
        full = "Python docs · Open Animate" if name == "index" else f"{title} · Python docs · Open Animate"
        return f'''<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{esc(full)}</title>
<meta name="description" content="{attr(description)}">
<meta property="og:type" content="website">
<meta property="og:site_name" content="Open Animate">
<meta property="og:title" content="{attr(full)}">
<meta property="og:description" content="{attr(description)}">
<meta property="og:url" content="{SITE_URL}{name}.html">
<meta property="og:image" content="https://openanimate.org/og-image.png">
<meta name="twitter:card" content="summary_large_image">
<meta name="theme-color" content="#0f131b">
{self.head}
<link rel="stylesheet" href="../css/site.css">
<link rel="stylesheet" href="python.css">
<script src="../js/site.js" defer></script>
<script src="python.js" defer></script>
</head>
<body class="page-python">
<a class="skip" href="#main">Skip to content</a>
<div class="page">
{self.squiggles if art else ""}
{self.nav}
<div class="bar"><a class="title" href="index.html">Python docs</a><button class="search" type="button" data-search>{MAG}<span>Search the docs</span><kbd>Ctrl K</kbd></button><span class="version" title="For this version of Open Animate">Version {VERSION}</span></div>
{body}
{self.foot}
</div>
<dialog class="find" aria-label="Search the docs"><div class="in">{MAG}<input type="search" placeholder="Search the docs" aria-label="Search the docs" autocomplete="off" spellcheck="false"><button type="button" aria-label="Close"><kbd>Esc</kbd></button></div><div class="hits" role="listbox" aria-label="Results"></div><div class="ft"><span><kbd>↑ ↓</kbd>Move</span><span><kbd>Enter</kbd>Open</span></div></dialog>
</body>
</html>
'''


def side(on, guides, more, reference, under):
    """The list of pages. `under`: the pages shown below the reference page they belong to."""
    def link(page, text, n="", sub=False):
        here = ' aria-current="page"' if page == on else ""
        return (f'<a{" class=" + chr(34) + "sub" + chr(34) if sub else ""} href="{page}"{here}><span>{esc(text)}</span>'
                f'{f"<span class=n>{n}</span>" if n else ""}</a>')

    names = {g.link: g.title for g in guides + more} | {page: name for page, name, _ in reference} | \
            {page: name for subs in under.values() for page, name, _ in subs}
    out = f'<details class="side" open><summary><span>{esc(names.get(on, "Pages"))}</span>{DOWN}</summary><nav class="groups" aria-label="Python docs">'
    out += '<div class="grp"><div class="head">Guides</div>' + "".join(link(g.link, g.title) for g in guides) + "</div>"
    out += '<div class="grp"><div class="head">Reference</div>'
    for page, name, n in reference:
        out += link(page, name, n)
        subs = under.get(page, [])
        if page == on or any(on == p for p, _, _ in subs):
            out += "".join(link(p, text, count, True) for p, text, count in subs)
    out += '</div><div class="grp"><div class="head">More</div>' + "".join(link(g.link, g.title) for g in more) + "</div>"
    return out + "</nav></details>"


def toc(heads):
    if len(heads) < 2:
        return '<div class="toc"></div>'
    return ('<nav class="toc" aria-label="On this page"><div class="head">On this page</div>' +
            "".join(f'<a href="#{i}">{esc(t)}</a>' for i, t in heads) + "</nav>")


def crumbs(*parts):
    *before, last = parts
    return ('<div class="crumb">' + "<span>/</span>".join(
        [f'<a href="{link}">{esc(text)}</a>' if link else f"<span>{esc(text)}</span>" for text, link in before] +
        [f"<b>{esc(last)}</b>"]) + "</div>")


def make(out):
    import importlib

    import _oanim
    import oanim

    site = Site(out)
    folder = out / "python"
    folder.mkdir(exist_ok=True)
    guides, more = [Guide(n) for n in GUIDES], [Guide(n) for n in MORE]
    search = []

    ops = {}
    for op in _oanim.ops_list():
        if not op["mouse_only"]:
            ops.setdefault(op["idname"].split(".")[0], []).append(op)
    if set(ops) != set(ref.GROUPS):
        raise SystemExit(f"GROUPS in reference.py: {sorted(set(ops) ^ set(ref.GROUPS))}")
    group_order = sorted(ops, key=lambda g: (-len(ops[g]), g))
    group_order.sort(key=lambda g: list(ref.GROUPS).index(g))
    total = sum(map(len, ops.values()))

    oanim.ops.wm.read_homefile(confirmed=True)
    layer = oanim.data.layers.active or (oanim.ops.layer.new(), oanim.data.layers.active)[1]
    rna_layer = {p["identifier"]: p for p in _oanim.rna_properties(_oanim.layer_pointer(layer.id))}
    rna_document = {p["identifier"]: p for p in _oanim.rna_properties(oanim.data.document)}

    reference = [("context.html", "oanim.context", ""), ("data.html", "oanim.data", ""), ("ops.html", "oanim.ops", total),
                 ("types.html", "oanim.types", ""), ("utils.html", "oanim.utils", ""), ("keymap.html", "oanim.keymap", ""),
                 ("assets.html", "oanim.assets", ""), ("media.html", "oanim.media", "")]
    under = {"data.html": [("document.html", "Document", ""), ("layer.html", "Layer", ""), ("camera.html", "Camera", "")],
             "ops.html": [(f"ops-{g}.html", g, len(ops[g])) for g in group_order]}

    # What a text's code can link to.
    for page, name, _ in reference:
        LINKS[name] = page
    for group, list_ in ops.items():
        LINKS[f"oanim.ops.{group}"] = f"ops-{group}.html"
        for op in list_:
            LINKS[f"oanim.ops.{op['idname']}"] = f"ops-{group}.html#{op['idname'].split('.')[1]}"
    LINKS.update({"oanim.data.document": "document.html", "oanim.data.camera": "camera.html",
                  "oanim.data.layers": "data.html#layers", "oanim.data.layers.active": "data.html#layers-active",
                  "oanim.data.texts": "data.html#texts", "oanim.types.Operator": "types.html"})
    for name, entries in (("context", ref.CONTEXT), ("utils", ref.UTILS), ("keymap", ref.KEYMAP), ("assets", ref.ASSETS),
                          ("media", ref.MEDIA)):
        for e in entries:
            member = e["name"] if isinstance(e, dict) else e[0]
            LINKS.setdefault(f"oanim.{name}.{member}", f"{name}.html#{member}")
    for _, _, entries in ref.LAYER:
        for e in entries:
            member = e["name"] if isinstance(e, dict) else e if isinstance(e, str) else e[0]
            LINKS[f"layer.{member}"] = f"layer.html#{member}"

    written = {}

    def put(name, title, description, body, art=False):
        written[f"{name}.html"] = site.page(name, title, description, body, art)

    def article(link, title, lead, body, heads, crumb):
        return (f'<main class="three" id="main">{side(link, guides, more, reference, under)}<article class="art">{crumb}'
                f"<h1>{title}</h1>{f'<p class={chr(34)}lead{chr(34)}>{inline(lead, link)}</p>' if lead else ''}{body}</article>{toc(heads)}</main>")

    # --- Guides
    for set_, kind in ((guides, "Guides"), (more, "More")):
        for n, g in enumerate(set_):
            body, heads = g.html()
            if set_ is guides:
                before = set_[n - 1] if n else None
                after = set_[n + 1] if n + 1 < len(set_) else None
                body += '<div class="next">' + \
                    (f'<a class="card" href="{before.link}"><span>Previous</span><b>{esc(before.title)}</b></a>' if before else "") + \
                    (f'<a class="card r" href="{after.link}"><span>Next</span><b>{esc(after.title)}</b></a>' if after else "") + "</div>"
            put(g.name, g.title, g.card, article(g.link, esc(g.title), "", body, heads, crumbs((kind, "index.html"), g.title)))
            search.append(["Guides", g.title, g.link, g.card.rstrip(".")])
            for i, head in heads:
                search.append(["Guides", f"{g.title}: {plain(head)}", f"{g.link}#{i}", "A part of the guide"])

    # --- Operators
    cards = "".join(f'<a class="card mod" href="ops-{g}.html"><code>oanim.ops.{g}</code><p>{esc(ref.GROUPS[g][1])}</p>'
                    f"<span>{len(ops[g])} operators</span></a>" for g in group_order)
    body = f'''<p>Give options by name. They are all optional: what you leave out keeps its usual value, as in the menus.</p>
{code_block('oanim.ops.export.svg(filepath="C:/frames/ball.svg", width=1920)', "Example")}
<h2 id="what-comes-back">What comes back</h2>
<p>An operator returns <code>{{'FINISHED'}}</code>, or <code>{{'CANCELLED'}}</code> when it had nothing to do. The reason is in the Info editor. A misspelled option stops the script and names the one you may have meant.</p>
{code_block("""if oanim.ops.layer.group() == {'CANCELLED'}:
    print("Nothing was grouped")

# Ask first whether it can run now
if oanim.ops.layer.ungroup.poll():
    oanim.ops.layer.ungroup()""", "Example")}
<h2 id="undo">Undo</h2><p>Operators marked <span class="tag">Undo step</span> can be undone, each as one step.</p>
<h2 id="groups">Groups</h2><div class="g2">{cards}</div>'''
    put("ops", "oanim.ops", "Everything the menus and shortcuts do, as commands.",
        article("ops.html", "oanim.ops", "Everything the menus and shortcuts do, as commands. They work on what is active and picked, as they do in the app.",
                body, [("what-comes-back", "What comes back"), ("undo", "Undo"), ("groups", "Groups")],
                crumbs(("Reference", "index.html#reference"), "oanim.ops")))
    for group in group_order:
        page = f"ops-{group}.html"
        title, lead, _ = ref.GROUPS[group]
        by_name = {op["idname"].split(".")[1]: op for op in ops[group]}
        out_, heads = [], []
        for heading, names in group_parts(group, list(by_name)):
            if heading:
                heads.append((slug(heading) + "-", heading))
            out_.append(f'<section class="art">{f"<h2 id={chr(34)}{slug(heading)}-{chr(34)}>{esc(heading)}</h2>" if heading else ""}'
                        + "".join(operator_card(by_name[n], page, search) for n in names) + "</section>")
        box = filter_box("Filter this list", len(by_name), "operators") if len(by_name) > 6 else ""
        put(f"ops-{group}", f"oanim.ops.{group}", lead,
            article(page, f"{esc(title)} operators", lead, box + EMPTY + "\n".join(out_), heads,
                    crumbs(("Reference", "index.html#reference"), ("oanim.ops", "ops.html"), group)))

    # --- Data
    data_crumb = ("oanim.data", "data.html")
    body, heads = sections(ref.LAYER, type(layer), rna_layer, "layer.html", "Layer", search)
    count = sum(len(entries) for _, _, entries in ref.LAYER)
    get = code_block('layer = oanim.data.layers.active       # the active layer\n'
                     'layer = oanim.data.layers["Ball"]      # a layer by name\n'
                     'layers = oanim.data.layers.all()       # every layer, those in groups too', "Get a layer")
    put("layer", "Layer", "One layer of the document: its properties and methods.",
        article("layer.html", "Layer", "One layer of the document: a drawing, a group, a bone layer, an image and so on.",
                get + filter_box("Filter properties and methods", count, "members") + EMPTY + body, heads,
                crumbs(("Reference", "index.html#reference"), data_crumb, "Layer")))
    body, heads = sections(ref.DOCUMENT, object, rna_document, "document.html", "Document", search)
    get = code_block("doc = oanim.data.document\ndoc.fps = 24\ndoc.frame_current = 12", "Example")
    put("document", "Document", "The open document: its frames, size and settings.",
        article("document.html", "Document", "The open document: its frames, size and settings. Get it with `oanim.data.document`.",
                get + filter_box("Filter properties", sum(len(e) for _, _, e in ref.DOCUMENT), "properties") + EMPTY + body, heads,
                crumbs(("Reference", "index.html#reference"), data_crumb, "Document")))
    put("camera", "Camera", "The camera: what renders show.",
        article("camera.html", "Camera", "What renders show. Get it with `oanim.data.camera`.",
                code_block('camera = oanim.data.camera\ncamera.zoom = 2\ncamera.position = (0.5, 0)\ncamera.keyframe_insert("zoom", frame=24)', "Example")
                + members(ref.CAMERA, type(oanim.data.camera), rna_layer, "camera.html", "Camera", search) +
                "<p>It takes keys like a layer does, on the channels <code>position</code>, <code>rotation</code> and <code>zoom</code>: see "
                '<a href="layer.html#keys-">Keys</a>.</p>', [], crumbs(("Reference", "index.html#reference"), data_crumb, "Camera")))

    def collection(title, anchor, text, entries, source, owner, example=""):
        """Members of something small on a page with others: their anchors start with its name."""
        made = members(entries, source, {}, "data.html", owner, found := [], "")
        for e in found:
            name = e[2].split("#")[1]
            made = made.replace(f'id="{name}"', f'id="{anchor}-{name}"').replace(f'href="#{name}"', f'href="#{anchor}-{name}"')
            search.append([e[0], e[1], f"data.html#{anchor}-{name}", e[3]])
        return f'<h2 id="{anchor}-">{title}</h2><p>{inline(text, "data.html")}</p>{example}{made}'

    body = members(ref.DATA[0][2], type(oanim.data), {}, "data.html", "oanim.data", search)
    body += collection("Layers", "layers", "`oanim.data.layers`. Looping over it gives the top level, top first. It takes a name or a "
                       "number in brackets, and `len()`.", ref.LAYERS, type(oanim.data.layers), "oanim.data.layers",
                       code_block('for layer in oanim.data.layers:\n    print(layer.name, layer.type)\n\nball = oanim.data.layers["Ball"]', "Example"))
    body += collection("Texts", "texts", "`oanim.data.texts`. It takes a name in brackets, `in`, `len()` and a loop.", ref.TEXTS,
                       type(oanim.data.texts), "oanim.data.texts",
                       code_block('notes = oanim.data.texts.new("Notes")\nnotes.body = "Slow the jump down"', "Example"))
    text_type = type(oanim.data.texts.new("Docs"))
    body += collection("Text", "text", "One text block.", ref.TEXT, text_type, "Text")
    put("data", "oanim.data", "The open document: its settings, layers, drawings and texts.",
        article("data.html", "oanim.data", "The open document: its settings, layers, drawings and texts.", body,
                [("layers-", "Layers"), ("texts-", "Texts"), ("text-", "Text")],
                crumbs(("Reference", "index.html#reference"), "oanim.data")))

    # --- The other modules
    def module(name, lead, entries, source, example="", after="", heads=(), title=None, prefix=None):
        page = f"{name}.html"
        prefix = f"oanim.{name}." if prefix is None else prefix
        put(name, f"oanim.{name}", plain(lead),
            article(page, title or f"oanim.{name}", lead, example + members(entries, source, {}, page, f"oanim.{name}", search, prefix)
                    + after, list(heads), crumbs(("Reference", "index.html#reference"), f"oanim.{name}")))

    module("context", "What is going on now: the document and the editor under the mouse.", ref.CONTEXT, type(oanim.context),
           code_block("print(oanim.context.document.name)\nprint(oanim.context.area_type)", "Example"))
    module("types", "The class your own operators start from, `oanim.types.Operator`. The guide [Write an operator](operators.html) "
           "builds one.", ref.OPERATOR, _OperatorShown, code_block('''class SayHello(oanim.types.Operator):
    """Say hello in the Info editor"""
    idname = "doc.say_hello"
    label = "Say Hello"

    @classmethod
    def poll(cls, context):
        return context.document is not None

    def execute(self, context):
        print("Hello from", context.document.name)
        return {'FINISHED'}''', "Example"), prefix="")
    module("utils", "Add your own operators to the app.", ref.UTILS, importlib.import_module("oanim.utils"))
    module("keymap", "Put operators on keys. These last until Open Animate closes: see [Add a shortcut](shortcuts.html) for keeping them.",
           ref.KEYMAP, importlib.import_module("oanim.keymap"), code_block('oanim.keymap.add("Viewport", "layer.duplicate", "F6", shift=True)', "Example"))
    module("assets", "The asset library and its brushes.", ref.ASSETS, type(oanim.assets),
           code_block('for brush in oanim.assets.brush_presets(library=True):\n    print(brush["group"], brush["name"])', "Example"))
    found = []
    top = members(ref.TOP, oanim, {}, "media.html", "oanim", found, "oanim.")
    search.extend(found)
    module("media", "Read images, video and sound files. To add one as a layer, use `oanim.ops.media.add`.", ref.MEDIA,
           importlib.import_module("oanim.media"), code_block('print(oanim.media.probe("C:/clips/walk.mp4")["duration"])', "Example"),
           f'<h2 id="on-oanim-itself">On oanim itself</h2><p>A few functions live on <code>oanim</code>.</p>{top}')

    # --- Home
    first = next(text for title, text in guides[0].examples() if title == "ball.py")
    guide_cards = "".join(f'<a class="card bar-card c-{c}" href="{g.link}"><div class="body"><h3>{esc(g.title)}</h3><p>{esc(g.card)}</p></div></a>'
                          for g, c in zip(guides, COLORS))
    mods = [("data.html", "oanim.data", "The open document: its settings, layers, drawings and texts.", "Document, Layer, Camera, Text"),
            ("ops.html", "oanim.ops", "Everything the menus and shortcuts do, as commands.", f"{total} operators in {len(ops)} groups"),
            ("context.html", "oanim.context", "What is going on now: the document and the editor under the mouse.", f"{len(ref.CONTEXT)} properties"),
            ("types.html", "oanim.types", "The class your own operators start from.", "Operator"),
            ("keymap.html", "oanim.keymap", "Put operators on keys.", "add, items and more"),
            ("utils.html", "oanim.utils", "Add your own operators to the app.", f"{len(ref.UTILS)} functions"),
            ("assets.html", "oanim.assets", "The asset library and its brushes.", "Library, brushes, grains"),
            ("media.html", "oanim.media", "Read images, video and sound files.", "probe, pixel, mix")]
    mod_cards = "".join(f'<a class="card mod" href="{link}"><code>{n}</code><p>{esc(p)}</p><span>{esc(c)}</span></a>' for link, n, p, c in mods)
    put("index", "Python docs", "Script Open Animate in Python: guides, and every operator, layer and document property.", f'''<main id="main"><section class="hero2"><div class="l"><h1>Python docs</h1><p>Open Animate can be scripted in Python. Make your own tools, add shortcuts, and do hours of clicking in one go.</p>
<div class="row"><a class="btn btn-green" href="{guides[0].link}">{esc(guides[0].title)}</a><a class="btn btn-dark" href="#reference">Browse the reference</a></div></div>{code_block(first, "ball.py")}</section>
<section class="body2"><h2 id="guides">Guides</h2><div class="g3">{guide_cards}</div>
<h2 id="reference">Reference</h2><p class="sub">Every module, made from the app itself, so it matches version {VERSION}.</p><div class="g3">{mod_cards}</div>
<div class="card strip-card"><div class="text"><h3>Used Blender's Python before?</h3><p class="muted">{esc(more[0].card)}</p></div><a class="btn btn-dark" href="{more[0].link}">{esc(more[0].title)}</a></div></section></main>''', art=True)

    # Guides first in the search, then the reference in the order of the pages.
    order = ["Guides", "Operators", "Layer", "Document"]
    search.sort(key=lambda e: order.index(e[0]) if e[0] in order else len(order))
    written["search.json"] = json.dumps(search, ensure_ascii=False, separators=(",", ":"))
    note = "/* Made by tools/python_docs/make_docs.py in the app's source. */\n"
    written["python.css"] = note + (HERE / "python.css").read_text(encoding="utf-8")
    written["python.js"] = note + (HERE / "python.js").read_text(encoding="utf-8")
    for name, text in written.items():
        (folder / name).write_text(text, encoding="utf-8", newline="\n")
    for old in folder.iterdir():
        if old.name not in written and old.suffix in (".html", ".json", ".css", ".js"):
            old.unlink()
    print(f"Python docs: {len(written)} files, {total} operators, {len(search)} things to search, in {folder}")


class _OperatorShown:
    """The Operator base class with its poll, which a class of your own adds."""

    def execute(self, context):
        pass

    def poll(cls, context):
        pass


if __name__ == "__main__":
    make(pathlib.Path(os.environ["OANIM_DOCS_OUT"]))
