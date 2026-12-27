title: Run without the window
card: Change or check many files from the command line.
---
Open Animate can run a script with no window. Use it to change, check or export many files in one go.

## Run a script

```text Command Prompt
cd "%LOCALAPPDATA%\Programs\Open Animate\Open Animate 0.1"
OpenAnimate.exe --background --python C:\scripts\export_frames.py
```

That is where the installer puts it. If yours is somewhere else, go to that folder instead.

| Option | What it does |
| `--background` | Run without a window, and close when the script ends. `-b` for short. |
| `--python FILE` | Run a Python script. Give it again to run more than one. `-P` for short. |
| `--python-expr CODE` | Run a line of Python. |
| `walk.oanim` | Open this file first. |

## Export every file in a folder

```python export_frames.py
import pathlib
import oanim

folder = pathlib.Path("C:/animation")
for file in folder.glob("*.oanim"):
    oanim.ops.wm.open_mainfile(filepath=str(file))
    oanim.data.document.frame_current = 1
    oanim.ops.export.svg(filepath=str(file.with_suffix(".svg")))
    print("Exported", file.name)
```

## Change a setting everywhere

```python set_frame_rate.py
import pathlib
import oanim

for file in pathlib.Path("C:/animation").glob("*.oanim"):
    oanim.ops.wm.open_mainfile(filepath=str(file))
    oanim.data.document.fps = 24
    oanim.ops.wm.save_mainfile()
```

> **Try it on copies first.** Saving replaces the files, and there is no undo once they are saved.

## Stop on a mistake

If a script raises an error, Open Animate exits with code 1, so another program can tell. An operator that can't do its work returns `{'CANCELLED'}` and the script goes on, so check for it where it matters:

```python check.py
import oanim

path = "C:/animation/walk.oanim"
if oanim.ops.wm.open_mainfile(filepath=path) != {'FINISHED'}:
    raise SystemExit(f"Couldn't open {path}")
```

Rendering to video or pictures needs the window, as it draws with your graphics card. SVG and PDF don't.
