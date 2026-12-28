# Third-party notices

Open Animate is licensed under the GNU General Public License, version 3 or (at your option) any later version
(`LICENSE`). Some files are under other licences, and it uses the libraries below. Each library keeps its own licence;
the texts come with its source, which CMake downloads into `build/_deps`.

## Files in this repository under other licences

| Files | Licence | Notes |
|---|---|---|
| `src/data/ink_stroke.cc`, `src/data/ink_stroke.hh` | MPL-2.0 | These follow the stroke engine of [Ruwa](https://github.com/LuskusDeus/Ruwa) 0.3.5, its stroke stabilizer and stroke host, written again for Open Animate. They stay under the Mozilla Public License 2.0, as each file's header says. |
| Icons in `scripts/icons` whose comment names a Blender icon (for example `select_mode_*.svg`, `shading_*.svg`, `eye_*.svg`, `lock_*.svg`, `mouse_*.svg`, `key_*.svg`, `view_*.svg`) | CC BY-SA 4.0 | Blender's icons, by the Blender Authors ([blender.org](https://www.blender.org)), redrawn on a 16 grid. Changed copies stay under [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). |
| `data/fonts/Inter-*.ttf` | SIL Open Font License 1.1 | Inter, by The Inter Project Authors ([rsms/inter](https://github.com/rsms/inter)). The licence is in `data/fonts/Inter-LICENSE.txt`. |
| The brush tips and papers listed in `data/brushes/CREDITS.md` (the Dry Media, Painterly and Texture brushes) | CC0 1.0 (public domain) | By David Revoy ([davidrevoy.com](https://www.davidrevoy.com)), from his January 2025 brush bundle and Texture pack 1. CC0 asks for no credit; it is given with thanks. |

Open Animate's interface and editing habits follow Blender's, and some of its code follows Blender's source, which is
GPL-2.0-or-later and so can be used in a GPL-3.0-or-later program.

## Formulas from other open-source projects

Some of the brush engine's formulas follow these projects' published source, written again in Open Animate's own code:

| Project | Licence | What follows it |
|---|---|---|
| [GIMP](https://www.gimp.org) | GPL-3.0-or-later | The grain's Brightness and Contrast curve (`brush_grain_taken` in `src/gpu/brush_dynamics.hh`, and its twin in the brush shader in `src/gpu/gpu_device_gl.cc`), and the Gaussian blur's radius rule in `src/gpu/raster_traced.cc`. |
| [Krita](https://krita.org) | LGPL-2.1-or-later | The blend modes the W3C Compositing and Blending spec doesn't define (Linear Burn, Subtract, Add, Vivid Light, Linear Light, Pin Light, Hard Mix, Divide, Darker Color and Lighter Color), in `src/gpu/brush_dynamics.hh` and `src/gpu/raster_traced.cc`. |
| [libmypaint](https://github.com/mypaint/libmypaint) | ISC | The opacity linearisation, the smudge's pickup and carry, and the hue, saturation and value changes, in `src/gpu/raster_traced.cc`. |
| Robert Penner's easing equations | BSD-3-Clause | The Back, Bounce and Elastic ease-out forms in `src/anim/channel.cc`. |

## Libraries

| Library | Version | Licence |
|---|---|---|
| [SDL](https://github.com/libsdl-org/SDL) | 3.4.16 | zlib |
| [Dear ImGui](https://github.com/ocornut/imgui) | 1.92.9 (docking) | MIT |
| [FreeType](https://freetype.org) | 2.13.3 | FreeType License (FTL). Portions of this software are copyright © 2024 The FreeType Project (www.freetype.org). All rights reserved. |
| [pybind11](https://github.com/pybind/pybind11) | 3.0.4 | BSD-3-Clause |
| [earcut.hpp](https://github.com/mapbox/earcut.hpp) | 3.2.3 | ISC |
| [miniz](https://github.com/richgel999/miniz) | 3.1.1 | MIT |
| [JSON for Modern C++](https://github.com/nlohmann/json) | 3.12.0 | MIT |
| [Clipper2](https://github.com/AngusJohnson/Clipper2) | 1.5.4 | BSL-1.0 |
| [QR Code generator](https://github.com/nayuki/QR-Code-generator) | 1.8.0 | MIT |
| [NanoSVG](https://github.com/memononen/nanosvg) | 239e102 | zlib |
| [Python](https://www.python.org) (embedded) | 3.14 | PSF License |

On Linux the app also uses the system's own FFmpeg (video and sound), HarfBuzz, FriBidi, Fontconfig and FreeType (text).
They aren't part of these files. The AppImage carries an FFmpeg of its own with x264 (GPL) and dav1d, and Ubuntu's Python
with the libraries it needs: their licences and where their source is are in its `app/licenses/linux`. The small program
that opens it is AppImage's [type2-runtime](https://github.com/AppImage/type2-runtime) (MIT, with libfuse, LGPL).

## Format notes

The .fla and XFL importers (`scripts/modules/oanim/io_fla.py`, `io_xfl.py`) read the formats as these public projects
describe them:
- [fla-decoder](https://github.com/eddiemoore/fla-decoder) (MIT);
- [fla-viewer](https://github.com/lifeart/fla-viewer) (ISC);
- [flacomdoc](https://github.com/jindrapetrik/flacomdoc) (LGPL).

No code was taken from any of them.

## Published methods

Several parts of the brush engine and the deformers were written from published papers and manuals. Each source is
cited in a comment where it is used.
