"""Makes the downloads of a release from a finished build: one folder with everything Open Animate needs to run on a
PC that has nothing else installed, a zip of it, and the installer.

    python tools/package_windows.py              the folder, the zip and the installer, in build/package
    python tools/package_windows.py --folder     the folder alone

The folder holds the app, its DLLs, Microsoft's C++ runtime, Python with its standard library, the scripts, fonts,
brushes and splash picture, and every licence. Only files the open-source release has go in (tools/release_files.py),
and the iPad page's built engine; a file that names a folder of this computer stops it.

Needs Python 3.14 (the one the app was built with), the Visual Studio Build Tools, Pillow and Edge, and Inno Setup 6.7
or later for the installer.
"""

import compileall
import glob
import os
import py_compile
import re
import shutil
import subprocess
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from release_files import ROOT, new_files, shipped_files  # noqa: E402

BUILD = os.path.join(ROOT, "build", "bin", "RelWithDebInfo")
OUT = os.path.join(ROOT, "build", "package")
DEPS = os.path.join(ROOT, "build", "_deps")

# The parts of Microsoft's C++ runtime the app and its DLLs load (allowed beside a program by its licence).
RUNTIME = ("msvcp140.dll", "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll")
# Of Python: no tests, no Tk windows, no installers of other packages.
NOT_PYTHON = {"test", "idlelib", "tkinter", "turtledemo", "turtle.py", "ensurepip", "venv", "site-packages", "__pycache__",
              "__phello__", "__hello__.py"}
NOT_DLLS = re.compile(r"(^_(test|ctypes_test|tkinter)|^tcl|^tk|^libtommath|^zlib1|\.ico$|\.cat$)", re.I)
# Each library's licence, as its source has it.
LICENCES = {"SDL": "sdl3-src/LICENSE.txt", "Dear ImGui": "imgui-src/LICENSE.txt", "FreeType": "freetype-src/docs/FTL.TXT",
            "pybind11": "pybind11-src/LICENSE", "earcut.hpp": "earcut-src/LICENSE", "miniz": "miniz-src/LICENSE",
            "JSON for Modern C++": "json-src/LICENSE.MIT", "Clipper2": "clipper2-src/LICENSE",
            "QR Code generator": "qrcodegen-src/Readme.markdown", "NanoSVG": "nanosvg-src/LICENSE.txt"}


def version():
    text = open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8").read()
    return re.search(r"project\(OpenAnimate VERSION (\d+\.\d+\.\d+)", text).group(1)


def runtime_dir():
    """The newest C++ runtime of the Visual Studio here."""
    found = [f for base in (os.environ.get("ProgramFiles(x86)", ""), os.environ.get("ProgramFiles", ""))
             for f in glob.glob(os.path.join(base, "Microsoft Visual Studio", "*", "*", "VC", "Redist", "MSVC", "*", "x64",
                                             "Microsoft.VC*.CRT")) if "debug" not in f.lower()]
    if not found:
        sys.exit("No C++ runtime (VC\\Redist) in the Visual Studio here")
    return max(found, key=lambda f: [int(n) for n in re.findall(r"\d+", f.split("MSVC")[1])])


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


def copy_app_files(folder, engine_needed=True):
    """The scripts, fonts, brushes, splash picture and licences, as every system's download has them. Without
    `engine_needed` the iPad page's engine may be missing (the page then draws with the computer's lines only)."""
    # The app's own files: those in git, or new and not ignored, never whatever else lies in the folders.
    for rel in sorted(set(shipped_files() + new_files())):
        for top, to in (("scripts/", "scripts/"), ("data/fonts/", "fonts/"), ("data/brushes/", "brushes/"),
                        ("data/splash/", "splash/")):
            if rel.startswith(top):
                copy(os.path.join(ROOT, rel), os.path.join(folder, to + rel[len(top):]))
    for name in ("oa_engine.js", "oa_engine.wasm"):
        src = os.path.join(ROOT, "scripts", "ipad", name)
        if not os.path.isfile(src):
            if not engine_needed:
                continue
            sys.exit("Build the iPad engine first: python tools/build_web_engine.py")
        copy(src, os.path.join(folder, "scripts", "ipad", name))
    copy(os.path.join(ROOT, "LICENSE"), os.path.join(folder, "LICENSE.txt"))
    copy(os.path.join(ROOT, "THIRD_PARTY_NOTICES.md"), os.path.join(folder, "licenses", "THIRD_PARTY_NOTICES.md"))
    for name, src in LICENCES.items():
        if os.path.isdir(os.path.join(DEPS, src.split("/")[0])):  # (FreeType is the system's on Linux and the Mac)
            copy(os.path.join(DEPS, src), os.path.join(folder, "licenses", name + ".txt"))


