"""Makes Linux's download of a release from a finished build: an AppImage, one file that runs by itself.

    python3 tools/package_linux.py              the folder and the AppImage, in build/package
    python3 tools/package_linux.py --folder     the folder alone

The AppImage holds the app, its libraries (with FFmpeg as tools/build_ffmpeg_linux.sh makes it), Python with its standard library, the scripts,
fonts, brushes and splash picture, and every licence. What a desktop has of its own stays out, as it must match the
system: the C and C++ libraries, OpenGL, the window system, sound, and the fonts' libraries. So it runs on systems about
as new as the one it was made on, or newer.

Only files the open-source release has go in (tools/release_files.py), and the iPad page's built engine; a file that
names a folder of this computer stops it.

Needs mksquashfs (squashfs-tools), desktop-file-validate, and AppImage's runtime, the small program at the
file's start: runtime-x86_64 from github.com/AppImage/type2-runtime/releases, put in build/package.
"""

import compileall
import os
import py_compile
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from package_windows import NOT_PYTHON, ROOT, copy, copy_app_files, version  # noqa: E402

BUILD = os.path.join(ROOT, "build", "bin")
FFMPEG = os.path.join(ROOT, "build", "ffmpeg")
OUT = os.path.join(ROOT, "build", "package")
ICON = "org.openanimate.OpenAnimate"

# The system's own, never packed: they must match its kernel, graphics driver, desktop or fonts.
SYSTEM = re.compile(
    r"^(ld-linux.*|lib(c|m|mvec|dl|rt|pthread|util|resolv|anl|nss_.*|nsl|stdc\+\+|gcc_s|gomp|atomic|"
    r"GL|GLX|EGL|GLESv2|OpenGL|GLdispatch|drm.*|gbm|glapi|X11|X11-xcb|Xau|Xdmcp|Xext|Xfixes|Xrender|xcb.*|"
    r"wayland-.*|xkbcommon.*|decor.*|asound|pulse.*|pipewire.*|jack|dbus-1|udev|systemd|"
    r"fontconfig|freetype|harfbuzz|fribidi|expat|z|"
    r"glib-2\.0|gobject-2\.0|gio-2\.0|gmodule-2\.0|mount|blkid|selinux|uuid|com_err|p11-kit))\.so")
# Python's parts for a terminal, and tests: they need libraries nothing here uses.
NOT_MODULES = re.compile(r"^(_test|_ctypes_test|_xxtest|xx|_curses|readline|_gdbm|_dbm|_tkinter)")
NOT_PYTHON_LINUX = NOT_PYTHON | {"config-3.14-x86_64-linux-gnu", "sitecustomize.py", "EXTERNALLY-MANAGED", "dist-packages"}

DESKTOP = """[Desktop Entry]
Type=Application
Name=Open Animate
GenericName=2D Animation
Comment=Draw, rig and animate in 2D
Exec=OpenAnimate %f
Icon={icon}
Terminal=false
Categories=Graphics;2DGraphics;VectorGraphics;RasterGraphics;
Keywords=animation;drawing;vector;raster;bones;rig;
MimeType=application/x-openanimate;
StartupWMClass={icon}
"""
MIME = """<?xml version="1.0" encoding="UTF-8"?>
<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">
  <mime-type type="application/x-openanimate">
    <comment>Open Animate project</comment>
    <glob pattern="*.oanim"/>
  </mime-type>
</mime-info>
"""


def run(*args, **more):
    return subprocess.run(args, capture_output=True, text=True, check=True, **more).stdout


def libraries(path):
    """The libraries a program or library loads, theirs included: name → file."""
    found = {}
    for line in run("ldd", path, env=dict(os.environ, LD_LIBRARY_PATH=os.path.join(FFMPEG, "lib"))).splitlines():
        m = re.match(r"\s*(\S+) => (\S.*?) \(0x", line)
        if m:
            found[m[1]] = m[2]
        elif "not found" in line:
            sys.exit("%s needs %s, which isn't here" % (path, line.split()[0]))
    return found


def needed(path):
    """The libraries a file itself asks for."""
    return re.findall(r"\(NEEDED\).*\[(.+)\]", run("readelf", "-d", path))


def packed_libraries(roots):
    """What the packed files need that isn't the system's, one library after another: one only the system's own need
    stays the system's."""
    where, todo, out = {}, list(roots), {}
    for path in roots:
        where.update(libraries(path))
    while todo:
        for name in needed(todo.pop()):
            if name not in out and not SYSTEM.match(name) and name in where:
                out[name] = where[name]
                todo.append(where[name])
    return out


