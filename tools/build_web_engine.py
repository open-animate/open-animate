"""Builds the iPad page's drawing engine: the app's own C++ (core, data, anim, io, assets and the CPU side of gpu)
compiled to WebAssembly with Emscripten, so a line drawn on the iPad is made by the same code as the PC's
(src/web/engine_web.cc says what the page can ask it).

    python tools/build_web_engine.py            # build what changed
    python tools/build_web_engine.py --clean    # build everything again

Emscripten is found from EMSDK, else ~/emsdk. Objects go to build/web (each rebuilt when its source or a header it
includes changed), the engine to scripts/ipad/oa_engine.js and oa_engine.wasm, which the iPad server serves with the
page. The normal build runs this when Emscripten is there (CMakeLists.txt's web_engine target).
"""

import argparse
import concurrent.futures
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
OUT = ROOT / "build" / "web"
PAGE = ROOT / "scripts" / "ipad"

# Folders the engine is made from, and files in them that need what the page hasn't (a window, OpenGL, Windows).
# The renderer (scene_renderer.cc, on gpu_device_gl.cc and gl.cc) runs on the page's WebGL2; media is the PC's
# (web/media_web.cc stands in for media/media.cc).
FOLDERS = ["core", "rna", "data", "anim", "io", "assets", "gpu", "web"]
LEFT_OUT = {
    "core/crash.cc",
    "core/crash_linux.cc",
    "gpu/overlay_renderer.cc",
}
DEPS = ROOT / "build" / "_deps"


def dep_src(name):
    """A dependency's fetched sources: build/_deps/<name>-src, or where the configure was pointed for them
    (FETCHCONTENT_SOURCE_DIR_<NAME> in the cache: the mutation checks' lane folders use the main build's)."""
    here = DEPS / (name + "-src")
    if here.is_dir():
        return here
    cache = ROOT / "build" / "CMakeCache.txt"
    key = "FETCHCONTENT_SOURCE_DIR_" + name.upper()
    if cache.exists():
        for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
            k, _, v = line.partition("=")
            if k.split(":")[0] == key and v:
                return Path(v)
    return here


INCLUDES = [
    SRC,
    dep_src("json") / "include",
    dep_src("clipper2") / "CPP" / "Clipper2Lib" / "include",
    dep_src("earcut") / "include",
    dep_src("nanosvg") / "src",
    dep_src("miniz"),
    DEPS / "miniz-build",
]
# The engine ships with the app: its assertions name files from the source tree on, not this computer's folders.
TRIM = [f"-ffile-prefix-map={root}=." for root in (str(ROOT), ROOT.as_posix())]
# Clipper2's headers use std::back_inserter without <iterator>, and scene_renderer.hh std::atomic without <atomic>:
# MSVC's headers bring them in, libc++'s don't.
CFLAGS = ["-std=c++20", "-O2", "-include", "iterator", "-include", "atomic"] + TRIM + [f"-I{p}" for p in INCLUDES]
LDFLAGS = [
    "-O2",
    "-sMODULARIZE=1",
    "-sEXPORT_NAME=OAEngine",
    "-sENVIRONMENT=web,node",
    "-sALLOW_MEMORY_GROWTH=1",
    "-sSTACK_SIZE=1048576",
    "-sEXPORTED_FUNCTIONS=_oa_call,_oa_blob,_malloc,_free",
    # (Messages go in through the heap, oa_call's text malloc'd: one of megabytes, a grain or a scene, overflows the
    # stack a string argument is put on.)
    "-sEXPORTED_RUNTIME_METHODS=cwrap,UTF8ToString,stringToUTF8,lengthBytesUTF8,HEAPU8",
    # WebGL2 for the renderer, its functions found by name as the PC's are (gpu/gl.cc).
    "-sMIN_WEBGL_VERSION=2",
    "-sMAX_WEBGL_VERSION=2",
    "-sGL_ENABLE_GET_PROC_ADDRESS=1",
    "-Wl,--error-limit=0",
]


def emsdk():
    for root in [os.environ.get("EMSDK"), str(Path.home() / "emsdk")]:
        if not root:
            continue
        em = Path(root) / "upstream" / "emscripten"
        if (em / "emcc.py").exists():
            return Path(root), em
    return None, None


