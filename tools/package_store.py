"""Makes the Microsoft Store's package (MSIX) from a finished build: the app exactly as the installer has it, with a
manifest, its pictures and the kinds of file it opens.

    python tools/package_store.py              the package, in build/package
    python tools/package_store.py --try        and runs it as Windows runs an installed one, then removes it again

The package isn't signed: the Store signs what it is sent, and Windows installs no unsigned one. So --try installs the
folder it is made from, which needs Developer Mode (Settings > For developers), and stops if Open Animate from the Store
is installed. Needs what tools/package_windows.py does but Inno Setup, and the Windows SDK.
"""

import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
from xml.sax.saxutils import escape

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import package_windows  # noqa: E402
from release_files import ROOT  # noqa: E402
from release_notes import app_version  # noqa: E402

OUT = os.path.join(ROOT, "build", "package")

# What the Store calls the app and its publisher (Partner Center > Product identity). Every copy sold holds them.
IDENTITY = "OpenAnimate.OpenAnimate"
PUBLISHER = "CN=87A5B6BD-784C-4752-87A0-B74CEE9FD9E7"
PUBLISHER_NAME = "Open Animate"
APP_NAME = "Open Animate"
DESCRIPTION = "Draw, rig and animate in 2D."

# The app's icon: its tiles by scale, and by size where Windows shows a small one (the taskbar, Start, Explorer).
TILES = {"StoreLogo": 50, "Square44x44Logo": 44, "Square150x150Logo": 150}
SCALES = (100, 150, 200, 400)
SMALL = (16, 20, 24, 30, 32, 36, 40, 48, 60, 64, 72, 80, 96, 256)
# How much of a tile the icon takes: Start puts the name under the big one.
FILLS = {"Square150x150Logo": 0.5}
FILE_KINDS = {"oanim": ("Open Animate drawing", "oanim_file"), "oabrushes": ("Open Animate brushes", "oabrushes_file")}

MANIFEST = """<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10"
  xmlns:uap="http://schemas.microsoft.com/appx/manifest/uap/windows10"
  xmlns:rescap="http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities"
  IgnorableNamespaces="uap rescap">
  <Identity Name="{identity}" Publisher="{publisher}" Version="{version}" ProcessorArchitecture="x64"/>
  <Properties>
    <DisplayName>{name}</DisplayName>
    <PublisherDisplayName>{publisher_name}</PublisherDisplayName>
    <Logo>Assets\\StoreLogo.png</Logo>
  </Properties>
  <Dependencies>
    <TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.17763.0" MaxVersionTested="10.0.26100.0"/>
  </Dependencies>
  <Resources>
    <Resource Language="en-us"/>
  </Resources>
  <Applications>
    <Application Id="OpenAnimate" Executable="OpenAnimate.exe" EntryPoint="Windows.FullTrustApplication">
      <uap:VisualElements DisplayName="{name}" Description="{description}" BackgroundColor="transparent"
        Square150x150Logo="Assets\\Square150x150Logo.png" Square44x44Logo="Assets\\Square44x44Logo.png"/>
      <Extensions>{kinds}
      </Extensions>
    </Application>
  </Applications>
  <Capabilities>
    <rescap:Capability Name="runFullTrust"/>
  </Capabilities>
</Package>
"""
KIND = """
        <uap:Extension Category="windows.fileTypeAssociation">
          <uap:FileTypeAssociation Name="{kind}">
            <uap:DisplayName>{shown}</uap:DisplayName>
            <uap:Logo>Assets\\{kind}.png</uap:Logo>
            <uap:SupportedFileTypes>
              <uap:FileType>.{kind}</uap:FileType>
            </uap:SupportedFileTypes>
          </uap:FileTypeAssociation>
        </uap:Extension>"""


def store_version(number):
    """The Store takes no version starting with 0, and keeps the fourth number for itself: 0.1.0 is 1.1.0.0 there, and
    1.0.0 will be 2.0.0.0."""
    major, minor, patch = (int(n) for n in number.split("."))
    return "%d.%d.%d.0" % (major + 1, minor, patch)


def manifest(number):
    kinds = "".join(KIND.format(kind=k, shown=escape(shown)) for k, (shown, _) in FILE_KINDS.items())
    return MANIFEST.format(identity=IDENTITY, publisher=PUBLISHER, publisher_name=escape(PUBLISHER_NAME),
                           name=escape(APP_NAME), description=escape(DESCRIPTION), version=store_version(number),
                           kinds=kinds)


