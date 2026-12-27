# Contributing to Open Animate

Thank you for helping. These are the project's habits; following them keeps changes easy to review.

## Code

- **Operators and data:**
  - every user action is an operator (`category.name` idname, `poll`, `exec`, `OPTYPE_REGISTER`/`OPTYPE_UNDO` flags);
  - keymaps are data;
  - properties are described once through RNA (`src/rna`), which drives the UI, Python and animation paths.
- **File style:**
  - `.hh`/`.cc`, `snake_case` functions, `CamelCase` types, two-space indent;
  - `/* */` comments that explain why;
  - code that compiles clean at `/W4`.
- **Saved data** (`src/data`) holds plain copyable values. Undo works by copying them.
- **Threading.** Anything evaluation touches must be safe on several threads at once, because renders and motion
  paths work frames out side by side. Shared caches are locked or `thread_local`.
- **The UI.** Use Dear ImGui wherever it can do the job, and write custom widgets only where its own look or
  behaviour isn't what the panel needs. Panel spacing follows the rules in `src/editors/ui.hh`, not numbers picked per widget.
- **Icons** are SVGs on a 16 grid in `scripts/icons` (white draws, black cuts out).

## Layout

| Folder | What it holds |
|---|---|
| `src/core` | logging, reports, profiling, the thread pool |
| `src/rna` | property reflection |
| `src/data` | saved data (`Document`) |
| `src/anim` | animation, deforms, rigs |
| `src/ops` | operators and the undo stack |
| `src/wm` | the app, main loop, context, keymaps, pen input |
| `src/editors` | the editors drawn in dockable areas |
| `src/gpu` | the renderer and brush engine |
| `src/io` | the `.oanim` format, import and export |
| `src/python` | the interpreter and the low-level `_oanim` module |
| `scripts/modules/oanim` | the public Python API |
| `scripts/startup` | keymaps and Python operators run at launch |

## Tests

- **Every change comes with a test** in `tests/`, added to `CMakeLists.txt` with `add_test`.
- **Test the same path the user takes:** through operators and `oanim.wm.event_simulate()`.
- **Proving the test:** a test should fail with the fix undone.
  - Check it by hand: undo the fix, build, see the test fail, then put the fix back.
- **Before you send a change,** run the tests near it: `ctest --preset release -R <pattern>`.
- **Before a release,** the whole suite runs, and `tests/test_release_names.py` checks that no shipped file names
  another program.

## Sources

- **Borrowed code:** code or data from another project must have a compatible licence (GPL-3.0-or-later, or
  permissive). Credit it in a comment and in `THIRD_PARTY_NOTICES.md`.
- **Algorithms from papers and manuals:** cite the source in a comment where it is used.
- **Never write code from another program's disassembly or decompiled internals.** Matching how a public program
  behaves is fine: watch what it does, measure it and write your own.

## Licence

By contributing, you agree that your contribution is licensed under GPL-3.0-or-later, the same as the rest of Open
Animate. Changes to the MPL-2.0 files (`src/data/ink_stroke.*`) are under the MPL-2.0.
