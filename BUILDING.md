# Building Open Animate

Open Animate builds on Windows 10 or 11 and on Linux, x64.

## What you need on Windows

- **Visual Studio 2026 Build Tools** (or Visual Studio 2026) with the *Desktop development with C++* workload. It
  brings MSVC and CMake 3.28 or later. CMake is in the Build Tools folder if it isn't on your PATH:
  `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin`.
- **Python 3.14** (x64) installed at `C:\Python314`, which the app embeds. If yours is somewhere else, configure with
  `-DOANIM_PYTHON_ROOT=<folder>`.
- **Git**. CMake downloads the libraries (SDL3, Dear ImGui, pybind11 and the others in `THIRD_PARTY_NOTICES.md`) the
  first time you configure.
- An **OpenGL 4.5** graphics driver.

## What you need on Linux

- **GCC 15** or later, **CMake 3.28** or later, **Ninja** and **Git**.
- **Python 3.14** with its development files, which the app embeds.
- The system's FFmpeg, HarfBuzz, FriBidi, Fontconfig and FreeType, and what SDL3 needs to open windows and play sound.
- An **OpenGL 4.5** graphics driver.

It is built and tested on Ubuntu 26.04, where this installs all of it:

```
sudo apt install build-essential cmake ninja-build git pkg-config python3.14-dev \
  libavcodec-dev libavformat-dev libavutil-dev libswscale-dev libswresample-dev \
  libharfbuzz-dev libfribidi-dev libfontconfig-dev libfreetype-dev \
  libgl-dev libegl-dev libgles-dev libdrm-dev libgbm-dev \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev \
  libwayland-dev libxkbcommon-dev libdecor-0-dev libdbus-1-dev libibus-1.0-dev libudev-dev \
  libasound2-dev libpulse-dev
```

Other distributions name them a little differently.

## Build

On Windows:

```
cmake --preset windows
cmake --build --preset release
```

On Linux:

```
cmake --preset linux
cmake --build --preset linux
```

Working on the interface, configure with `-DOANIM_DEV_WARNINGS=ON`: mistakes such as two widgets with one id then
show in a red note over the window.

The app is `build\bin\RelWithDebInfo\OpenAnimate.exe`, or `build/bin/OpenAnimate` on Linux. The Python API, startup scripts and icons are read from the
source tree's `scripts\` while you develop. Fonts and the bundled brushes are copied next to the executable.

## Tests

```
ctest --preset release      # Windows
ctest --preset linux -j 8   # Linux
```

Each test is a Python script in `tests\` that the app runs headless:

```
build\bin\RelWithDebInfo\OpenAnimate.exe --background --python tests\test_animation.py
```

The app exits with 1 if the script raises. A few tests need a window (a GPU context). They say so at the top and
skip what they can't check in a background run.

On a Linux computer with no screen (over SSH, or a build server), `quit_renderers` needs one made for it:
`xvfb-run -a -s "-screen 0 1600x900x24" ctest --preset linux -j 8`.

## What Linux leaves out

- Picking a colour from outside the app's windows with an eyedropper.
- Tablet API (Windows Ink or WinTab): pens come through the desktop.
- Following the system's contrast theme.
- An installer: its download is an AppImage, one file that runs by itself.

## The iPad page's engine (optional)

Window > Draw on iPad serves a page that draws with the app's own engine, built to WebAssembly with
[Emscripten](https://emscripten.org) (single-threaded). With the Emscripten SDK in `~/emsdk`:

```
python tools/build_web_engine.py
```

This writes `scripts/ipad/oa_engine.js` and `oa_engine.wasm`, which git doesn't track. `tests/test_web_engine.py`
checks them with Node.

## The installer (Windows)

With [Inno Setup](https://jrsoftware.org/isinfo.php) 6.7 or later, Edge and Pillow:

```
python tools/package_windows.py            # the zip and the setup file, in build/package
python tools/package_windows.py --folder   # only the folder they are made from
```

It gathers the app with its own Python, checks that it starts and that no file names a folder of your computer.
Versions install side by side (0.1 and 0.2); 0.1.1 takes 0.1.0's place.

## The AppImage (Linux)

Its FFmpeg is built first, a small one with only what the app uses (the system's brings some hundred libraries). With
`nasm`, `libx264-dev`, `libdav1d-dev`, `zlib1g-dev`, `squashfs-tools` and `desktop-file-utils` installed, and
`ffmpeg-8.0.2.tar.xz` from [ffmpeg.org/releases](https://ffmpeg.org/releases/):

```
sh tools/build_ffmpeg_linux.sh ffmpeg-8.0.2.tar.xz   # once, into build/ffmpeg
python3 tools/package_linux.py                       # the AppImage, in build/package
```

The second needs `runtime-x86_64` from [AppImage's releases](https://github.com/AppImage/type2-runtime/releases) in
`build/package`, and the iPad page's engine (above). It checks that the app starts on its own files alone and that no
file names a folder of your computer, and lists where each library's source is.

It runs on systems with a C library as new as the one it was made on (Ubuntu 26.04: glibc 2.43). For older ones, make it
on an older system.

## Your own scripts

The app also runs Python from `%LOCALAPPDATA%\OpenAnimate\0.1\scripts`, or
`~/.local/share/OpenAnimate/0.1/scripts` on Linux (each version has a folder of its own):
- modules in `modules\` can be imported;
- scripts in `startup\` run at launch, after the app's own.

Background runs (tests) skip them.
