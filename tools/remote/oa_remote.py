"""Talking to a running Open Animate over its remote control.

A session file (JSON: {"port", "token", "pid"}) names which one: start_private.py writes one for the private
copy; for the user's own app use their %LOCALAPPDATA%/OpenAnimate/remote/<pid>.json (on Linux
~/.local/share/OpenAnimate/remote/<pid>.json; read only, until they
approve applying edits).
"""

import json
import os
import socket
import sys
import time


def data_dir():
    """Where the app keeps its settings: %LOCALAPPDATA%, ~/.local/share on Linux, or a Mac's Application Support."""
    if os.name == "nt":
        return os.environ["LOCALAPPDATA"]
    return os.environ.get("XDG_DATA_HOME") or os.path.expanduser(
        "~/Library/Application Support" if sys.platform == "darwin" else "~/.local/share")


def built_exe(root):
    """The app as a build of the source tree `root` leaves it."""
    return os.path.join(root, "build", "bin", *(["RelWithDebInfo", "OpenAnimate.exe"] if os.name == "nt" else ["OpenAnimate"]))


def load(session):
    with open(session, encoding="utf-8") as f:
        return json.load(f)


def call(session, method, **params):
    info = load(session) if isinstance(session, str) else session
    message = {"id": 1, "token": info["token"], "method": method, "params": params}
    with socket.create_connection(("127.0.0.1", info["port"]), timeout=300) as s:
        s.sendall((json.dumps(message) + "\n").encode())
        data = b""
        while not data.endswith(b"\n"):
            chunk = s.recv(1 << 20)
            if not chunk:
                break
            data += chunk
    return json.loads(data)


def run(session, code):
    """Runs Python in the app; returns what it printed. Raises with the app's error."""
    r = call(session, "run_python", code=code)
    if r.get("error"):
        raise RuntimeError(r["error"])
    result = r.get("result", {})
    if result.get("error"):
        raise RuntimeError(result["error"])
    return result.get("output", "")


def run_json(session, code):
    """Runs Python that prints one JSON value last (print(json.dumps(...))); returns it."""
    out = run(session, code).strip().splitlines()
    return json.loads(out[-1]) if out else None


def wait_file(path, timeout=30.0):
    """A render to a file is done by the app on its next frame: wait for the file."""
    end = time.time() + timeout
    while time.time() < end:
        if os.path.exists(path) and os.path.getsize(path) > 0:
            time.sleep(0.15)
            return True
        time.sleep(0.1)
    return False


def move_to_left_monitor(pid, timeout=15.0):
    """Puts a private copy's window on the user's left monitor, filling it (their own app stays on
    the main one), behind all their other windows and without taking the focus from what they are doing. A copy
    started with OANIM_PRIVATE_WINDOW (as private_env gives) opens there itself, at the back; this sends it to the
    back again all the same (builds from before that opened in front). The left monitor is the one whose left edge
    is furthest left; with one monitor the window is only sent to the back. Returns whether the window is there."""
    if os.name != "nt":
        return False  # an app can't order or place its windows on every Linux desktop
    import ctypes
    from ctypes import wintypes
    user32 = ctypes.windll.user32
    monitors = []
    MonitorProc = ctypes.WINFUNCTYPE(ctypes.c_int, wintypes.HMONITOR, wintypes.HDC, ctypes.POINTER(wintypes.RECT),
                                     wintypes.LPARAM)

    class MONITORINFO(ctypes.Structure):
        _fields_ = [("cbSize", wintypes.DWORD), ("rcMonitor", wintypes.RECT), ("rcWork", wintypes.RECT),
                    ("dwFlags", wintypes.DWORD)]

    def on_monitor(handle, _dc, _rect, _data):
        info = MONITORINFO()
        info.cbSize = ctypes.sizeof(MONITORINFO)
        user32.GetMonitorInfoW(handle, ctypes.byref(info))
        monitors.append(info.rcWork)
        return 1

    user32.EnumDisplayMonitors(None, None, MonitorProc(on_monitor), 0)
    work = min(monitors, key=lambda r: r.left) if len(monitors) > 1 else None
    found = []
    WindowProc = ctypes.WINFUNCTYPE(ctypes.c_int, wintypes.HWND, wintypes.LPARAM)

    def on_window(hwnd, _data):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd) and user32.GetWindow(hwnd, 4) == 0:  # GW_OWNER
            found.append(hwnd)
        return 1

    end = time.time() + timeout
    while not found and time.time() < end:
        user32.EnumWindows(WindowProc(on_window), 0)
        if not found:
            time.sleep(0.2)
    if not found:
        return False
    hwnd = found[0]
    user32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                    ctypes.c_int, wintypes.UINT]
    # HWND_BOTTOM; SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE: behind every other window, the focus left alone.
    user32.SetWindowPos(hwnd, wintypes.HWND(1), 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010)
    if work is None or work.left >= 0:
        return False
    now = wintypes.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(now))
    middle = (now.left + now.right) // 2
    if work.left <= middle < work.right:
        return True  # opened there already
    if user32.IsZoomed(hwnd):
        user32.ShowWindow(hwnd, 4)  # SW_SHOWNOACTIVATE: a maximized window moves only once restored
    user32.SetWindowPos(hwnd, None, work.left, work.top, work.right - work.left, work.bottom - work.top,
                        0x0004 | 0x0010)  # SWP_NOZORDER | SWP_NOACTIVATE
    return True


def private_env(**more):
    """The environment a private copy starts with: OANIM_PRIVATE_WINDOW opens its window on the left monitor, filling
    it, without taking the focus (App::window_init). LOCALAPPDATA: the folder its settings go in, on Linux too."""
    if os.name != "nt" and "LOCALAPPDATA" in more:
        more["XDG_DATA_HOME"] = more["LOCALAPPDATA"]
    return dict(os.environ, OANIM_PRIVATE_WINDOW="1", **more)
