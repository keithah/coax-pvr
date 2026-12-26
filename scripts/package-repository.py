#!/usr/bin/env python3
"""Package the Kodi add-on repository payload for coax-pvr.

Writes the repository layout Kodi reads from the repository add-on:

  addons.xml, .md5                 index for Kodi 22 (Piers); the name installed repositories already read
  addons-omega.xml, .md5           index for Kodi 21 (Omega)
  releases/<Kodi>-<platform>/      one add-on zip and its icon per Kodi version and platform
  repository.coax/, repo.zip       the repository add-on ("Install from zip file")

Each index lists pvr.coax once per platform, with a <path> to that platform's zip.
Everything is served from the repository root on GitHub.

Usage:
  gh run download <Build run id> --dir artifacts/<run id>
  python3 scripts/package-repository.py artifacts/<run id>

The zips are written deterministically (fixed order, timestamps and mode 0644).
"""

from __future__ import annotations

import hashlib
import re
import sys
import zipfile
from pathlib import Path

REPOSITORY_ID = "repository.coax"
REPOSITORY_NAME = "Coax Add-ons"
REPOSITORY_VERSION = "0.1.2"
# Kodi version -> index file. Its xbmc.addon version picks the <dir>: 22's prereleases report 21.90 and up.
INDEXES = {"Piers": "addons.xml", "Omega": "addons-omega.xml"}
KODI_VERSIONS = {"Piers": ("21.90.0", "22.89.999"), "Omega": ("21.0.0", "21.89.999")}
ELF_MACHINES = {"linux-x86_64": 62, "linux-aarch64": 183}
PVR_API = {"Piers": 9, "Omega": 8}
PLATFORMS = (
    "linux-x86_64", "linux-aarch64", "osx-arm64", "osx-x86_64",
    "windows-x86_64", "android-aarch64", "android-armv7",
)
REPOSITORY_PROVIDER = "keithah"
RAW_REPOSITORY_BASE_URL = "https://raw.githubusercontent.com/keithah/coax-pvr/main"
GITHUB_REPOSITORY_URL = "https://github.com/keithah/coax-pvr"
REPOSITORY_ICON = "pvr.coax/icon.png"
ZIP_TIMESTAMP = (1980, 1, 1, 0, 0, 0)
ZIP_MODE = 0o100644
ZIP_DIR_MODE = 0o040755 | 0x10  # directory entry, unix permissions


class PackagingError(Exception):
    pass


def render_repository_addon_xml() -> str:
    dirs = "\n".join(
        f"""    <dir minversion="{low}" maxversion="{high}">
      <info compressed="false">{RAW_REPOSITORY_BASE_URL}/{INDEXES[kodi]}</info>
      <checksum>{RAW_REPOSITORY_BASE_URL}/{INDEXES[kodi]}.md5</checksum>
      <datadir zip="true">{RAW_REPOSITORY_BASE_URL}/</datadir>
      <hashes>false</hashes>
    </dir>"""
        for kodi, (low, high) in KODI_VERSIONS.items()
    )

    return f"""<?xml version="1.0" encoding="UTF-8"?>
<addon id="{REPOSITORY_ID}" name="{REPOSITORY_NAME}" version="{REPOSITORY_VERSION}" provider-name="{REPOSITORY_PROVIDER}">
  <requires>
    <import addon="xbmc.addon" version="12.0.0" />
  </requires>
  <extension point="xbmc.addon.repository" name="{REPOSITORY_NAME}">
{dirs}
  </extension>
  <extension point="xbmc.addon.metadata">
    <summary lang="en_GB">Coax Kodi add-on repository.</summary>
    <description lang="en_GB">Install and update Coax PVR for Kodi.</description>
    <license>GPL-2.0-or-later</license>
    <source>{GITHUB_REPOSITORY_URL}</source>
    <platform>all</platform>
  </extension>
</addon>"""


def render_repository_changelog() -> str:
    return f"{REPOSITORY_VERSION}\n- Every platform, and Kodi 21.\n\n0.1.1\n- Provider name.\n\n0.1.0\n- Initial Coax Kodi add-on repository with Coax PVR.\n"