def sdk_tool(name):
    found = glob.glob(os.path.join(os.environ.get("ProgramFiles(x86)", ""), "Windows Kits", "10", "bin", "10.*", "x64", name))
    if not found:
        sys.exit("Needs the Windows SDK (%s)" % name)
    return max(found, key=lambda f: [int(n) for n in re.findall(r"\d+", f.split("bin")[1])])


def run(*args, **more):
    got = subprocess.run(args, capture_output=True, text=True, **more)
    if got.returncode:
        sys.exit("%s stopped:\n%s%s" % (os.path.basename(args[0]), got.stdout, got.stderr))
    return got.stdout


def make_pictures(assets):
    """The pictures by Windows' names for them, which say the scale or the size of each."""
    from PIL import Image

    from make_file_icons import BROWSERS, draw, pages

    browser = next((b for b in BROWSERS if os.path.exists(b)), None)
    if not browser:
        sys.exit("Needs Edge to draw the icons")
    svg = open(os.path.join(ROOT, "data", "icon", "open_animate.svg"), encoding="utf-8").read()
    svg, sized = re.subn(r' width="1024" height="1024"', ' width="%d" height="%d"', svg, count=1)
    assert sized == 1
    os.makedirs(assets)
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        def drawn(art, size):
            # (Drawn once, large, and brought down for every size: starting Edge takes a second.)
            if art not in kept:
                kept[art] = draw(browser, art, 1024, folder)
            return kept[art].convert("RGBa").resize((size, size), Image.LANCZOS).convert("RGBA")

        kept = {}
        for name, side in TILES.items():
            for scale in SCALES:
                whole = round(side * scale / 100)
                part = round(whole * FILLS.get(name, 1))
                tile = Image.new("RGBA", (whole, whole))
                tile.paste(drawn(svg, part), ((whole - part) // 2,) * 2)
                tile.save(os.path.join(assets, "%s.scale-%d.png" % (name, scale)), optimize=True)
        for size in SMALL:
            for form in ("", "_altform-unplated", "_altform-lightunplated"):
                drawn(svg, size).save(os.path.join(assets, "Square44x44Logo.targetsize-%d%s.png" % (size, form)),
                                      optimize=True)
        for kind, (_, art) in FILE_KINDS.items():
            for size in SMALL:
                drawn(pages()[art], size).save(os.path.join(assets, "%s.targetsize-%d.png" % (kind, size)), optimize=True)


def make_index(folder):
    """resources.pri, by which Windows finds the picture for a size: made of the pictures alone."""
    makepri = sdk_tool("makepri.exe")
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as work:
        root, config = os.path.join(work, "root"), os.path.join(work, "priconfig.xml")
        shutil.copytree(os.path.join(folder, "Assets"), os.path.join(root, "Assets"))
        shutil.copy2(os.path.join(folder, "AppxManifest.xml"), root)
        run(makepri, "createconfig", "/cf", config, "/dq", "en-US", "/pv", "10.0.0", "/o")
        # (Its first settings split the pictures over several files, for a bundle.)
        text = open(config, encoding="utf-8").read()
        text, cut = re.subn(r"(?s)\s*<packaging>.*?</packaging>", "", text)
        assert cut == 1, text
        with open(config, "w", encoding="utf-8") as f:
            f.write(text)
        run(makepri, "new", "/pr", root, "/cf", config, "/of", os.path.join(folder, "resources.pri"), "/o")


def make_package(folder, path):
    if os.path.exists(path):
        os.remove(path)
    run(sdk_tool("makeappx.exe"), "pack", "/d", folder, "/p", path, "/h", "SHA256", "/o")


def powershell(script):
    return run("powershell", "-NoProfile", "-NonInteractive", "-Command", "$ErrorActionPreference = 'Stop'; " + script).strip()


# Run by the packaged app: its settings where they belong, its folder untouched, a drawing saved and opened again.
CHECK = r"""
import ctypes, os, ssl, sqlite3, sys, traceback
said = 'STOPPED'
try:
    import _oanim, oanim
    family = _oanim.store_package()
    assert family.startswith('OpenAnimate.OpenAnimate_'), 'not run as the package: ' + repr(family)
    own = _oanim.settings_dir()
    assert os.path.join('Packages', family, 'LocalState', 'OpenAnimate') in own, own
    _oanim.settings_dir_prepare()
    assert os.path.isdir(own), own
    assert os.path.samefile(sys.base_prefix, os.path.join(APP, 'python')), sys.base_prefix
    assert oanim.ops.layer.new_text() == {'FINISHED'}
    layers = len(oanim.data.layers)
    path = os.path.join(OUT, 'saved.oanim')
    assert oanim.ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
    assert oanim.ops.wm.open_mainfile(filepath=path) == {'FINISHED'}
    assert len(oanim.data.layers) == layers
    said = 'STORE OK ' + family
except BaseException:
    said = traceback.format_exc()
with open(os.path.join(OUT, 'said.txt'), 'w', encoding='utf-8') as f:
    f.write(said)
"""


def try_package(folder, tests):
    """Installed from its folder and run with the package's identity: the check above, then `tests`."""
    if powershell("(Get-AppxPackage -Name %s).PackageFullName" % IDENTITY):
        sys.exit("Open Animate from the Store is installed here: not touched")
    home = tempfile.mkdtemp(prefix="oanim_store_try_")
    powershell("Add-AppxPackage -Register '%s'" % os.path.join(folder, "AppxManifest.xml"))
    try:
        family = powershell("(Get-AppxPackage -Name %s).PackageFamilyName" % IDENTITY)

        def inside(script, done, seconds):
            powershell("Invoke-CommandInDesktopPackage -PackageFamilyName '%s' -AppId OpenAnimate -Command '%s' "
                       "-Args '--background --python \"%s\"'" % (family, os.path.join(folder, "OpenAnimate.exe"), script) +
                       "; $end = (Get-Date).AddSeconds(%d); while (-not (Test-Path '%s') -and (Get-Date) -lt $end) "
                       "{ Start-Sleep -Milliseconds 300 }; Start-Sleep -Milliseconds 300" % (seconds, done))
            return open(done, encoding="utf-8").read() if os.path.exists(done) else "nothing said in %d s" % seconds

        check, said = os.path.join(home, "check.py"), os.path.join(home, "said.txt")
        with open(check, "w", encoding="utf-8") as f:
            f.write("OUT, APP = %r, %r\n%s" % (home, folder, CHECK))
        got = inside(check, said, 90)
        print("  " + got.strip())
        if "STORE OK" not in got:
            sys.exit("The packaged app doesn't work as it should")
        for test in tests:
            # (The test itself, and what became of it written where it can be read: no console comes with the package.)
            runner, said = os.path.join(home, test + ".py"), os.path.join(home, test + ".txt")
            with open(runner, "w", encoding="utf-8") as f:
                f.write("import runpy, traceback\nsaid = 'PASSED'\ntry:\n    runpy.run_path(%r, run_name='__main__')\n"
                        "except SystemExit as e:\n    said = 'PASSED' if not e.code else 'FAILED ' + str(e.code)\n"
                        "except BaseException:\n    said = 'FAILED ' + traceback.format_exc()\n"
                        "open(%r + '.part', 'w', encoding='utf-8').write(said)\nimport os\nos.replace(%r + '.part', %r)\n"
                        % (os.path.join(ROOT, "tests", "test_%s.py" % test), said, said, said))
            got = inside(runner, said, 180)
            print("  %s: %s" % (test, got.strip()))
            if got != "PASSED":
                sys.exit("A test fails inside the package")
    finally:
        powershell("Get-AppxPackage -Name %s | Remove-AppxPackage" % IDENTITY)
        shutil.rmtree(home, ignore_errors=True)


def main():
    number, label = app_version()
    if label:
        sys.exit("A test build (%s) has its release's number, so the Store would never replace it with that" % label)
    folder = os.path.join(OUT, "store")
    print("Gathering", folder)
    package_windows.make_folder(folder)
    package_windows.check_folder(folder)
    with open(os.path.join(folder, "AppxManifest.xml"), "w", encoding="utf-8") as f:
        f.write(manifest(number))
    make_pictures(os.path.join(folder, "Assets"))
    make_index(folder)
    path = os.path.join(OUT, "open-animate-%s-store-x64.msix" % number)
    make_package(folder, path)
    print("  %s  %.1f MB, version %s in the Store" % (os.path.basename(path), os.path.getsize(path) / 1e6,
                                                     store_version(number)))
    if "--try" in sys.argv:
        print("Trying it as an installed one")
        try_package(folder, ("save_and_open", "media", "brushes", "brush_carried", "render_animation", "ipad"))


if __name__ == "__main__":
    main()
