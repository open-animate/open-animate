"""Opens a build's or a packaged app's window, says which OpenGL it has, saves a picture of the window, and runs tests
that need one, each in a copy of its own:

    python3 tools/window_check.py PROGRAM PICTURE.png [test names, such as render_target_pool]

Exits 1 if the window doesn't open, a picture comes out blank or a test fails.
"""

import base64
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "remote"))
import oa_remote  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
START = """import json, os, _oanim
port = _oanim.remote_start(0)
json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))
os.rename(%r, %r)
"""


class Window:
    def __init__(self, program):
        self.folder = tempfile.mkdtemp(prefix="window_check_")
        self.session = os.path.join(self.folder, "session.json")
        start = os.path.join(self.folder, "start.py")
        with open(start, "w", encoding="utf-8") as f:
            f.write(START % (self.session + "~", self.session + "~", self.session))
        os.makedirs(os.path.join(self.folder, "data"))
        self.log = open(os.path.join(self.folder, "log.txt"), "w+", encoding="utf-8")
        self.process = subprocess.Popen([program, "--python", start], stdout=self.log, stderr=subprocess.STDOUT,
                                        env=oa_remote.private_env(LOCALAPPDATA=os.path.join(self.folder, "data")))

    def __enter__(self):
        for _ in range(600):
            if os.path.exists(self.session):
                time.sleep(1.0)
                return self
            if self.process.poll() is not None:
                break
            time.sleep(0.1)
        said = self.said()
        self.__exit__()
        raise RuntimeError("The window didn't open:\n" + said)

    def said(self):
        self.log.flush()
        with open(self.log.name, encoding="utf-8", errors="replace") as f:
            return f.read()

    def __exit__(self, *_):
        self.process.terminate()
        try:
            self.process.wait(10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        self.log.close()
        shutil.rmtree(self.folder, ignore_errors=True)


DRAW = """import oanim, _oanim, json
oanim.ops.wm.read_homefile(confirmed="1")
oanim.ops.layer.new()
l = oanim.data.layers.active
l.add_primitive("BOX", [(-1.5, -1.0), (1.5, 1.0)], fill=True)
l.set_shape_style(0, fill=(0.9, 0.3, 0.1, 1.0), line=(0.1, 0.1, 0.1, 1.0), line_width=0.08)
got = _oanim.render_kept(320, 180, 40.0, 0.0, 0.0)
colors = len(set(got[0][i:i + 4] for i in range(0, len(got[0]), 4))) if got else 0
print(json.dumps({"system": _oanim.bug_report_details().split("\\n")[:3], "colors": colors}))
"""


def main():
    program, picture, tests = os.path.abspath(sys.argv[1]), sys.argv[2], sys.argv[3:]
    failed = []
    with Window(program) as w:
        told = oa_remote.run_json(w.session, DRAW)
        print("\n".join(told["system"]), "\nColours in a drawing of its own:", told["colors"])
        if told["colors"] < 3:
            failed.append("the drawing is blank")
        time.sleep(1.0)
        # (A computer drawing in software can take longer over a frame than the call waits.)
        for _ in range(4):
            shot = oa_remote.call(w.session, "screenshot", max_size=2560)
            if "result" in shot:
                break
            print("No picture of the window:", str(shot)[:300], flush=True)
            time.sleep(3.0)
        if "result" in shot:
            with open(picture, "wb") as f:
                f.write(base64.b64decode(shot["result"]["png"]))
            print("The window's picture:", {k: v for k, v in shot["result"].items() if k != "png"})
        else:
            failed.append("the window's picture")
        print(w.said())
    for name in tests:
        path = os.path.join(ROOT, "tests", "test_%s.py" % name)
        began = time.time()
        try:
            with Window(program) as w:
                said = oa_remote.run(w.session, "import runpy\n_r = runpy.run_path(%r, run_name='__main__')" % path)
            print("ok   %s %.1fs %s" % (name, time.time() - began, said.strip().replace("\n", " | ")[-200:]), flush=True)
        except (RuntimeError, OSError, ValueError) as error:
            failed.append(name)
            print("FAIL %s: %s" % (name, str(error)[-1500:]), flush=True)
    if failed:
        sys.exit("Failed: " + json.dumps(failed))


if __name__ == "__main__":
    main()
