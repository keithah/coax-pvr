#!/usr/bin/env python3
"""Fail unless a built add-on zip can load on the platform it says it is for.

Usage: check-zip.py ZIP PLATFORM TAG   (e.g. ... android-armv7 android-armv7)

A build can be green and still carry the wrong CPU, a newer minimum macOS, or a
library the device does not have. Where the runner is the target, the library
is loaded for real; Android's is read with readelf.
"""

import ctypes
import os
import re
import struct
import subprocess
import sys
import tempfile
import zipfile

ANDROID_LIBRARIES = {"libc.so", "libm.so", "libdl.so", "liblog.so"}
ELF_MACHINES = {"android-aarch64": 183, "android-armv7": 40, "linux-aarch64": 183, "linux-x86_64": 62}


def main(zip_path: str, platform: str, tag: str) -> None:
    folder = tempfile.mkdtemp()
    with zipfile.ZipFile(zip_path) as archive:
        nested = [name for name in archive.namelist() if name.endswith(".zip")]
        assert not nested, f"holds {nested}: delete the published zip before packaging"
        archive.extractall(folder)
    addon = os.path.join(folder, "pvr.coax")
    with open(os.path.join(addon, "addon.xml"), encoding="utf-8") as file:
        xml = file.read()

    found = re.search(r"<platform>(.*?)</platform>", xml).group(1)
    assert found == tag, f"addon.xml is for {found}, expected {tag}"
    library = os.path.join(addon, re.search(r'library_\w+="([^"]+)"', xml).group(1))
    assert os.path.isfile(library), f"addon.xml names {library}, which is not in the zip"

    if platform in ELF_MACHINES:
        with open(library, "rb") as file:
            machine = struct.unpack("<H", file.read(20)[18:])[0]
        assert machine == ELF_MACHINES[platform], f"ELF machine {machine} is not {platform}"

    if platform.startswith("android"):
        dynamic = subprocess.run(["readelf", "-dW", library], check=True, capture_output=True, text=True).stdout
        needed = set(re.findall(r"\(NEEDED\).*\[(.+)\]", dynamic))
        assert needed <= ANDROID_LIBRARIES, f"needs {needed - ANDROID_LIBRARIES}, which Android does not have"
        symbols = subprocess.run(["readelf", "--dyn-syms", "-W", library], check=True, capture_output=True, text=True).stdout
        assert re.search(r"\bADDON_Create\b", symbols), "ADDON_Create is not exported"
        assert not re.search(r"\bcurl_easy_init\b", symbols), "the static libcurl is exported and can clash with Kodi's"
    else:
        mode = getattr(os, "RTLD_NOW", ctypes.DEFAULT_MODE)
        assert ctypes.CDLL(library, mode=mode).ADDON_Create

    if platform.startswith("osx"):
        load = subprocess.run(["otool", "-l", library], check=True, capture_output=True, text=True).stdout
        minimum = re.search(r"(?:minos|LC_VERSION_MIN_MACOSX\n.*\n +version) ([\d.]+)", load).group(1)
        assert minimum == os.environ["MACOSX_DEPLOYMENT_TARGET"], f"needs macOS {minimum}"

    print(f"{os.path.basename(library)}: {tag}, OK")


if __name__ == "__main__":
    main(*sys.argv[1:])
