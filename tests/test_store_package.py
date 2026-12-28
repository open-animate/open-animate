"""The Microsoft Store's package: versions the Store takes, each higher than the last, and a manifest that is whole and
says what the app opens (tools/package_store.py).

Run with:  OpenAnimate --background --python tests/test_store_package.py
"""
import os
import sys
import xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import package_store  # noqa: E402

# --- Never starting with 0, the fourth number the Store's, and going up as the app's own do.
numbers = ("0.1.0", "0.1.1", "0.2.0", "0.10.0", "1.0.0", "1.0.1")
versions = [tuple(int(n) for n in package_store.store_version(v).split(".")) for v in numbers]
assert versions[0] == (1, 1, 0, 0), versions
assert versions == sorted(set(versions)), versions
assert all(v[0] > 0 and v[3] == 0 for v in versions), versions

# --- The manifest.
FOUNDATION = "{http://schemas.microsoft.com/appx/manifest/foundation/windows10}"
UAP = "{http://schemas.microsoft.com/appx/manifest/uap/windows10}"
package = ET.fromstring(package_store.manifest("0.1.0").encode("utf-8"))
identity = package.find(FOUNDATION + "Identity")
assert identity.get("Version") == "1.1.0.0" and identity.get("Name") == "OpenAnimate.OpenAnimate", identity.attrib
assert identity.get("Publisher").startswith("CN="), identity.attrib
kinds = [e.text for e in package.iter(UAP + "FileType")]
assert kinds == [".oanim", ".oabrushes"], kinds
assert package.find(".//" + FOUNDATION + "Application").get("Executable") == "OpenAnimate.exe"

print("store package: ok")
