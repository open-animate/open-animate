"""Makes the Mac's download from a finished build on a Mac: `Open Animate.app`, which holds everything it needs, in a
disk image (.dmg) that opens on the app beside a shortcut to Applications, one to be dragged onto the other.

    python3 tools/package_mac.py              the app and its disk image, in build/package
    python3 tools/package_mac.py --app        the app alone

The app holds the program, every library it loads that isn't macOS's own (Homebrew's, theirs included, each made to look
for the others inside the app), Python with its standard library, the scripts, fonts, brushes and splash picture, and
every licence. It runs on the macOS of the Mac it was made on, or newer, with the same kind of processor.

It is signed ad hoc: enough for an Apple silicon Mac to run it, but no developer vouches for it, so macOS asks before
the first start. Only files the open-source release has go in (tools/release_files.py), and the iPad page's built engine
where there is one.
"""

import compileall
import os
import plistlib
import py_compile
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import package_windows  # noqa: E402
from package_windows import NOT_PYTHON, ROOT, copy, version  # noqa: E402

BUILD = os.path.join(ROOT, "build", "bin")
OUT = os.path.join(ROOT, "build", "package")
INSIDE = "@executable_path/../Frameworks/"
# Python's parts for a terminal, and tests: they need libraries nothing here uses.
NOT_MODULES = re.compile(r"^(_test|_ctypes_test|_xxtest|xx|_curses|readline|_gdbm|_dbm|_tkinter)")
NOT_PYTHON_MAC = NOT_PYTHON | {"sitecustomize.py", "EXTERNALLY-MANAGED"}


def run(*args, **more):
    got = subprocess.run(args, capture_output=True, text=True, **more)
    if got.returncode:
        sys.exit("%s failed:\n%s%s" % (" ".join(args[:3]), got.stdout, got.stderr))
    return got.stdout


def is_macos(name):
    return name.startswith(("/usr/lib/", "/System/"))


def needed(path):
    """The libraries a program or library asks for, as it names them (not its own name)."""
    own = run("otool", "-D", path).splitlines()[1:]
    lines = run("otool", "-L", path).splitlines()[1:]
    names = [re.match(r"\s+(.+?) \(compatibility", line) for line in lines]
    return [m[1] for m in names if m and m[1] not in own]


def rpaths(path):
    return re.findall(r"cmd LC_RPATH\n\s+cmdsize \d+\n\s+path (.+?) \(offset", run("otool", "-l", path))


def found(name, asked_by):
    """The file a library's name stands for, asked for by the file `asked_by`."""
    here = os.path.dirname(os.path.realpath(asked_by))
    tries = [name]
    if name.startswith("@rpath/"):
        tries = [os.path.join(r, name[7:]) for r in rpaths(asked_by) + [BUILD]]
    for t in tries:
        t = t.replace("@loader_path", here).replace("@executable_path", BUILD)
        if os.path.exists(t):
            return os.path.realpath(t)
    sys.exit("%s needs %s, which isn't here" % (asked_by, name))


def short(name):
    """A library's name inside the app (Python's is the one file of a framework)."""
    base = os.path.basename(name)
    return "libpython3.14.dylib" if base == "Python" else base


def point_inside(path):
    """The file's libraries looked for inside the app, and nowhere on this computer."""
    changes = []
    for name in needed(path):
        if not is_macos(name):
            changes += ["-change", name, INSIDE + short(name)]
    for r in set(rpaths(path)):
        changes += ["-delete_rpath", r]
    if path.endswith(".dylib"):
        changes += ["-id", INSIDE + os.path.basename(path)]
    if changes:
        run("install_name_tool", *changes, path)


def licences(files, folder):
    """Each Homebrew library's licence, and which version of which formula it is."""
    kegs = {}
    for path in files:
        m = re.match(r"(.*/Cellar/([^/]+)/([^/]+))/", os.path.realpath(path))
        if m:
            kegs[m[2]] = (m[1], m[3])
        elif not path.startswith(ROOT):
            sys.exit("Not Homebrew's, so its licence isn't known: " + path)
    rows = []
    for name, (keg, ver) in sorted(kegs.items()):
        texts = [n for n in sorted(os.listdir(keg)) if re.match(r"(?i)(licen[cs]e|copying|copyright|ftl|gpl|lgpl)", n)
                 and os.path.isfile(os.path.join(keg, n))]
        for n in texts:
            copy(os.path.join(keg, n), os.path.join(folder, name, n))
        rows.append("- %s %s%s" % (name, ver, "" if texts else " (no licence file with it: see its page)"))
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "SOURCES.txt"), "w", encoding="utf-8") as f:
        f.write("SDL3's version is in cmake/Dependencies.cmake in Open Animate's source.\n\n"
                "The other libraries in Contents/Frameworks and Python are Homebrew's, only their places changed. Each one's\n"
                "licence is in the folder of its name here; its page, https://formulae.brew.sh/formula/<name>, names its\n"
                "source code and how it was built:\n\n%s\n" % "\n".join(rows))