def render_addons_xml(addon_xmls: list[str]) -> str:
    body = "\n".join(strip_xml_declaration(xml) for xml in addon_xmls)

    return f'<?xml version="1.0" encoding="UTF-8"?>\n<addons>\n{body}\n</addons>\n'


def strip_xml_declaration(xml: str) -> str:
    return re.sub(r"^\s*<\?xml[^>]*\?>\s*", "", xml).strip()


def addon_attribute(addon_xml: str, name: str) -> str:
    match = re.search(rf"<addon\b[^>]*\b{name}\s*=\s*\"([^\"]+)\"", addon_xml, re.DOTALL)

    if not match:
        raise PackagingError(f"addon.xml has no <addon {name}=...> attribute")

    return match.group(1)


def read_addon_zip(zip_path: Path) -> tuple[str, str, str]:
    """Return (addon id, version, addon.xml) for a built add-on zip."""
    if not zip_path.is_file():
        raise PackagingError(f"missing add-on zip {zip_path}")

    with zipfile.ZipFile(zip_path) as archive:
        names = archive.namelist()
        addon_xml_names = [name for name in names if len(Path(name).parts) == 2 and Path(name).name == "addon.xml"]

        if len(addon_xml_names) != 1:
            raise PackagingError(f"{zip_path} must hold exactly one <id>/addon.xml (found {len(addon_xml_names)})")

        addon_folder = Path(addon_xml_names[0]).parent.name
        addon_xml = archive.read(addon_xml_names[0]).decode("utf-8")
        addon_id = addon_attribute(addon_xml, "id")
        version = addon_attribute(addon_xml, "version")

        if addon_id != addon_folder:
            raise PackagingError(f"{zip_path} holds {addon_folder}/addon.xml but the add-on id is {addon_id}")

        expected_name = f"{addon_id}-{version}.zip"
        if zip_path.name != expected_name:
            raise PackagingError(f"{zip_path} is named {zip_path.name}, expected {expected_name}")

        for library in re.findall(r"library_[a-z0-9_]+=\"([^\"]+)\"", addon_xml):
            if f"{addon_id}/{library}" not in names:
                raise PackagingError(f"{zip_path} declares library {library} but the zip has no {addon_id}/{library}")

    return addon_id, version, addon_xml


def write_zip(zip_path: Path, entries: list[tuple[str, bytes | Path]]) -> None:
    """Write a byte-reproducible zip: fixed order, timestamps and modes."""
    contents: dict[str, bytes | Path] = {}

    for name, content in entries:
        contents[name] = content
        directory = Path(name).parent
        while str(directory) != ".":
            contents[f"{directory.as_posix()}/"] = b""
            directory = directory.parent

    zip_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name in sorted(contents):
            content = contents[name]
            data = content.read_bytes() if isinstance(content, Path) else content
            info = zipfile.ZipInfo(name, ZIP_TIMESTAMP)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (ZIP_DIR_MODE if name.endswith("/") else ZIP_MODE) << 16
            archive.writestr(info, data)


def find_addon_zips(artifacts: Path) -> dict[tuple[str, str], Path]:
    """The one zip of each pvr.coax-<Kodi>-<platform> artifact folder. All of them, or nothing is published."""
    found: dict[tuple[str, str], Path] = {}
    missing: list[str] = []

    for kodi in INDEXES:
        for platform in PLATFORMS:
            name = f"pvr.coax-{kodi}-{platform}"
            zips = sorted((artifacts / name).rglob("*.zip"))
            if len(zips) == 1:
                found[(kodi, platform)] = zips[0]
            else:
                missing.append(f"{name} ({len(zips)} zips)")

    if missing:
        raise PackagingError(f"{artifacts} needs one zip per Kodi version and platform: {', '.join(missing)}")

    return found


def check_target(zip_path: Path, addon_xml: str, kodi: str, platform: str) -> None:
    """The zip itself must be what its artifact folder says."""
    tag = "linux" if platform.startswith("linux") else platform
    if f"<platform>{tag}</platform>" not in addon_xml:
        raise PackagingError(f"{zip_path} is not a {platform} build")
    if not re.search(rf'addon="kodi\.binary\.instance\.pvr"[^>]*\bversion="{PVR_API[kodi]}\.', addon_xml):
        raise PackagingError(f"{zip_path} is not a {kodi} build")


