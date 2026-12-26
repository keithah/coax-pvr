#!/usr/bin/env python3
"""The repository index: each Kodi version and CPU finds exactly its own zip."""

import hashlib
import importlib.util
import tempfile
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("package", ROOT / "scripts/package-repository.py")
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)

with tempfile.TemporaryDirectory() as folder:
    root, artifacts = Path(folder, "root"), Path(folder, "artifacts")
    (root / "pvr.coax").mkdir(parents=True)
    (root / package.REPOSITORY_ICON).write_bytes(b"icon")
    for kodi in package.INDEXES:
        for platform in package.PLATFORMS:
            tag = "linux" if platform.startswith("linux") else platform
            target = artifacts / f"pvr.coax-{kodi}-{platform}" / "pvr.coax" / "pvr.coax-0.0.2.zip"
            target.parent.mkdir(parents=True)
            with zipfile.ZipFile(target, "w") as archive:
                archive.writestr("pvr.coax/lib", f"{kodi}-{platform}")
                archive.writestr("pvr.coax/addon.xml", f'''<?xml version="1.0"?>
<addon id="pvr.coax" version="0.0.2"><extension point="kodi.pvrclient" library_x="lib"/>
<extension point="xbmc.addon.metadata"><platform>{tag}</platform></extension></addon>''')

    package.package_repository(root, artifacts)

    for kodi, name in package.INDEXES.items():
        xml = (root / name).read_bytes()
        assert (root / f"{name}.md5").read_text().strip() == hashlib.md5(xml).hexdigest()
        addons = ET.fromstring(xml).findall("addon")
        assert [a.get("id") for a in addons].count("repository.coax") == 1
        assert len(addons) == 1 + len(package.PLATFORMS)
        for platform in package.PLATFORMS:
            (entry,) = [a for a in addons if a.findtext(".//platform") == platform]
            path = entry.findtext(".//path")
            assert zipfile.ZipFile(root / path).read("pvr.coax/lib").decode() == f"{kodi}-{platform}"
            assert (root / path).with_name("icon.png").is_file()

    (artifacts / "pvr.coax-Omega-osx-arm64" / "pvr.coax" / "pvr.coax-0.0.2.zip").unlink()
    try:
        package.package_repository(root, artifacts)
        raise AssertionError("published without the Omega osx-arm64 zip")
    except package.PackagingError:
        pass

print("repository: ok")