def licences(libs, folder):
    """Each library's licence, and the Ubuntu or Debian package its source is in."""
    packages = {}
    for path in libs:
        real = os.path.realpath(path)
        for at in (path, real, real.replace("/usr/lib/", "/lib/", 1)):
            got = subprocess.run(["dpkg", "-S", at], capture_output=True, text=True)
            if got.returncode == 0:
                packages[got.stdout.split(": ")[0].split(",")[0]] = None
                break
        else:
            sys.exit("No package has " + path + ": its licence isn't known")
    rows = []
    for name in sorted(packages):
        # (Ubuntu Pro's own versions, whose source isn't open to everyone, as these licences ask.)
        if "esm" in run("dpkg-query", "-W", "-f", "${Version}", name):
            sys.exit(name + " is Ubuntu Pro's version: its source can't be offered with the app")
        source, ver = run("dpkg-query", "-W", "-f", "${source:Package} ${source:Version}", name).split()
        short = name.split(":")[0]
        copy(os.path.join("/usr/share/doc", short, "copyright"), os.path.join(folder, short + ".txt"))
        rows.append("- %s: source package %s, version %s" % (short, source, ver))
    distribution = re.search(r'PRETTY_NAME="(.+)"', open("/etc/os-release", encoding="utf-8").read())[1]
    with open(os.path.join(folder, "SOURCES.txt"), "w", encoding="utf-8") as f:
        f.write("FFmpeg (libavcodec, libavformat, libavutil, libswscale, libswresample) is built by\n"
                "tools/build_ffmpeg_linux.sh in Open Animate's source, from this file of ffmpeg.org/releases, unchanged, and\n"
                "its SHA-256: %s\n\n"
                "SDL3's version is in cmake/Dependencies.cmake there.\n\n"
                "The other libraries in lib/ and Python are %s's, unchanged. Each one's licence is the file of its name here.\n"
                "Their source code is in these packages, at https://launchpad.net/ubuntu/+source/<source package>/<version>:\n\n"
                "%s\n" % (", ".join(open(os.path.join(FFMPEG, "SOURCE.txt")).read().split()), distribution, "\n".join(rows)))


def make_folder(appdir):
    if os.path.isdir(appdir):
        shutil.rmtree(appdir)
    exe = os.path.join(BUILD, "OpenAnimate")
    if not os.path.isfile(exe):
        sys.exit("Build it first: " + exe)
    if not os.path.isdir(FFMPEG):
        sys.exit("Build its FFmpeg first: sh tools/build_ffmpeg_linux.sh ffmpeg-8.0.2.tar.xz")
    app = os.path.join(appdir, "app")
    copy(exe, os.path.join(app, "OpenAnimate"))
    copy_app_files(app)
    copy(os.path.join(ROOT, "data", "icon", "open_animate.png"), os.path.join(app, "icon", "open_animate.png"))

    # Python, its compiled parts under lib-dynload.
    python = sys.base_prefix + "/lib/python3.14"
    lib = os.path.join(app, "python", "lib", "python3.14")
    shutil.copytree(python, lib, ignore=lambda d, names: [n for n in names if n == "__pycache__" or (
        d == python and n in NOT_PYTHON_LINUX) or (d.endswith("lib-dynload") and NOT_MODULES.match(n))])
    unchecked, checked = py_compile.PycInvalidationMode.UNCHECKED_HASH, py_compile.PycInvalidationMode.CHECKED_HASH
    ok = compileall.compile_dir(lib, quiet=1, workers=0, stripdir=app, invalidation_mode=unchecked)
    for part in ("modules", "startup"):
        ok = compileall.compile_dir(os.path.join(app, "scripts", part), quiet=1, stripdir=app, invalidation_mode=checked) and ok
    if not ok:
        sys.exit("Some Python files didn't compile")

    modules = [os.path.join(lib, "lib-dynload", n) for n in os.listdir(os.path.join(lib, "lib-dynload"))]
    libs = packed_libraries([exe] + modules)
    for name, path in libs.items():
        copy(os.path.realpath(path), os.path.join(app, "lib", name))
    licences([p for p in libs.values() if not p.startswith(ROOT)] + [python + "/os.py"],
             os.path.join(app, "licenses", "linux"))
    copy(os.path.join(FFMPEG, "LICENSE.txt"), os.path.join(app, "licenses", "FFmpeg.txt"))
    # Without what only a debugger reads (the build keeps it).
    for path in [os.path.join(app, "OpenAnimate")] + [os.path.join(app, "lib", n) for n in libs]:
        os.chmod(path, 0o755)
        subprocess.run(["strip", "--strip-unneeded", path], check=True)

    # What makes it an AppImage: the program to run, the menu entry and the icon.
    os.symlink("app/OpenAnimate", os.path.join(appdir, "AppRun"))
    share = os.path.join(appdir, "usr", "share")
    desktop = os.path.join(share, "applications", ICON + ".desktop")
    os.makedirs(os.path.dirname(desktop))
    with open(desktop, "w", encoding="utf-8") as f:
        f.write(DESKTOP.format(icon=ICON))
    run("desktop-file-validate", desktop)
    os.makedirs(os.path.join(share, "mime", "packages"))
    with open(os.path.join(share, "mime", "packages", ICON + ".xml"), "w", encoding="utf-8") as f:
        f.write(MIME)
    icons = os.path.join(share, "icons", "hicolor")
    copy(os.path.join(ROOT, "data", "icon", "open_animate.svg"), os.path.join(icons, "scalable", "apps", ICON + ".svg"))
    copy(os.path.join(ROOT, "data", "icon", "open_animate.png"), os.path.join(icons, "256x256", "apps", ICON + ".png"))
    os.symlink("usr/share/applications/%s.desktop" % ICON, os.path.join(appdir, ICON + ".desktop"))
    os.symlink("usr/share/icons/hicolor/256x256/apps/%s.png" % ICON, os.path.join(appdir, ICON + ".png"))
    os.symlink(ICON + ".png", os.path.join(appdir, ".DirIcon"))


