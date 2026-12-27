"""The iPad's drawing page in a real browser against a private copy of the app, for timing it and comparing its pictures.

Starts the app on an offscreen window with settings of its own (never the user's running app), the page's server on a free
port, and a Chromium browser without a window on a profile of its own, talked to over its DevTools socket. Nothing leaves this
computer: the page is opened at localhost.

    with Page(document="walk.oanim") as p:
        p.app("oanim.ops.draw.preset_load(name='Ink')")
        p.js("glOn")

Needs a Chromium browser (OANIM_BROWSER names one that isn't found). Used by ipad_bench.py and ipad_compare.py.
"""

import base64
import glob
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import threading
import urllib.request
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools", "remote"))
import oa_remote  # noqa: E402

# An iPad Pro's screen: CSS pixels and how many of its own each takes.
SCREEN = (1366, 1024, 2)


def browser():
    """A Chromium browser to run: the one OANIM_BROWSER names, or one found."""
    set_to = os.environ.get("OANIM_BROWSER")
    if set_to:
        return shutil.which(set_to) or set_to
    for pattern in ("/usr/bin/*chrom*", "/Applications/*Chrom*.app/Contents/MacOS/*Chrom*",
                    "C:/Program Files*/*/Chrom*/Application/chrom*.exe"):
        for path in sorted(glob.glob(pattern)):
            if os.access(path, os.X_OK) and "driver" not in path:
                return path
    raise RuntimeError("no Chromium browser: set OANIM_BROWSER")


