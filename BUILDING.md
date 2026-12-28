# Building Open Animate

Open Animate builds on Windows 10 or 11 and on Linux, x64, and on a Mac with Apple silicon.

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

## What you need on a Mac

- **macOS 15** or later on **Apple silicon**, with **Xcode's command line tools** (`xcode-select --install`).
- [Homebrew](https://brew.sh), and from it:

```
brew install cmake ninja ffmpeg harfbuzz fribidi fontconfig freetype python@3.14
```

macOS's own OpenGL (4.1) is enough. The Mac version is new: it is built and its tests run on GitHub's Macs
(`.github/workflows/mac.yml`).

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

On a Mac:

```
cmake --preset mac
cmake --build --preset mac
```

Working on the interface, configure with `-DOANIM_DEV_WARNINGS=ON`: mistakes such as two widgets with one id then
show in a red note over the window.

The app is `build\bin\RelWithDebInfo\OpenAnimate.exe`, or `build/bin/OpenAnimate` on Linux. The Python API, startup scripts and icons are read from the
source tree's `scripts\` while you develop. Fonts and the bundled brushes are copied next to the executable.

## Tests

```
ctest --preset release      # Windows
ctest --preset linux -j 8   # Linux
ctest --preset mac -j 4     # Mac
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

## What the Mac leaves out

What Linux leaves out, and in place of an installer its download is an app in a disk image (.dmg). Its OpenGL has no compute shaders
and no fragment shader interlock: gradients and glazes are drawn the other ways the app has. Cmd works as Ctrl does, but
for the few shortcuts macOS uses itself (`src/wm/mac_keys.hh`).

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

## The Microsoft Store's package

```
python tools/package_store.py         # the package (MSIX), in build/package
python tools/package_store.py --try   # and runs it as an installed one, which needs Developer Mode
```

The same app as the installer's, made with the Windows SDK. The Store signs it, so by itself it can't be installed. Its
version starts one higher (0.1.0 is 1.1.0.0), as the Store takes none that starts with 0. That copy keeps its settings in
its package's folder, `%LOCALAPPDATA%\Packages\OpenAnimate.OpenAnimate_...\LocalState\OpenAnimate`, and at its first start
takes over those of one installed from elsewhere.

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

## The Mac app

```
"$(brew --prefix python@3.14)/bin/python3.14" tools/package_mac.py   # Open Animate.app in a .dmg, in build/package
```

It gathers the libraries from Homebrew and Python into the app, checks that nothing in it looks outside it, and signs it
ad hoc. No developer vouches for it, so macOS stops the first start: System Settings > Privacy & Security > Open Anyway.
`tools/window_check.py` opens its window and saves a picture of it.

## Releases

The downloads of a release are built on GitHub's own computers by `.github/workflows/release.yml`, from the source of
one commit and with nothing kept from earlier builds. The version in `CMakeLists.txt` decides:

1. Give it the next number, with `OANIM_VERSION_LABEL` "Beta 1" for a test build and empty for the release, and describe
   that version in `CHANGELOG.md` (`tools/release_notes.py` shows how it comes out).
2. Push to `main`. A version not released yet is built: a test build is published as a prerelease, and a release is left as
   a draft, to try and publish by hand.

The middle number goes up with new features and the last one with fixes alone: 0.2.0, then 0.2.1. A test build has the
number of the release it leads to: 0.2.0 Beta 1.

A version is never built twice: once published, its downloads stay as they are, and what is fixed gets the next number. So
that each download's record leads to its source, `main` is only added to.

## Checking a download

GitHub signs a record of which commit and which run each download came from. To check one, with
[GitHub's command line tool](https://cli.github.com):

```
gh attestation verify OpenAnimate-Setup.exe --repo open-animate/open-animate
```

It says which commit the file was built from, or fails if that run didn't make it.

## Your own scripts

The app also runs Python from `%LOCALAPPDATA%\OpenAnimate\0.1\scripts`, or
`~/.local/share/OpenAnimate/0.1/scripts` on Linux, `~/Library/Application Support/OpenAnimate/0.1/scripts` on a Mac (each version has a folder of its own):
- modules in `modules\` can be imported;
- scripts in `startup\` run at launch, after the app's own.

Background runs (tests) skip them.