CHECK = """
import sys, os, ssl, sqlite3, ctypes, decimal, lzma, bz2, json, oanim, _oanim
app = os.path.dirname(sys.executable)
assert sys.base_prefix == app + '/python', sys.base_prefix
assert all(p.startswith(app) for p in sys.path if p), sys.path
packed = set(os.listdir(app + '/lib'))
loaded = {l.split()[-1] for l in open('/proc/self/maps') if '.so' in l}
astray = [l for l in loaded if os.path.basename(l) in packed and not l.startswith(app)]
assert not astray, astray
assert oanim.ops.layer.new_text() == {'FINISHED'}
print('PACKAGED OK')
"""


def check_runs(*command):
    """The packaged app runs on its own files alone, with none of this computer's settings."""
    got = subprocess.run([*command, "--background", "--python-expr", CHECK], capture_output=True, text=True, timeout=120,
                         cwd="/", env={"HOME": "/nonexistent", "PATH": "/usr/bin:/bin"})
    if got.returncode or "PACKAGED OK" not in got.stdout:
        sys.exit("The packaged app doesn't start:\n" + got.stdout + got.stderr)


def check_folder(appdir):
    """No file names a folder of the computer this was made on."""
    here = re.compile(re.escape(os.path.expanduser("~")).encode() + b"|" + re.escape(ROOT).encode())
    bad = []
    for base, _, names in os.walk(appdir):
        for n in names:
            path = os.path.join(base, n)
            if not os.path.islink(path) and here.search(open(path, "rb").read()):
                bad.append(os.path.relpath(path, appdir))
    if bad:
        sys.exit("These name a folder of this computer: " + ", ".join(bad))
    check_runs(os.path.join(appdir, "AppRun"))


def make_appimage(appdir, path):
    runtime = os.path.join(OUT, "runtime-x86_64")
    if not os.path.isfile(runtime):
        sys.exit("Needs AppImage's runtime: runtime-x86_64 from github.com/AppImage/type2-runtime/releases, in " + OUT)
    packed = path + ".squashfs"
    run("mksquashfs", appdir, packed, "-root-owned", "-noappend", "-comp", "zstd", "-Xcompression-level", "19", "-no-progress")
    with open(path, "wb") as out:
        for part in (runtime, packed):
            with open(part, "rb") as f:
                shutil.copyfileobj(f, out)
    os.remove(packed)
    os.chmod(path, 0o755)


def main():
    ver = version()
    appdir = os.path.join(OUT, "open-animate-%s.AppDir" % ver)
    print("Gathering", appdir)
    os.makedirs(OUT, exist_ok=True)
    make_folder(appdir)
    check_folder(appdir)
    size = sum(os.lstat(os.path.join(b, n)).st_size for b, _, ns in os.walk(appdir) for n in ns)
    print("  %.0f MB" % (size / 1e6))
    if "--folder" in sys.argv:
        return
    path = os.path.join(OUT, "open-animate-%s-linux-x86_64.AppImage" % ver)
    print("Packing")
    make_appimage(appdir, path)
    check_runs(path, "--appimage-extract-and-run")
    print("  %s  %.1f MB" % (os.path.basename(path), os.path.getsize(path) / 1e6))


if __name__ == "__main__":
    main()