def make_icon(path):
    """The app's icon at the sizes a Mac asks for."""
    folder = os.path.join(OUT, "icon.iconset")
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(folder)
    for size in (16, 32, 128, 256):
        for scale, more in ((1, ""), (2, "@2x")):
            if size * scale <= 256:
                run("sips", "-z", str(size * scale), str(size * scale), os.path.join(ROOT, "data", "icon", "open_animate.png"),
                    "--out", os.path.join(folder, "icon_%dx%d%s.png" % (size, size, more)))
    run("iconutil", "-c", "icns", folder, "-o", path)
    shutil.rmtree(folder)


def make_app(app):
    if os.path.isdir(app):
        shutil.rmtree(app)
    exe = os.path.join(BUILD, "OpenAnimate")
    if not os.path.isfile(exe):
        sys.exit("Build it first: " + exe)
    contents = os.path.join(app, "Contents")
    files, frameworks = os.path.join(contents, "Resources"), os.path.join(contents, "Frameworks")
    program = os.path.join(contents, "MacOS", "OpenAnimate")
    copy(exe, program)
    if not os.path.isfile(os.path.join(ROOT, "scripts", "ipad", "oa_engine.wasm")):
        print("No iPad engine here: Draw on iPad draws with the computer's lines only")
    package_windows.copy_app_files(files, engine_needed=False)

    python = os.path.join(sys.base_prefix, "lib", "python3.14")
    lib = os.path.join(files, "python", "lib", "python3.14")
    shutil.copytree(python, lib, ignore=lambda d, names: [n for n in names if n == "__pycache__" or (
        d == python and (n in NOT_PYTHON_MAC or n.startswith("config-3.14"))) or (
        d.endswith("lib-dynload") and NOT_MODULES.match(n))])
    unchecked, checked = py_compile.PycInvalidationMode.UNCHECKED_HASH, py_compile.PycInvalidationMode.CHECKED_HASH
    ok = compileall.compile_dir(lib, quiet=1, workers=0, stripdir=files, invalidation_mode=unchecked)
    for part in ("modules", "startup"):
        ok = compileall.compile_dir(os.path.join(files, "scripts", part), quiet=1, stripdir=files,
                                    invalidation_mode=checked) and ok
    if not ok:
        sys.exit("Some Python files didn't compile")

    # Every library the program and Python's modules load, one after another.
    dynload = os.path.join(lib, "lib-dynload")
    modules = [os.path.join(dynload, n) for n in sorted(os.listdir(dynload)) if n.endswith(".so")]
    libs, todo = {}, [(exe, program)] + [(os.path.join(python, "lib-dynload", os.path.basename(m)), m) for m in modules]
    changed = [inside for _, inside in todo]
    while todo:
        source, _ = todo.pop()
        for name in needed(source):
            if is_macos(name):
                continue
            real, at = found(name, source), os.path.join(frameworks, short(name))
            if short(name) not in libs:
                libs[short(name)] = real
                copy(real, at)
                os.chmod(at, 0o755)
                changed.append(at)
                todo.append((real, at))
            elif libs[short(name)] != real:
                sys.exit("Two libraries are called %s: %s and %s" % (short(name), libs[short(name)], real))
    licences([p for p in libs.values()] + [python + "/os.py"], os.path.join(files, "licenses", "mac"))
    for path in changed:
        os.chmod(path, 0o755)
        if path == program:
            run("strip", "-x", path)  # (its functions' names stay, for crash reports)
        point_inside(path)

    make_icon(os.path.join(files, "OpenAnimate.icns"))
    ver = version()
    with open(os.path.join(contents, "Info.plist"), "wb") as f:
        plistlib.dump({
            "CFBundleName": "Open Animate", "CFBundleDisplayName": "Open Animate",
            "CFBundleIdentifier": "org.openanimate.OpenAnimate", "CFBundleExecutable": "OpenAnimate",
            "CFBundleIconFile": "OpenAnimate", "CFBundlePackageType": "APPL", "CFBundleInfoDictionaryVersion": "6.0",
            "CFBundleShortVersionString": ver, "CFBundleVersion": ver,
            "LSMinimumSystemVersion": run("sw_vers", "-productVersion").split(".")[0] + ".0",
            "LSApplicationCategoryType": "public.app-category.graphics-design",
            "NSHighResolutionCapable": True, "NSSupportsAutomaticGraphicsSwitching": True,
            "NSLocalNetworkUsageDescription": "Draw on iPad shows the drawing on an iPad on the same network.",
            "CFBundleDocumentTypes": [{
                "CFBundleTypeName": "Open Animate project", "CFBundleTypeRole": "Editor",
                "LSHandlerRank": "Owner", "LSItemContentTypes": ["org.openanimate.oanim"]}],
            "UTExportedTypeDeclarations": [{
                "UTTypeIdentifier": "org.openanimate.oanim", "UTTypeDescription": "Open Animate project",
                "UTTypeConformsTo": ["public.data"], "UTTypeTagSpecification": {"public.filename-extension": ["oanim"]}}],
        }, f)
    # A changed file's signature no longer holds: each signed again, the app itself last.
    for path in changed:
        if path != program:
            run("codesign", "--force", "--sign", "-", "--timestamp=none", path)
    run("codesign", "--force", "--sign", "-", "--timestamp=none", app)
    run("codesign", "--verify", "--deep", "--strict", app)


