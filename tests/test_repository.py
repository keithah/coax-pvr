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
                machine = package.ELF_MACHINES.get(platform, 0)
                archive.writestr("pvr.coax/lib", bytes(18) + bytes([machine, 0]) + f"{kodi}-{platform}".encode())
                archive.writestr("pvr.coax/addon.xml", f'''<?xml version="1.0"?>
<addon id="pvr.coax" version="0.0.2"><extension point="kodi.pvrclient" library_x="lib"/>
<requires><import addon="kodi.binary.instance.pvr" version="{package.PVR_API[kodi]}.0.0"/></requires>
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
            assert zipfile.ZipFile(root / path).read("pvr.coax/lib")[20:].decode() == f"{kodi}-{platform}"
            assert (root / path).with_name("icon.png").is_file()

    with zipfile.ZipFile(root / "repo.zip") as archive:
        repo = ET.fromstring(archive.read("repository.coax/addon.xml"))
    dirs = {d.findtext("info").rsplit("/", 1)[1]: (d.get("minversion"), d.get("maxversion")) for d in repo.iter("dir")}
    assert dirs == {"addons.xml": ("21.90.0", "22.89.999"), "addons-omega.xml": ("21.0.0", "21.89.999")}

    def refused(change, reason):
        zips = sorted(artifacts.rglob("*.zip"))
        kept = {z: z.read_bytes() for z in zips}
        change(zips)
        try:
            package.package_repository(root, artifacts)
        except package.PackagingError as error:
            assert reason in str(error), error
        else:
            raise AssertionError(f"published despite: {reason}")
        for z, data in kept.items():
            z.write_bytes(data)

    def rewrite(zip_path, old, new):
        with zipfile.ZipFile(zip_path) as archive:
            files = {n: archive.read(n) for n in archive.namelist()}
        with zipfile.ZipFile(zip_path, "w") as archive:
            for n, data in files.items():
                archive.writestr(n, data.replace(old, new))

    refused(lambda z: z[0].unlink(), "needs one zip per")
    refused(lambda z: rewrite(z[0], b'library_x="lib"', b'library_x="lib" '), "already published")
    package.package_repository(root, artifacts)  # the same zips again are fine
    name = "pvr.coax/pvr.coax-0.0.2.zip"
    arm, intel = (artifacts / f"pvr.coax-Piers-linux-{c}" / name for c in ("aarch64", "x86_64"))
    refused(lambda z: arm.write_bytes(intel.read_bytes()), "is not a linux-aarch64 build")
    piers, omega = (artifacts / f"pvr.coax-{k}-osx-arm64" / name for k in ("Piers", "Omega"))
    refused(lambda z: omega.write_bytes(piers.read_bytes()), "is not a Omega build")
    refused(lambda z: rewrite(omega, b"<platform>osx-arm64", b"<platform>osx-x86_64"), "is not a osx-arm64 build")
    first = sorted(artifacts.rglob("*.zip"))[0]
    rewrite(first, b'version="0.0.2"', b'version="0.0.3"')
    first.rename(first.with_name("pvr.coax-0.0.3.zip"))
    refused(lambda z: None, "not all one add-on version")

print("repository: ok")