def make_folder(folder):
    if os.path.isdir(folder):
        shutil.rmtree(folder)
    exe = os.path.join(BUILD, "OpenAnimate.exe")
    if not os.path.isfile(exe):
        sys.exit("Build it first: " + exe)
    lines = open(os.path.join(BUILD, "source_paths.txt"), encoding="utf-8").read().splitlines()
    python = lines[1]

    for name in ["OpenAnimate.exe", "SDL3.dll", "python3.dll"] + [
            os.path.basename(f) for f in glob.glob(os.path.join(BUILD, "python3[0-9]*.dll"))]:
        copy(os.path.join(BUILD, name), os.path.join(folder, name))
    for name in RUNTIME:
        copy(os.path.join(runtime_dir(), name), os.path.join(folder, name))

    copy_app_files(folder)

    lib = os.path.join(folder, "python", "Lib")
    shutil.copytree(os.path.join(python, "Lib"), lib,
                    ignore=lambda d, names: [n for n in names if n == "__pycache__" or (
                        n in NOT_PYTHON and os.path.samefile(d, os.path.join(python, "Lib")))])
    for name in os.listdir(os.path.join(python, "DLLs")):
        if not NOT_DLLS.search(name):
            copy(os.path.join(python, "DLLs", name), os.path.join(folder, "python", "DLLs", name))
    # Compiled ahead, so the first start is quick and nothing has to be written beside the app. The scripts' copies
    # are checked against the source, so one edited still runs as edited.
    unchecked, checked = py_compile.PycInvalidationMode.UNCHECKED_HASH, py_compile.PycInvalidationMode.CHECKED_HASH
    ok = compileall.compile_dir(lib, quiet=1, workers=0, stripdir=folder, invalidation_mode=unchecked)
    for part in ("modules", "startup"):
        ok = compileall.compile_dir(os.path.join(folder, "scripts", part), quiet=1, stripdir=folder,
                                    invalidation_mode=checked) and ok
    if not ok:
        sys.exit("Some Python files didn't compile")

    copy(os.path.join(python, "LICENSE.txt"), os.path.join(folder, "licenses", "Python.txt"))


def check_folder(folder):
    """No file names a folder of the computer this was made on, and the app runs from here with no source tree."""
    home = re.escape(os.path.expanduser("~")).encode().replace(rb"\\", rb"[\\/]+")
    user = re.compile(home + b"|" + re.escape(ROOT).encode().replace(rb"\\", rb"[\\/]+"), re.I)
    wide = re.compile(re.escape(os.path.expanduser("~").encode("utf-16-le")), re.I)
    bad = []
    for base, _, names in os.walk(folder):
        for n in names:
            data = open(os.path.join(base, n), "rb").read()
            if user.search(data) or wide.search(data):
                bad.append(os.path.relpath(os.path.join(base, n), folder))
    if bad:
        sys.exit("These name a folder of this computer: " + ", ".join(bad))
    code = ("import sys, os, ssl, sqlite3, ctypes, decimal, oanim, _oanim; "
            "home = os.path.normcase(sys.base_prefix); "
            "assert home == os.path.normcase(os.path.join(os.path.dirname(sys.executable or ''), 'python')) or "
            "home.endswith('python'), home; "
            "assert all(os.path.normcase(p).startswith(os.path.dirname(home)) for p in sys.path if p), sys.path; "
            "print('PACKAGED OK')")
    run = subprocess.run([os.path.join(folder, "OpenAnimate.exe"), "--background", "--python-expr", code],
                         capture_output=True, text=True, timeout=120, env={
                             k: v for k, v in os.environ.items() if k.upper() in ("SYSTEMROOT", "TEMP", "TMP", "LOCALAPPDATA")})
    if run.returncode or "PACKAGED OK" not in run.stdout:
        sys.exit("The packaged app doesn't start:\n" + run.stdout + run.stderr)


def make_zip(folder, path):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for base, _, names in os.walk(folder):
            for n in sorted(names):
                full = os.path.join(base, n)
                z.write(full, os.path.join(os.path.basename(folder), os.path.relpath(full, folder)))


def inno():
    for base in (os.environ.get("LOCALAPPDATA", "") + r"\Programs", os.environ.get("ProgramFiles(x86)", ""),
                 os.environ.get("ProgramFiles", "")):
        path = os.path.join(base, "Inno Setup 6", "ISCC.exe")
        if os.path.isfile(path):
            return path
    sys.exit("Needs Inno Setup 6.7 or later (jrsoftware.org)")


def make_installer(folder, ver):
    sys.path.insert(0, os.path.join(ROOT, "tools", "installer"))
    import make_art

    art = os.path.join(OUT, "art")
    if os.path.isdir(art):
        shutil.rmtree(art)
    make_art.make(art)
    run = subprocess.run([inno(), "/Qp", "/DVersion=" + ver, "/DAppFolder=" + folder, "/DArt=" + art, "/O" + OUT,
                          os.path.join(ROOT, "tools", "installer", "open_animate.iss")], capture_output=True, text=True)
    if run.returncode:
        sys.exit(run.stdout + run.stderr)
    return run.stdout


def main():
    ver = version()
    name = "Open Animate " + ver
    folder = os.path.join(OUT, name)
    print("Gathering", folder)
    make_folder(folder)
    check_folder(folder)
    size = sum(os.path.getsize(os.path.join(b, n)) for b, _, ns in os.walk(folder) for n in ns)
    print("  %.0f MB" % (size / 1e6))
    if "--folder" in sys.argv:
        return
    print("Zipping")
    make_zip(folder, os.path.join(OUT, "open-animate-%s-windows-x64.zip" % ver))
    print("Making the installer")
    print(make_installer(folder, ver).strip())
    for f in sorted(os.listdir(OUT)):
        if f.startswith("open-animate-" + ver):
            print("  %s  %.1f MB" % (f, os.path.getsize(os.path.join(OUT, f)) / 1e6))


if __name__ == "__main__":
    main()
