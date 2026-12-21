# Reference CI recipes — recorded 2026-12-14 (Plan B B0 remaining step)

Sources (raw files fetched 2026-12-14; copies kept in the scaffold
scratch under `.ref-ci/` — evidence only, gitignored, not for commit):

- `kodi-pvr/pvr.hdhomerun` — `.github/workflows/{build,release}.yml`,
  branches `Omega` and `Q`
- `kodi-pvr/pvr.iptvsimple` — `.github/workflows/{build,release}.yml`,
  branches `Omega` and `Q`

(Note: the org is `kodi-pvr`, not `xbmc`. `xbmc/pvr.hdhomerun` and
`xbmc/pvr.iptvsimple` do not exist — verified by 404. The default
branch of both reference repos is `Q`.)

## Findings

1. **The two repos' `build.yml` are byte-identical except `app_id`.**
   `release.yml` files are byte-identical between the two repos, and
   identical across Omega/Q.
2. **`build.yml` (the only build recipe either repo has):**
   - Trigger: `push`, `pull_request`. Runner: `ubuntu-latest` only.
   - Matrix: GCC (`gcc`/`g++`) and Clang (`clang`/`clang++`),
     `fail-fast: false`.
   - Steps: `actions/checkout@v5` of `xbmc/xbmc` (ref `Omega` on the
     Omega branch; ref `master` on the Q branch — the only
     Omega↔Q difference) into `xbmc/`, checkout of the addon repo
     into `<app_id>/`, write
     `xbmc/cmake/addons/addons/<app_id>/<app_id>.txt` containing
     `<app_id> <workspace>/<app_id>`, then configure with
     `cmake -B <app_id>/build -DADDONS_TO_BUILD=<app_id>
     -DADDON_SRC_PREFIX=<workspace>
     -DADDONS_DEFINITION_DIR=<workspace>/xbmc/cmake/addons/addons
     -DCMAKE_BUILD_TYPE=Debug
     -DCMAKE_INSTALL_PREFIX=<workspace>/xbmc/addons
     -DPACKAGE_ZIP=1 <workspace>/xbmc/cmake/addons`
     and `make -C <app_id>/build -j$(getconf _NPROCESSORS_ONLN)`.
   - No dependency install step: whatever the addon's
     `CMakeLists.txt` needs must come from the Kodi cmake/addons
     machinery (which builds deps) — pvr.iptvsimple's
     pugixml/ZLIB/lzma and pvr.hdhomerun's JsonCpp/hdhomerun are
     `find_package(... REQUIRED)` deps resolved there, not apt jobs.
2b. **Our adaptation:** pvr.coax adds `find_package(CURL REQUIRED)`
    for `CurlTransport` (Kodi's dev-kit exposes no curl headers), so
    the workflow runs `sudo apt-get install -y libcurl4-openssl-dev`
    before Configure. The addon tree (`addon.xml.in`, `icon.png`,
    `resources/`) lives under `pvr.coax/`, which `build_addon`
    expects. The workflow runs `make package-addons` after the build
    and uploads `pvr.coax/build/build/zips/*/*.zip` as an artifact.
    Verified green for Omega/Piers x GCC/Clang on 2026-12-20
    (run 50698188649). Non-Linux builds remain unverified.
3. **`release.yml` is NOT a packaging workflow.** It is
   `workflow_dispatch` only; it installs `libxml2-utils xmlstarlet`,
   reads `version` and the news/changelog from `addon.xml.in`, and
   creates a GitHub release tagged `<version>-<branch>`
   (e.g. `21.0.0-Omega`) via the archived `actions/create-release@v1`.
   It builds no zips. Real release packaging for official Kodi addons
   happens in the `xbmc/xbmc` addon build infrastructure, not in
   these repos.
4. **No macOS, Windows, Android, ARM or signing job exists in either
   reference repo's workflows.** There is no per-platform recipe to
   copy for GH-hosted runners in-repo. Anything for
   windows-x86_64, macos arm64+x86_64, linux-aarch64 or
   android-aarch64 (Plan B B5 matrix) must be derived from Kodi's
   own addon CI examples/docker images and proven on a clean machine.

## What stays unverified (do not claim otherwise)

- All non-Linux-x86_64 builds (macOS arm64/x86_64, Windows x86_64,
  linux aarch64, android-aarch64): no working recipe recorded yet.
- Release-zip production for a standalone (non-Kodi-repo) addon:
  `PACKAGE_ZIP=1` in the Linux build produced-under-cmake/addons flow
  is the starting point; tag-triggered zip asset upload is unwritten.
- Unsigned-load behaviour (macOS Gatekeeper/quarantine on an
  unsigned dylib, Windows AV false positives on a self-hosted zip):
  entirely untested until a clean-machine zip loads (Plan B B5 ⑧).
- Whether `actions/checkout@v5` + `xbmc/xbmc@Omega` still resolves
  at implementation time (unpinned Kodi ref; re-check then).
- The `release.yml` `actions/create-release@v1` action is archived;
  treat the reference file as a shape to replace, not to copy blind.