def sources():
    # miniz's C (zip, deflate, PNG writing) and Clipper2's, as the normal build links them.
    found = sorted(dep_src("miniz").glob("miniz*.c"))
    found += sorted((dep_src("clipper2") / "CPP" / "Clipper2Lib" / "src").glob("*.cpp"))
    for folder in FOLDERS:
        for f in sorted((SRC / folder).glob("*.cc")):
            rel = f.relative_to(SRC).as_posix()
            if rel not in LEFT_OUT:
                found.append(f)
    return found


def stale(src, obj, dep):
    if not obj.exists() or not dep.exists():
        return True
    built = obj.stat().st_mtime
    if src.stat().st_mtime > built:
        return True
    # The .d file: "obj: src header header ...", lines joined by backslashes.
    text = dep.read_text(encoding="utf-8", errors="replace").replace("\\\n", " ")
    # (": " ends the target: a Windows path's drive letter has none after its colon.)
    parts = text.split(": ", 1)[1].split() if ": " in text else []
    for p in parts:
        p = p.replace("\\ ", " ")
        try:
            if Path(p).stat().st_mtime > built:
                return True
        except OSError:
            return True
    return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--clean", action="store_true")
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 4) // 2))
    args = ap.parse_args()
    root, em = emsdk()
    if not em:
        print("build_web_engine: no Emscripten (set EMSDK, or install it at ~/emsdk); the iPad page keeps the PC's lines")
        return 0
    env = dict(os.environ, EM_CONFIG=str(root / ".emscripten"), EMSDK=str(root))
    python = sys.executable
    emcc = [python, str(em / "em++.py")]
    emar = [python, str(em / "emar.py")]
    obj_dir = OUT / "obj"
    if args.clean and OUT.exists():
        shutil.rmtree(OUT)
    obj_dir.mkdir(parents=True, exist_ok=True)

    todo = []
    objs = []
    for src in sources():
        name = (src.relative_to(SRC).as_posix() if SRC in src.parents else "deps/" + src.name).replace("/", "_")
        obj, dep = obj_dir / (name + ".o"), obj_dir / (name + ".d")
        objs.append(obj)
        if stale(src, obj, dep):
            todo.append((src, obj, dep))

    def compile_one(item):
        src, obj, dep = item
        # C as C (em++ would take it for C++), with the include paths only.
        flags = (["-x", "c", "-O2"] + TRIM + [f"-I{p}" for p in INCLUDES]) if src.suffix == ".c" else CFLAGS
        r = subprocess.run(emcc + flags + ["-MMD", "-MF", str(dep), "-c", str(src), "-o", str(obj)],
                           env=env, capture_output=True, text=True)
        return src, r

    failed = []
    if todo:
        print(f"build_web_engine: compiling {len(todo)} of {len(objs)} files")
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            for src, r in pool.map(compile_one, todo):
                if r.returncode != 0:
                    failed.append(src)
                    print(f"--- {src.relative_to(ROOT)}\n{r.stdout}{r.stderr}")
    if failed:
        print(f"build_web_engine: {len(failed)} files failed")
        return 1

    lib = OUT / "libengine.a"
    entry = obj_dir / "web_engine_web.cc.o"
    if todo or not lib.exists():
        if lib.exists():
            lib.unlink()
        r = subprocess.run(emar + ["rcs", str(lib)] + [str(o) for o in objs if o != entry], env=env)
        if r.returncode != 0:
            return 1
    js = PAGE / "oa_engine.js"
    if todo or not js.exists() or not (PAGE / "oa_engine.wasm").exists():
        # The library last, so only the objects the entry reaches are linked.
        r = subprocess.run(emcc + LDFLAGS + [str(entry), str(lib), "-o", str(js)], env=env, capture_output=True,
                           text=True)
        if r.returncode != 0:
            print(r.stdout + r.stderr)
            return 1
        print(f"build_web_engine: {js.relative_to(ROOT)} ({(PAGE / 'oa_engine.wasm').stat().st_size // 1024} KB wasm)")
    else:
        print("build_web_engine: up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main())
