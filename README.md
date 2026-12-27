# Open Animate

Open Animate is a 2D animation app for Windows and Linux: vector and raster drawing, bone rigs, actions and action bones,
deform modifiers and a painterly brush engine. Every action is an operator, keymaps are data, editors dock into
areas, and a Python API (`oanim`) reaches all of it.

## What it does

- **Drawing.** Vector layers of curves with fills and lines, and raster layers painted in tiles. The Stroke Pen draws
  with brushes made of stamps, grain, brush layers, wet paint and a watercolour edge, and brush settings can be
  animated along a line. There are also a fill bucket, erasers, a knife, a raster selection with its own transform and
  warp, and a shape tree of boolean sub shapes.
- **Animation.** Keys on every channel with holds and intervals, frame 0 as the setup pose, motion paths with path
  brushes and timing curves, switch layers, and media layers holding images, sequences, video and sound.
- **Rigging.** Bone layers with weights and Parent to Bone, bendy bones, bone constraints (IK, Follow Point and
  more), dynamics, 2-axis controllers, actions and action bone actions, fix actions and drivers.
- **Deformers.** Curve, Cage and Mesh Deform, and Follow Deform, on layers or whole groups.
- **Rendering.** An OpenGL 4.5 renderer that puts its geometry on the GPU, with masks and blend modes. Solid and
  Rendered shading, Camera View, rendered frames and SVG export.
- **Drawing on an iPad.** A page served on the local network draws with the same engine, built to WebAssembly.

## Building

See [BUILDING.md](BUILDING.md). In short, with Visual Studio 2026 Build Tools and Python 3.14:

```
cmake --preset windows
cmake --build --preset release
build\bin\RelWithDebInfo\OpenAnimate.exe
```

On Linux, with GCC 15, Python 3.14 and the packages listed there:

```
cmake --preset linux
cmake --build --preset linux
build/bin/OpenAnimate
```

## Tests

Tests are Python scripts in `tests/`, each run headless by the app. To run them all:

```
ctest --preset release      # Windows
ctest --preset linux -j 8   # Linux
```

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## Licence

Open Animate is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
version. See [LICENSE](LICENSE).

A few files are under other licences, and the libraries it uses keep their own. See
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
