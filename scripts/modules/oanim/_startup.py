"""Loads scripts/startup at launch: the Python that builds the interface and the keymaps."""

import importlib.util
import os
import pathlib
import sys
import traceback

import _oanim


def _legacy_alias():
    """Scripts written before Open Animate was renamed from SkyAnimate (`import sky`, scripts saved in
    older projects) keep working: `sky` is another name for `oanim`."""
    import oanim
    sys.modules.setdefault("sky", oanim)
    for name, module in list(sys.modules.items()):
        if name.startswith("oanim."):
            sys.modules.setdefault("sky." + name[len("oanim."):], module)


def _register_readers():
    """Imports each of oanim's file readers (oanim/io_*.py) that registers itself (has register()), such as the
    brush importers File > Import > Brushes... offers."""
    ok = True
    for path in sorted(pathlib.Path(__file__).parent.glob("io_*.py")):
        # Only those that register: the others load when first used.
        if "\ndef register(" not in path.read_text(encoding="utf-8"):
            continue
        name = "oanim." + path.stem
        try:
            module = importlib.import_module(name)
            if hasattr(module, "register"):
                module.register()
        except Exception:
            ok = False
            _oanim.report("ERROR", f"Error loading {name}:\n{traceback.format_exc()}")
    return ok


def user_scripts_dir():
    """The user's own scripts folder (its modules and startup folders), one for each version of Open Animate:
    %LOCALAPPDATA%\\OpenAnimate\\<version>\\scripts."""
    return pathlib.Path(_oanim.settings_dir()) / "scripts"


def load_user_scripts():
    """Puts the user's scripts folder's modules on the path and runs its startup scripts, as load_startup_scripts
    does the app's. Nothing happens when the folder isn't there."""
    folder = user_scripts_dir()
    if folder is None or not folder.is_dir():
        return True
    modules = folder / "modules"
    if modules.is_dir() and str(modules) not in sys.path:
        sys.path.append(str(modules))
    startup = folder / "startup"
    return _run_startup_folder(startup) if startup.is_dir() else True


def load_startup_scripts(directory):
    """Import every .py file in directory in name order and call its register().

    Returns False if any script failed; the others still load.
    """
    _legacy_alias()
    ok = _register_readers()
    return _run_startup_folder(directory) and ok


def _run_startup_folder(directory):
    """Imports every .py file in directory in name order and calls its register(); False if any failed."""
    ok = True
    for path in sorted(pathlib.Path(directory).glob("*.py")):
        try:
            spec = importlib.util.spec_from_file_location(path.stem, path)
            module = importlib.util.module_from_spec(spec)
            sys.modules[path.stem] = module
            spec.loader.exec_module(module)
            if hasattr(module, "register"):
                module.register()
        except Exception:
            ok = False
            _oanim.report("ERROR", f"Error loading startup script {path.name}:\n{traceback.format_exc()}")
    return ok