def check_cpu(zip_path: Path, addon_xml: str, platform: str) -> None:
    """Both Linux builds say "linux": only the library's ELF header tells the CPU."""
    if platform not in ELF_MACHINES:
        return
    library = re.search(r'library_\w+="([^"]+)"', addon_xml).group(1)
    with zipfile.ZipFile(zip_path) as archive:
        machine = int.from_bytes(archive.read(f"pvr.coax/{library}")[18:20], "little")
    if machine != ELF_MACHINES[platform]:
        raise PackagingError(f"{zip_path} is not a {platform} build")


def index_entry(addon_xml: str, platform: str, path: str) -> str:
    """addon.xml as the index lists it: where this platform's zip is, and for Linux which CPU."""
    entry, count = re.subn(r"<platform>(.*?)</platform>", lambda m: (
        f"<platform>{platform if m[1] == 'linux' else m[1]}</platform>\n      <path>{path}</path>"
    ), addon_xml)

    if count != 1:
        raise PackagingError(f"{path}: addon.xml needs exactly one <platform>")

    return entry


def package_repository(root: Path, artifacts: Path) -> list[str]:
    lines: list[str] = []
    entries: dict[str, list[str]] = {kodi: [] for kodi in INDEXES}
    releases: list[tuple[Path, Path]] = []
    versions: set[str] = set()

    for (kodi, platform), zip_path in find_addon_zips(artifacts).items():
        addon_id, version, addon_xml = read_addon_zip(zip_path)
        versions.add(f"{addon_id} {version}")
        check_target(zip_path, addon_xml, kodi, platform)
        check_cpu(zip_path, addon_xml, platform)
        # Kodi caches downloads by file name alone, so every build needs its own.
        path = f"releases/{kodi}-{platform}/{addon_id}+{kodi}-{platform}-{version}.zip"
        target = root / path
        # Kodi updates an add-on only when its version goes up: a changed zip under an old version reaches nobody.
        if target.is_file() and target.read_bytes() != zip_path.read_bytes():
            raise PackagingError(
                f"{path} is already published and {zip_path} differs from it; "
                f"bump the version in {addon_id}/addon.xml.in and build again"
            )
        releases.append((zip_path, target))
        entries[kodi].append(index_entry(addon_xml, platform, path))

    if len(versions) != 1:
        raise PackagingError(f"the zips are not all one add-on version: {', '.join(sorted(versions))}")

    for zip_path, target in releases:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(zip_path.read_bytes())
        (target.parent / "icon.png").write_bytes((root / REPOSITORY_ICON).read_bytes())
        lines.append(f"[repository] copied {target.relative_to(root).as_posix()}")

    repository_addon_xml = render_repository_addon_xml()
    repository_zip_path = root / REPOSITORY_ID / f"{REPOSITORY_ID}-{REPOSITORY_VERSION}.zip"
    write_zip(
        repository_zip_path,
        [
            (f"{REPOSITORY_ID}/addon.xml", f"{repository_addon_xml}\n".encode("utf-8")),
            (f"{REPOSITORY_ID}/icon.png", root / REPOSITORY_ICON),
            (f"{REPOSITORY_ID}/changelog-{REPOSITORY_VERSION}.txt", render_repository_changelog().encode("utf-8")),
        ],
    )
    lines.append(f"[repository] created {repository_zip_path.relative_to(root).as_posix()}")

    (root / "repo.zip").write_bytes(repository_zip_path.read_bytes())
    lines.append("[repository] created repo.zip")

    for kodi, name in INDEXES.items():
        xml = render_addons_xml([repository_addon_xml, *entries[kodi]])
        (root / name).write_text(xml, encoding="utf-8")
        md5 = hashlib.md5(xml.encode("utf-8")).hexdigest()
        (root / f"{name}.md5").write_text(f"{md5}\n", encoding="utf-8")
        lines.append(f"[repository] wrote {name} ({md5})")

    return lines


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("usage: package-repository.py ARTIFACTS_DIR", file=sys.stderr)
        return 2

    try:
        lines = package_repository(Path(__file__).resolve().parent.parent, Path(argv[1]).resolve())
    except PackagingError as error:
        print(f"[repository] {error}", file=sys.stderr)
        return 1

    for line in lines:
        print(line)

    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