class Socket:
    """A WebSocket to `url` (ws://host:port/path), text messages of any length."""

    def __init__(self, url):
        host, path = url[5:].split("/", 1)
        name, port = host.split(":")
        self.s = socket.create_connection((name, int(port)), timeout=600)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(("GET /%s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % (path, host, key)).encode())
        self.data = b""
        while b"\r\n\r\n" not in self.data:
            self.data += self.s.recv(4096)
        head, self.data = self.data.split(b"\r\n\r\n", 1)
        assert b" 101 " in head.split(b"\r\n")[0], head

    def exact(self, n):
        parts, have = [self.data], len(self.data)
        while have < n:
            c = self.s.recv(max(65536, n - have))
            if not c:
                raise RuntimeError("the browser closed")
            parts.append(c)
            have += len(c)
        data = b"".join(parts)
        self.data = data[n:]
        return data[:n]

    def send(self, text):
        data, mask = text.encode(), os.urandom(4)
        n = len(data)
        head = bytes([0x81]) + (bytes([0x80 | n]) if n < 126 else bytes([0xfe]) + struct.pack(">H", n) if n < 65536
                                else bytes([0xff]) + struct.pack(">Q", n))
        pad = (mask * (n // 4 + 1))[:n]
        self.s.sendall(head + mask + (int.from_bytes(data, "big") ^ int.from_bytes(pad, "big")).to_bytes(n, "big"))

    def recv(self):
        out = b""
        while True:
            a, b = self.exact(2)
            n = b & 127
            if n == 126:
                n = struct.unpack(">H", self.exact(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self.exact(8))[0]
            part = self.exact(n)
            if a & 15 in (0, 1):
                out += part
                if a & 128:
                    return out.decode()


class Page:
    def __init__(self, document=None, screen=SCREEN, exe=None, browser_args=(), library=None, query="",
                 engine=None):
        self.document, self.screen, self.exe = document, screen, exe or oa_remote.built_exe(ROOT)
        self.browser_args, self.library, self.query = list(browser_args), library, query
        # Another build of the page's engine (a folder with oa_engine.js and .wasm) in place of the app's.
        self.engine = engine
        self.app_process = self.browser = self.files = None
        self.console = []

    def __enter__(self):
        self.work = tempfile.mkdtemp(prefix="oanim_ipad_")
        try:
            self._start_app()
            self._start_browser()
        except BaseException:
            self.__exit__()
            raise
        return self

    def _start_app(self):
        self.session = os.path.join(self.work, "private.json")
        start = os.path.join(self.work, "start.py")
        with open(start, "w") as f:
            f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                    "with open(%r, 'w') as f:\n    json.dump({'pid': os.getpid(), 'port': port, "
                    "'token': _oanim.remote_token()}, f)\nos.rename(%r, %r)\n"
                    % (self.session + "~", self.session + "~", self.session))
        data = os.path.join(self.work, "appdata")
        os.makedirs(data)
        env = oa_remote.private_env(LOCALAPPDATA=data, XDG_DATA_HOME=data)
        if sys.platform.startswith("linux"):
            env["SDL_VIDEODRIVER"] = "offscreen"
        self.app_process = subprocess.Popen([self.exe, "--python", start], env=env, cwd=self.work,
                                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        end = time.monotonic() + 60
        while not os.path.exists(self.session):
            if self.app_process.poll() is not None or time.monotonic() > end:
                raise RuntimeError("the app didn't start")
            time.sleep(0.05)
        self.app("ops.preferences.asset_library_set(directory=%r)" % (self.library or os.path.join(self.work, "library")))
        if self.document:
            copy = os.path.join(self.work, os.path.basename(self.document))
            shutil.copy(self.document, copy)
            self.app("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % copy)
        else:
            self.app("ops.wm.read_homefile(confirmed='1')")

    def _start_browser(self):
        self.app("from oanim import ipad\nipad.start(0)")
        self.url = self.app("from oanim import ipad\nprint(ipad.url())").strip()
        port, key = self.url.split(":")[2].split("/")[0], self.url.split("k=")[1]
        profile = os.path.join(self.work, "profile")
        w, h, dpr = self.screen
        # Kept off the desktop's session bus: the browser's keyring calls waited out their 25 seconds there.
        env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS="disabled:")
        self.browser = subprocess.Popen(
            [browser(), "--headless=new", "--user-data-dir=" + profile, "--remote-debugging-port=0", "--no-first-run",
             "--no-default-browser-check", "--disable-extensions", "--disable-background-networking", "--disable-sync",
             "--disable-component-update", "--password-store=basic", "--metrics-recording-only", "--enable-gpu", "--ignore-gpu-blocklist",
             "--window-size=%d,%d" % (w, h)]
            + (["--use-angle=gl-egl"] if sys.platform.startswith("linux") else []) + self.browser_args + ["about:blank"],
            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        told = os.path.join(profile, "DevToolsActivePort")
        end = time.monotonic() + 60
        while not (os.path.exists(told) and open(told).read().count("\n") >= 1):
            if self.browser.poll() is not None or time.monotonic() > end:
                raise RuntimeError("the browser didn't start")
            time.sleep(0.05)
        dev = int(open(told).read().split()[0])
        tabs = json.load(urllib.request.urlopen("http://127.0.0.1:%d/json" % dev))
        self.ws = Socket([t for t in tabs if t["type"] == "page"][0]["webSocketDebuggerUrl"])
        self.count = 0
        self.cdp("Runtime.enable")
        self.cdp("Page.enable")
        self.cdp("Emulation.setDeviceMetricsOverride", width=w, height=h, deviceScaleFactor=dpr, mobile=False)
        if self.engine:
            self._other_engine()
        self.address = "http://localhost:%s/?k=%s%s" % (port, key, self.query)
        self.opened = time.monotonic()
        self.cdp("Page.navigate", url=self.address)

    def _other_engine(self):
        folder = os.path.abspath(self.engine)

        class Files(SimpleHTTPRequestHandler):
            def __init__(self, *a):
                super().__init__(*a, directory=folder)

            def end_headers(self):
                self.send_header("Access-Control-Allow-Origin", "*")
                super().end_headers()

            def log_message(self, *_):
                pass

        self.files = ThreadingHTTPServer(("127.0.0.1", 0), Files)
        threading.Thread(target=self.files.serve_forever, daemon=True).start()
        self.cdp("Page.addScriptToEvaluateOnNewDocument", source="""
          const src = Object.getOwnPropertyDescriptor(HTMLScriptElement.prototype, 'src');
          Object.defineProperty(HTMLScriptElement.prototype, 'src', { get: src.get, set(v) {
            src.set.call(this, v === 'oa_engine.js' ? 'http://127.0.0.1:%d/oa_engine.js' : v); } });"""
                 % self.files.server_address[1])

    def cdp(self, method, **params):
        self.count += 1
        n = self.count
        self.ws.send(json.dumps({"id": n, "method": method, "params": params}))
        while True:
            m = json.loads(self.ws.recv())
            if m.get("id") == n:
                if "error" in m:
                    raise RuntimeError("%s: %s" % (method, m["error"]))
                return m["result"]
            if m.get("method") in ("Runtime.exceptionThrown", "Runtime.consoleAPICalled"):
                self.console.append(m["params"])

    def js(self, code):
        """What `code` (an expression, awaited) gives in the page."""
        r = self.cdp("Runtime.evaluate", expression=code, awaitPromise=True, returnByValue=True, replMode=False)
        if "exceptionDetails" in r:
            raise RuntimeError(json.dumps(r["exceptionDetails"])[:2000])
        return r["result"].get("value")

    def profiled(self, code, top=25):
        """Runs `code` in the page: (what it gave, [(milliseconds, function)] taking the most time in themselves,
        the same with what they call). The engine's functions have names when it is linked with --profiling-funcs."""
        self.cdp("Profiler.enable")
        self.cdp("Profiler.setSamplingInterval", interval=100)
        self.cdp("Profiler.start")
        out = self.js(code)
        prof = self.cdp("Profiler.stop")["profile"]
        nodes = {n["id"]: n for n in prof["nodes"]}
        parent = {c: n["id"] for n in prof["nodes"] for c in n.get("children", ())}
        alone, whole = {}, {}
        for i, dt in zip(prof["samples"], prof["timeDeltas"]):
            name = nodes[i]["callFrame"]["functionName"] or "(anonymous)"
            alone[name] = alone.get(name, 0) + dt / 1000
            seen = set()
            while i is not None:
                name = nodes[i]["callFrame"]["functionName"] or "(anonymous)"
                if name not in seen:
                    seen.add(name)
                    whole[name] = whole.get(name, 0) + dt / 1000
                i = parent.get(i)
        order = lambda d: sorted(((round(v, 1), k) for k, v in d.items()), reverse=True)[:top]
        return out, order(alone), order(whole)

    def app(self, code):
        """Runs Python in the app; what it printed."""
        return oa_remote.run(self.session, "import oanim, _oanim, json\nops = oanim.ops\nwm = oanim.wm\n"
                                           "doc = oanim.data.document\nlayers = oanim.data.layers\n" + code)

    def app_json(self, code):
        return json.loads(self.app(code).strip().splitlines()[-1])

    def wait(self, what, timeout=15.0):
        """Until the page's `what` is true; how long it took."""
        began = time.monotonic()
        while True:
            try:
                if self.js(what):
                    return time.monotonic() - began
            except RuntimeError:
                pass  # (The page is still loading.)
            if time.monotonic() - began > timeout:
                raise RuntimeError("the page never had: %s\n%s" % (what, json.dumps(self.console[-5:])[:3000]))
            time.sleep(0.02)

    def ready(self, timeout=40.0):
        """The page connected, its engine drawing the frame with every layer it needs."""
        return self.wait("connected && state && glOn && viewWhole && engineContext && true", timeout)

    def screenshot(self, path):
        with open(path, "wb") as f:
            f.write(base64.b64decode(self.cdp("Page.captureScreenshot", format="png")["data"]))

    def __exit__(self, *_):
        for p in (self.browser, self.app_process):
            if p and p.poll() is None:
                p.terminate()
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait()
        if self.files:
            self.files.shutdown()
        shutil.rmtree(self.work, ignore_errors=True)
