#!/usr/bin/env python3
"""Package the Kodi add-on repository payload for coax-pvr.

Writes the repository layout Kodi reads from the repository add-on (the
same shape as keithah/kodi and chorus3's dist/kodi-repository):

  addons.xml                                index: repository.coax + each add-on
  addons.xml.md5                            md5 of addons.xml
  repository.coax/repository.coax-0.1.1.zip  the repository add-on
  repo.zip                                  copy of the repository add-on zip
                                            ("Install from zip file")
  <addon id>/<addon id>-<version>.zip       the built add-on zips

Everything is served from the repository root on GitHub:
https://raw.githubusercontent.com/keithah/coax-pvr/main/

Usage:
  python3 scripts/package-repository.py [ADDON_ZIP ...]

With no ADDON_ZIP, every zip under build/build/zips/*/*.zip is used (the
output of `make package-addons` in the Kodi cmake/addons build). The zips
produced by that build are named pvr.coax+<platform>/pvr.coax-<version>.zip

The repository add-on zip is written deterministically (fixed order,
timestamps and mode 0644), so the same inputs give byte-identical zips.
"""

from __future__ import annotations

import hashlib
import re
import sys
import zipfile
from pathlib import Path

REPOSITORY_ID = "repository.coax"
REPOSITORY_NAME = "Coax Add-ons"
REPOSITORY_VERSION = "0.1.1"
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
    info_url = f"{RAW_REPOSITORY_BASE_URL}/addons.xml"
    checksum_url = f"{RAW_REPOSITORY_BASE_URL}/addons.xml.md5"
    data_url = f"{RAW_REPOSITORY_BASE_URL}/"

    return f"""<?xml version="1.0" encoding="UTF-8"?>
<addon id="{REPOSITORY_ID}" name="{REPOSITORY_NAME}" version="{REPOSITORY_VERSION}" provider-name="{REPOSITORY_PROVIDER}">
  <requires>
    <import addon="xbmc.addon" version="12.0.0" />
  </requires>
  <extension point="xbmc.addon.repository" name="{REPOSITORY_NAME}">
    <dir>
      <info compressed="false">{info_url}</info>
      <checksum>{checksum_url}</checksum>
      <datadir zip="true">{data_url}</datadir>
      <hashes>false</hashes>
    </dir>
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
    return f"{REPOSITORY_VERSION}\n- Provider name.\n\n0.1.0\n- Initial Coax Kodi add-on repository with Coax PVR.\n"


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


def default_addon_zips(root: Path) -> list[Path]:
    return sorted((root / "build" / "build" / "zips").glob("*/*.zip"))


def package_repository(root: Path, addon_zip_paths: list[Path]) -> list[str]:
    lines: list[str] = []

    if not addon_zip_paths:
        addon_zip_paths = default_addon_zips(root)

    if not addon_zip_paths:
        raise PackagingError("no add-on zips given and none under build/build/zips/*/*.zip")

    addon_xmls: list[str] = []
    seen: dict[str, str] = {}

    for zip_path in addon_zip_paths:
        addon_id, version, addon_xml = read_addon_zip(zip_path)
        key = f"{addon_id}-{version}"

        if addon_id in seen:
            raise PackagingError(
                f"{zip_path} and {seen[addon_id]} are both {addon_id}; "
                "Kodi's repository holds one zip per add-on version"
            )

        seen[addon_id] = str(zip_path)
        target = root / addon_id / f"{key}.zip"
        target.parent.mkdir(parents=True, exist_ok=True)
        # Kodi updates an add-on only when its version goes up: a changed zip under an old version reaches nobody.
        if target.is_file() and target.read_bytes() != zip_path.read_bytes():
            raise PackagingError(
                f"{target.relative_to(root).as_posix()} is already published and {zip_path} differs from it; "
                f"bump the version in {addon_id}/addon.xml.in and build again"
            )
        target.write_bytes(zip_path.read_bytes())
        addon_xmls.append(addon_xml)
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

    repo_zip_path = root / "repo.zip"
    repo_zip_path.write_bytes(repository_zip_path.read_bytes())
    lines.append(f"[repository] created {repo_zip_path.relative_to(root).as_posix()}")

    addons_xml = render_addons_xml([repository_addon_xml, *addon_xmls])
    addons_xml_path = root / "addons.xml"
    addons_xml_path.write_text(addons_xml, encoding="utf-8")
    lines.append(f"[repository] wrote {addons_xml_path.relative_to(root).as_posix()}")

    addons_xml_md5 = hashlib.md5(addons_xml.encode("utf-8")).hexdigest()
    (root / "addons.xml.md5").write_text(f"{addons_xml_md5}\n", encoding="utf-8")
    lines.append(f"[repository] wrote addons.xml.md5 ({addons_xml_md5})")

    return lines


def main(argv: list[str]) -> int:
    root = Path(__file__).resolve().parent.parent
    addon_zip_paths = [Path(arg).resolve() for arg in argv[1:]]

    try:
        lines = package_repository(root, addon_zip_paths)
    except PackagingError as error:
        print(f"[repository] {error}", file=sys.stderr)
        return 1

    for line in lines:
        print(line)

    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