CHECK = """
import sys, os, ssl, sqlite3, ctypes, decimal, lzma, bz2, json, oanim, _oanim
app = os.path.dirname(os.path.dirname(sys.executable))
assert sys.base_prefix == app + '/Resources/python', sys.base_prefix
assert all(p.startswith(app) for p in sys.path if p), sys.path
dyld = ctypes.CDLL(None)
dyld._dyld_get_image_name.restype = ctypes.c_char_p
loaded = [dyld._dyld_get_image_name(i).decode() for i in range(dyld._dyld_image_count())]
astray = [l for l in loaded if not l.startswith((app, '/usr/lib/', '/System/'))]
assert not astray, astray
assert oanim.ops.layer.new_text() == {'FINISHED'}
print('PACKAGED OK', len(loaded), 'libraries loaded, all the app\\'s or macOS\\'s')
"""


def check_app(app):
    """No file asks for a library of this computer, and the app starts on its own files alone."""
    bad = []
    for base, _, names in os.walk(app):
        for n in names:
            path = os.path.join(base, n)
            if n.endswith((".so", ".dylib")) or n == "OpenAnimate":
                bad += ["%s: %s" % (n, x) for x in needed(path) + rpaths(path) if not is_macos(x) and not x.startswith(INSIDE)]
    if bad:
        sys.exit("These look outside the app:\n" + "\n".join(bad))
    home = os.path.join(OUT, "home")
    os.makedirs(home, exist_ok=True)
    got = subprocess.run([os.path.join(app, "Contents", "MacOS", "OpenAnimate"), "--background", "--python-expr", CHECK],
                         capture_output=True, text=True, timeout=180, cwd="/",
                         env={"HOME": home, "PATH": "/usr/bin:/bin", "TMPDIR": os.environ.get("TMPDIR", "/tmp")})
    print(got.stdout + got.stderr)
    if got.returncode or "PACKAGED OK" not in got.stdout:
        sys.exit("The packaged app doesn't start (exit code %d)" % got.returncode)


def make_dmg(app, path):
    """The disk image: the app and a shortcut to Applications."""
    held = os.path.join(OUT, "dmg")
    if os.path.isdir(held):
        shutil.rmtree(held)
    os.makedirs(held)
    # (ditto keeps the app's links and signature as they are.)
    run("ditto", app, os.path.join(held, os.path.basename(app)))
    os.symlink("/Applications", os.path.join(held, "Applications"))
    for go in range(5):
        got = subprocess.run(["hdiutil", "create", "-volname", "Open Animate", "-srcfolder", held, "-fs", "HFS+", "-format",
                              "UDZO", "-imagekey", "zlib-level=9", "-ov", path], capture_output=True, text=True)
        if got.returncode == 0:
            break
        # (Something of macOS's own, looking at the new disk, can hold it for a moment: "Resource busy".)
        print(got.stderr.strip())
        time.sleep(5 * (go + 1))
    else:
        sys.exit("hdiutil couldn't make the disk image")
    shutil.rmtree(held)


def check_dmg(path):
    """Opened as whoever downloads it does, the disk holds the shortcut and the app, whole and starting from there."""
    run("hdiutil", "verify", path)
    disk = os.path.join(OUT, "disk")
    os.makedirs(disk, exist_ok=True)
    run("hdiutil", "attach", path, "-readonly", "-nobrowse", "-noautoopen", "-mountpoint", disk)
    try:
        if os.readlink(os.path.join(disk, "Applications")) != "/Applications":
            sys.exit("The disk image's shortcut goes elsewhere")
        app = os.path.join(disk, "Open Animate.app")
        run("codesign", "--verify", "--deep", "--strict", app)
        check_app(app)
    finally:
        subprocess.run(["hdiutil", "detach", disk, "-force"], capture_output=True)


def main():
    app = os.path.join(OUT, "Open Animate.app")
    print("Gathering", app)
    os.makedirs(OUT, exist_ok=True)
    make_app(app)
    check_app(app)
    if "--app" in sys.argv:
        return
    path = os.path.join(OUT, "open-animate-%s-mac-%s.dmg" % (version(), os.uname().machine))
    if os.path.exists(path):
        os.remove(path)
    make_dmg(app, path)
    check_dmg(path)
    print("  %s  %.1f MB" % (os.path.basename(path), os.path.getsize(path) / 1e6))


if __name__ == "__main__":
    main()
